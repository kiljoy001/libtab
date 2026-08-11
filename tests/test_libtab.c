/*
 * Tests for libtab, run against the library directly rather than through a
 * language binding. Every merged fix has a case here: the semantic-nil model,
 * cell mutation, row removal, and hash-bucket growth.
 *
 *	mk test
 */
#include <u.h>
#include <libc.h>
#include "tab_internal.h"

static int failures;
static int checks;

static void
ok(int cond, char *what)
{
	checks++;
	if(cond)
		return;
	failures++;
	fprint(2, "FAIL: %s\n", what);
}

static void
okstr(const char *got, const char *want, char *what)
{
	checks++;
	if(got == nil)
		got = "(nil)";
	if(want == nil)
		want = "(nil)";
	if(strcmp((char*)got, (char*)want) == 0)
		return;
	failures++;
	fprint(2, "FAIL: %s: got %q want %q\n", what, got, want);
}

/* find returns the first row whose col equals value, or nil. */
static TabRow*
find(Tab *t, const char *col, const char *value)
{
	TabIter *it;
	TabRow *r;

	it = tab_search(t, col, value);
	if(it == nil)
		return nil;
	r = tab_iter_next(it);
	tab_iter_close(it);
	return r;
}

static Tab*
fresh(char *path, int ncols)
{
	TabColSpec cols[3];

	memset(cols, 0, sizeof cols);
	cols[0].name = "k";
	cols[1].name = "v";
	cols[2].name = "w";

	remove(path);
	return tab_create(path, "test", cols, ncols);
}

/* A committed table must reload with the same cells. */
static void
test_roundtrip(void)
{
	Tab *t;
	TabRow *r;
	char *path = "/tmp/lt_roundtrip.tab";

	t = fresh(path, 2);
	ok(t != nil, "create table");
	if(t == nil)
		return;

	r = tab_add_row(t, "k", "alpha");
	ok(r != nil, "add row");
	ok(tab_set(t, r, "v", "one") == 0, "set cell");
	ok(tab_commit(t) == 0, "commit");
	tab_close(t);

	t = tab_open(path);
	ok(t != nil, "reopen");
	if(t == nil)
		return;
	r = find(t, "k", "alpha");
	ok(r != nil, "find row after reopen");
	if(r != nil)
		okstr(tab_get(r, "v"), "one", "cell survives commit");
	tab_close(t);
	remove(path);
}

/* tab_set replaces one cell and leaves its siblings alone. */
static void
test_set_replaces_one_cell(void)
{
	Tab *t;
	TabRow *a, *b;
	char *path = "/tmp/lt_set.tab";

	t = fresh(path, 2);
	if(t == nil){
		ok(0, "create for set test");
		return;
	}
	a = tab_add_row(t, "k", "first");
	b = tab_add_row(t, "k", "second");
	tab_set(t, a, "v", "A");
	tab_set(t, b, "v", "B");
	tab_commit(t);

	ok(tab_set(t, a, "v", "CHANGED") == 0, "set existing cell");
	tab_commit(t);
	tab_close(t);

	t = tab_open(path);
	if(t == nil){
		ok(0, "reopen after set");
		return;
	}
	a = find(t, "k", "first");
	b = find(t, "k", "second");
	okstr(tab_get(a, "v"), "CHANGED", "target cell updated");
	okstr(tab_get(b, "v"), "B", "sibling cell untouched");
	tab_close(t);
	remove(path);
}

/* A missing cell and the literal "nil" are both semantically nil. */
static void
test_nil_semantics(void)
{
	Tab *t;
	TabRow *r;
	char *path = "/tmp/lt_nil.tab";

	ok(tab_cell_is_nil(nil) != 0, "null pointer is nil");
	ok(tab_cell_is_nil("nil") != 0, "literal nil is nil");
	ok(tab_cell_is_nil("value") == 0, "ordinary value is not nil");

	t = fresh(path, 3);
	if(t == nil){
		ok(0, "create for nil test");
		return;
	}
	r = tab_add_row(t, "k", "row");
	tab_set(t, r, "v", "set");
	/* w is never set, so it reads as nil rather than empty. */
	ok(tab_get(r, "w") == nil, "unset cell reads as nil");
	tab_close(t);
	remove(path);
}

/* tab_clear removes a cell; the row survives. */
static void
test_clear_cell(void)
{
	Tab *t;
	TabRow *r;
	char *path = "/tmp/lt_clear.tab";

	t = fresh(path, 2);
	if(t == nil){
		ok(0, "create for clear test");
		return;
	}
	r = tab_add_row(t, "k", "row");
	tab_set(t, r, "v", "present");
	tab_commit(t);

	ok(tab_clear(t, r, "v") == 0, "clear cell");
	tab_commit(t);
	tab_close(t);

	t = tab_open(path);
	if(t == nil){
		ok(0, "reopen after clear");
		return;
	}
	r = find(t, "k", "row");
	ok(r != nil, "row survives clearing a cell");
	if(r != nil)
		ok(tab_cell_is_nil(tab_get(r, "v")) != 0, "cleared cell reads nil");
	tab_close(t);
	remove(path);
}

/* Row identity is the head column, so duplicates are rejected. */
static void
test_duplicate_rejected(void)
{
	Tab *t;
	TabRow *first, *second;
	char *path = "/tmp/lt_dup.tab";

	t = fresh(path, 2);
	if(t == nil){
		ok(0, "create for duplicate test");
		return;
	}
	first = tab_add_row(t, "k", "same");
	ok(first != nil, "first row added");
	second = tab_add_row(t, "k", "same");
	ok(second == first || second == nil, "duplicate head value does not create a second row");
	tab_close(t);
	remove(path);
}

/*
 * Hash buckets must grow with the table.
 *
 * Before the growth fix a table built by tab_create kept its initial 16
 * buckets however many rows arrived, so every bucket walk became a full scan
 * with an allocation per step: 160k rows took 126s. This inserts enough rows
 * to cross several growth thresholds and asserts the time stays sane.
 */
static void
test_bucket_growth(void)
{
	Tab *t;
	char key[32];
	int i;
	vlong start, elapsed;
	char *path = "/tmp/lt_growth.tab";
	enum { Nrows = 20000 };

	t = fresh(path, 2);
	if(t == nil){
		ok(0, "create for growth test");
		return;
	}

	start = nsec();
	for(i = 0; i < Nrows; i++){
		snprint(key, sizeof key, "key%d", i);
		if(tab_add_row(t, "k", key) == nil){
			ok(0, "insert during growth test");
			tab_close(t);
			remove(path);
			return;
		}
	}
	elapsed = nsec() - start;

	/*
	 * tab_create establishes a canonical nil row that rows collapse into
	 * when emptied, so the index holds one more entry than we inserted.
	 */
	ok(t->nentries == Nrows + 1, "every row is indexed, plus the canonical nil row");
	/* With growth the bucket count tracks the row count. */
	ok(t->mask + 1 > 16, "bucket array grew past its initial size");

	/*
	 * Quadratic behaviour showed as seconds for tens of thousands of rows.
	 * Ten seconds is far above a healthy result and far below the old one.
	 */
	ok(elapsed < 10LL*1000*1000*1000, "20k inserts complete in under ten seconds");
	print("\t%d rows in %.3f s (%.1f us/row, %ud buckets)\n",
		Nrows, (double)elapsed/1e9, (double)elapsed/1000.0/Nrows, t->mask + 1);

	tab_close(t);
	remove(path);
}

/* Lookups must stay correct once the bucket array has been rehashed. */
static void
test_lookup_after_growth(void)
{
	Tab *t;
	TabRow *r;
	char key[32];
	int i;
	char *path = "/tmp/lt_lookup.tab";
	enum { Nrows = 5000 };

	t = fresh(path, 2);
	if(t == nil){
		ok(0, "create for lookup test");
		return;
	}
	for(i = 0; i < Nrows; i++){
		snprint(key, sizeof key, "key%d", i);
		tab_add_row(t, "k", key);
	}

	/* Every key must still be findable after the rehashes. */
	for(i = 0; i < Nrows; i += 97){
		snprint(key, sizeof key, "key%d", i);
		r = find(t, "k", key);
		if(r == nil){
			ok(0, "row lost after bucket growth");
			tab_close(t);
			remove(path);
			return;
		}
	}
	ok(1, "sampled rows all found after growth");

	r = find(t, "k", "absent");
	ok(r == nil, "missing key is not found");

	tab_close(t);
	remove(path);
}

/*
 * A schema with a bad column must be rejected.
 *
 * This exercises the error path free_col guards, but cannot observe the leak
 * itself: a functional test sees only that the open failed. Run this case
 * under valgrind to check the free.
 */
static void
test_rejects_bad_schema(void)
{
	Tab *t;
	char *path = "/tmp/lt_badschema.tab";
	int fd;
	char *text =
		"schema=test\n"
		"\tcol=k\n"
		"\tcol=k\n"		/* duplicate column */
		"\n";

	remove(path);
	fd = create(path, OWRITE, 0644);
	if(fd < 0){
		ok(0, "write malformed schema");
		return;
	}
	write(fd, text, strlen(text));
	close(fd);

	t = tab_open(path);
	ok(t == nil, "duplicate column is rejected");
	if(t != nil)
		tab_close(t);
	remove(path);
}

/*
 * Mutation cost of a full-table write.
 *
 * test_bucket_growth() only calls tab_add_row, so it exercises the bucket
 * array but never the rehash path -- reverting the two row-lookup fixes
 * leaves all its checks passing. A real writer sets cells too, and that is
 * where the remaining quadratic term lived:
 *
 *   tab_rowmap_rehash() took an Ndbtuple* and walked t->rows[] to find its
 *   owning TabRow, although every caller had that row already; and
 *   tab_add_row() rescanned t->rows[] after a dedup that already matched
 *   the row in its bucket.
 *
 * With bucket growth but neither lookup fix: 40k records 4.29 s, 80k
 * 19.50 s, 160k 82.96 s. With both: 0.162 / 0.328 / 0.641 s.
 *
 * Mutation testing attributes all of the measurable gain to the dedup
 * rescan. Reverting it alone fails this check; reverting the rehash rescan
 * alone does not, and instrumenting the counter explains why:
 * tab_rowmap_rehash_row() fires exactly *once* across a suite issuing
 * 240,000 tab_set calls. tab_set only rehashes when a mutation changes the
 * row's canonical hash, and filling cells on a row keyed by its head value
 * does not. That mutant is equivalent for every workload here -- it
 * modifies code that effectively never runs -- so no test catches it and
 * none should. The rehash fix stays as insurance for callers that do
 * mutate head values, not because anything here measures it.
 *
 * Asserting scaling rather than absolute time. A wall-clock threshold is
 * unreliable on a loaded machine -- an earlier version of this measurement
 * produced a 3.27x ratio on correct code -- so the bound is deliberately
 * loose. Quadratic gives ~4x for a 2x row count; anything under 3x is
 * linear enough.
 */
static void
test_set_scaling(void)
{
	Tab *t;
	TabRow *r;
	char key[32], *path = "/tmp/lt_setscale.tab";
	int pass, i, n;
	vlong start, small, big;
	double ratio;
	enum { Nsmall = 40000, Nbig = 80000 };

	small = big = 0;
	for(pass = 0; pass < 2; pass++){
		n = pass == 0 ? Nsmall : Nbig;
		t = fresh(path, 3);
		if(t == nil){
			ok(0, "create for set-scaling test");
			return;
		}
		start = nsec();
		for(i = 0; i < n; i++){
			/* Reuse the head value across groups of rows. A
			 * writer keyed on something coarser than the row --
			 * sigil's store_commit keys every paragraph of a file
			 * on the same path -- drives tab_add_row down its
			 * dedup path, which is where the second rescan lived.
			 * Unique keys never reach it. */
			snprint(key, sizeof key, "k%d", i / 8);
			r = tab_add_row(t, "k", key);
			if(r == nil){
				ok(0, "insert during set-scaling test");
				tab_close(t);
				remove(path);
				return;
			}
			/* Two mutations per row: tab_set is what routes
			 * through the row index, and the cost being guarded
			 * here is per-set, not per-insert. */
			tab_set(t, r, "c1", "x");
			tab_set(t, r, "c2", "y");
		}
		if(pass == 0)
			small = nsec() - start;
		else
			big = nsec() - start;
		tab_close(t);
		remove(path);
	}

	if(small <= 0){
		ok(0, "set-scaling timing is usable");
		return;
	}
	ratio = (double)big / (double)small;
	ok(ratio < 3.0, "2x rows costs under 3x time with cell mutation");
	print("\t%d->%d rows with 2 sets each: %.3f s -> %.3f s (%.2fx)\n",
		Nsmall, Nbig, (double)small/1e9, (double)big/1e9, ratio);
}

/*
 * Dedup must never insert a byte-identical row, however large the table.
 *
 * One duplicate is a complete failure, not a degraded index: tab_commit
 * would write two rows for one logical record and tab_open would read them
 * back as distinct.
 *
 * Re-add in reverse. Ascending order hides a broken rehash, because a
 * stranded key tends to be revisited while its bucket is still the one it
 * was stranded from -- a mutant that drops one bucket per resize yields
 * ~15 duplicates in reverse and none ascending.
 */
static void
test_dedup_after_growth(void)
{
	Tab *t;
	TabIter *it;
	char key[32], *path = "/tmp/lt_dedup.tab";
	int i, before, after;
	enum { Nrows = 8000 };

	t = fresh(path, 2);
	if(t == nil){
		ok(0, "create for dedup test");
		return;
	}
	for(i = 0; i < Nrows; i++){
		snprint(key, sizeof key, "d%d", i);
		tab_add_row(t, "k", key);
	}
	before = 0;
	it = tab_iter(t);
	while(tab_iter_next(it) != nil)
		before++;
	tab_iter_close(it);

	for(i = Nrows - 1; i >= 0; i--){
		snprint(key, sizeof key, "d%d", i);
		tab_add_row(t, "k", key);
	}
	after = 0;
	it = tab_iter(t);
	while(tab_iter_next(it) != nil)
		after++;
	tab_iter_close(it);

	ok(after == before, "re-adding every row inserts nothing");
	if(after != before)
		print("\t%d duplicates after re-add\n", after - before);

	tab_close(t);
	remove(path);
}

void
main(void)
{
	test_roundtrip();
	test_set_replaces_one_cell();
	test_nil_semantics();
	test_clear_cell();
	test_duplicate_rejected();
	test_bucket_growth();
	test_lookup_after_growth();
	test_set_scaling();
	test_dedup_after_growth();
	test_rejects_bad_schema();

	if(failures == 0)
		print("PASS: %d checks\n", checks);
	else
		print("FAIL: %d of %d checks failed\n", failures, checks);
	exits(failures == 0 ? nil : "failures");
}
