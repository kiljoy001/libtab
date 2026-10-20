# libtab

[![CI](https://github.com/kiljoy001/libtab/actions/workflows/ci.yml/badge.svg)](https://github.com/kiljoy001/libtab/actions/workflows/ci.yml)

Tabular storage in Plan 9 `ndb` syntax, with hashed and signed cells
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
| plain | ndb text; values with spaces are quoted, and values native ndb cannot carry safely use HTML-style entities; encrypted values travel here as cat-able hex AEAD blobs (TEXT invariant) |
| `HASHED` | BLAKE2b or Argon2id digest; the preimage is not recoverable |
| `SIGNED` | body plus a Monocypher EdDSA-BLAKE2b signature, verified at load |

Hashing, signing and verification all go through the bundled Monocypher.

Plain cells use API text semantics: `tab_set(..., nil)` stores semantic nil,
while the literal string `nil` is ordinary text.  Existing raw `nil` cells on
disk still read as semantic nil; new literal `nil` values are written as
`n&#105;l` so they round-trip without becoming missing.  Literal double quotes
are written as `&quot;`, newlines as `&#10;`, and ampersands as `&amp;`.
The earlier `__libtab_text64_v1:` carrier remains supported for compatibility,
but new files use entity escaping.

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
minimal counterexample. This is where hash-table bugs live - a resize that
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

- [go-libtab](https://github.com/kiljoy001/go-libtab) - cgo
- py-libtab - CFFI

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
