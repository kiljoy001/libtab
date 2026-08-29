# libtab

[![CI](https://github.com/kiljoy001/libtab/actions/workflows/ci.yml/badge.svg)](https://github.com/kiljoy001/libtab/actions/workflows/ci.yml)

Tabular storage in Plan 9 `ndb` syntax, with hashed, signed and encrypted cells
backed by [Monocypher](https://monocypher.org/).

Data on disk is plain attribute-value text. You can read a table with `cat`,
search it with `grep`, and edit it in an editor; the library adds an in-memory
row index, typed cells, robust plain-text quoting, and atomic commits on top of
that format.

```
schema=users
	col=name
	col=uid
	col=shell

name=alice
	uid=1000
	shell=/bin/rc
```

## The data model

A table is a **set of distinct rows in first normal form, keyed by the hash of
the whole row**. Row identity is the content, not any one column.

Two consequences are worth stating plainly, because they surprise people who
expect a key-value map:

- Adding a row that already exists is idempotent. Adding one that shares a
  column value with an existing row but differs elsewhere creates a *second*
  row: `{name=alice}` and `{name=alice, uid=1000}` are different rows.
- `tab_search` returns **every** matching row. A caller that wants one picks
  one; the library will not choose on its behalf.

Removal works by collapsing a row onto the table's canonical nil row, so
clearing a cell can legitimately fail when the result would collide with a row
that already exists. The library refuses rather than silently merging two rows.

## Cell types

| Type | Storage |
|------|---------|
| plain | ndb text; values with spaces are quoted, and values native ndb cannot carry safely use HTML-style entities |
| `HASHED` | BLAKE2b or Argon2id digest; the preimage is not recoverable |
| `SIGNED` | body plus an Ed25519 signature, verified at load |
| `ENCRYPTED` | XChaCha20-Poly1305 ciphertext, with a per-cell random nonce |

Hashing, signing, encryption and verification all go through the bundled
Monocypher.  `ENCRYPTED` cells carry `ver | nonce | mac | ciphertext` in one
base64 blob, so decryption needs the cell and the key and nothing else.

Row identity hashes the ciphertext, because `tab_open` rebuilds the row index
from on-disk text and never holds a key.  Encrypting the same plaintext twice
therefore produces two distinct rows.  Callers wanting one logical row per
secret should key the row on a plain or `HASHED` column and treat the encrypted
cell as payload.

Plain cells use API text semantics: `tab_set(..., nil)` stores semantic nil,
while the literal string `nil` is ordinary text.  Existing raw `nil` cells on
disk still read as semantic nil; new literal `nil` values are written as
`n&#105;l` so they round-trip without becoming missing.  Literal double quotes
are written as `&quot;`, newlines as `&#10;`, and ampersands as `&amp;`.
The earlier `__libtab_text64_v1:` carrier remains supported for compatibility,
but new files use entity escaping.

## Encrypted cells

Keys are raw bytes the caller supplies. libtab does not open key files, resolve
symbolic principals, or derive keys from passwords — a schema column may carry
`key=<name>` as a label for consumers to read via `tab_col_attr`, and libtab
never interprets it.

```c
TabColSpec cols[2] = {
	{ .name = "k" },
	{ .name = "secret", .type = "ENCRYPTED" },
};
t = tab_create(path, "vault", cols, 2);
r = tab_add_row(t, "k", "alice");

tab_set_encrypted(t, r, "secret", (unsigned char*)"hunter2", 7, key);

plain = tab_decrypt(r, "secret", key, &n);   /* caller frees */
```

`tab_decrypt` returns nil for both a wrong key and a tampered cell; the two are
deliberately indistinguishable. Cells that are not tagged `encrypted:` are
rejected by `tab_open` before they can reach `tab_decrypt` at all.

Not AES-256-GCM, despite what an earlier draft of this file said: Monocypher
ships no AES, and a second crypto dependency would defeat the point of bundling
one. The 24-byte XChaCha nonce also matters here — cells are rewritten by
callers libtab does not control, and a random 96-bit nonce would eventually
repeat. At 192 bits, per-cell random nonces need no counter and no state.

## Cell size limit

`TabMaxCell` (7168) bounds the emitted line, and the setters refuse anything
larger. This is a safety rather than a tuning knob: ndb parses one line at a
time into an 8 KiB Bio buffer and treats an over-long line as a clean end of
entry, so an oversized cell used to write to disk correctly and then vanish on
reload — the row came back without it, and neither commit, open, nor
`tab_lasterror` reported anything.

The bound is on the *encoded* line, not the caller's string. Entity escaping
expands `&` to `&amp;`, so 4,000 ampersands are 20,004 bytes on disk and are
refused, while 4,000 ordinary characters are fine. Practical ceilings:

| | limit |
|---|---|
| plain cell value | 7,164 bytes |
| `ENCRYPTED` plaintext | 5,323 bytes |
| `SIGNED` body | 5,301 bytes |
| `HASHED` preimage | unbounded — the digest is fixed-size |

Those are measured with a one-character column name; a longer name comes off
the total byte for byte.

Typed cells pay base64 (×4/3) plus their framing, which is why they land lower.

The cap is not a limitation to work around. A value this large is a blob, and
a blob belongs in a file with its path — or its `HASHED` digest — in the cell.
Splitting one across continuation lines would change the on-disk format and put
reassembly in front of every reader, to preserve a use the format was never
for: a table you can read with `cat` and search with `grep` does not have 7 KB
in a field.

## Concurrent writers

A commit is atomic — the POSIX path writes a temp file and renames it over
the target — so no reader ever sees a half-written table. The read-modify-write
cycle around it is not atomic, and that is where data goes missing:

```
A: tab_open ------------- tab_set ------------- tab_commit
B:      tab_open ---- tab_set ---- tab_commit
```

B's commit renames over A's file. Without a check, A's commit then renames over
B's, and B's work is gone with no error anywhere.

libtab refuses instead. `tab_open` records the file's identity; `tab_commit`
re-checks it and fails if anyone has written since:

```
tab_commit: users.tab changed since it was opened; another writer got there
first -- tab_reload() to take their version, or commit to a different path
```

`tab_reload(t)` discards local changes and rereads the file, so the caller can
reapply their edits on top of the other writer's version. Every `TabRow` from
before the reload is invalid afterwards — re-find them.

This is a compare-and-swap, not a lock, and deliberately so. A lock held only
during commit would not help: both writers read before either wrote. Held from
open to commit, it would span arbitrary caller code — including a human editing
the file, which is the case this format exists to support. A version check
costs nothing when uncontended, needs no lock file to leak on a crash, and
catches the writer a lock cannot see: someone in `vi`.

The identity is the qid path and version, mtime, and length together. On native
Plan 9 `qid.vers` is a real version counter; under plan9port it degrades to
second-granularity, so length carries same-second edits and the inode catches
the rename every commit performs.

Two caveats worth stating plainly:

- **`tab_close` auto-commits when dirty**, and a stale handle's auto-commit is
  refused — the changes are dropped rather than overwriting. That is the right
  trade, but it is silent. Call `tab_commit` explicitly and handle the `-1` if
  you need to know.
- **The 9P path does none of this.** Serialising writers is the fileserver's
  job, and a 9P server is a serialisation point by construction.

There is no reader-side locking and no in-process mutex: a `Tab` handle is not
safe to share across threads.

## Streaming writes

For bulk creation, `TabWriter` avoids materializing the whole table before the
first byte reaches disk:

```c
w = tab_writer_create(path, "users", cols, ncols);
tab_writer_add_row(w, "name", "alice");
tab_writer_set(w, "uid", "1000");
tab_writer_add_row(w, "name", "bob");   /* finalizes alice */
tab_writer_commit(w);
tab_writer_close(w);
```

`tab_writer_add_row` finalizes the previous row, so only the current row can be
edited.  Finalized rows stream through Bio and are deduped by a 128-bit BLAKE2b
hash of the canonical row bytes.  On plan9port/POSIX builds, rows stream to a
temp file that commit fsyncs and renames over the target.  On native Plan 9,
rows stream directly to the target path, matching the core commit path's
truncate-and-write behaviour.

## Building

Needs [plan9port](https://9fans.github.io/plan9port/) for `libndb` and the
`9c`/`9l` wrappers.

```sh
mk              # build libtab.a
mk test         # example-based tests
mk prop         # property tests, using theft
mk sanitize     # both suites under AddressSanitizer and UndefinedBehaviorSanitizer
mk check        # all of the above
```

On native amd64 Plan 9, use the native toolchain explicitly:

```sh
mk 'CC=6c' 'LD=6l' 'AR=ar' 'O=6' test
```

## Testing

Three layers, because each catches what the others miss.

**Example tests** (`tests/test_libtab.c`) cover behaviour someone thought to
write down: round-trips, per-cell updates, nil semantics, text quoting,
streaming-writer parity, schema rejection, and that the hash buckets actually
grow.

**Property tests** (`tests/prop_libtab.c`) run generated operation sequences
against a model of what the table should contain, and shrink any failure to a
minimal counterexample. This is where hash-table bugs live — a resize that
drops rows, a rehash that loses a cell, a delete that unlinks the wrong entry.
The example suite passed 25/25 while the property suite was still finding
disagreements four operations long.

**Sanitizers** run both suites under ASan and UBSan. A leak on an error path
does not show up in a passing functional run.

theft is vendored as source under `tests/vendor/theft` and built by `mk prop`;
its archive is deliberately not committed, so it cannot drift from the sources
beside it.

## Bindings

This repository is the C source of truth. The language bindings vendor a copy:

- [go-libtab](https://github.com/kiljoy001/go-libtab) — cgo
- py-libtab — CFFI

When fixing something here, sync the copies rather than patching them
separately. This repository exists because that did not happen: the Go and
Python copies had gained a semantic-nil model, `tab_clear` and `tab_remove_row`
that the original lacked, the original had gained bucket growth the others
lacked, and a memory-leak fix existed in exactly one of the three.

## Performance

Row lookup is a hash on the canonical row bytes, with buckets that grow as the
table does. Before that growth was added, a table built by `tab_create` kept
its initial 16 buckets however many rows arrived:

| rows | before | after |
|-----:|-------:|------:|
| 5,000 | 0.07 s | |
| 20,000 | 4.52 s | 0.02 s |
| 160,000 | 126.71 s | |

The "before" column is from the measurements recorded alongside the fix; the
20,000-row "after" figure is what `mk test` reports on this machine, and it is
asserted by the test rather than left as a note.
