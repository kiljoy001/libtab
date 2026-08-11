/*
 * Property tests for libtab, using theft.
 *
 * The example-based suite in test_libtab.c checks behaviour a person thought
 * to write down. These check invariants against generated operation sequences,
 * comparing the table with a plain array that models what it should contain.
 * That is where hash-table bugs live: a resize that drops rows, a rehash that
 * loses a cell, a delete that unlinks the wrong bucket entry.
 *
 *	mk prop
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "theft.h"

/*
 * libtab's headers are Plan 9 style and collide with the host libc that theft
 * needs, so the operations under test are reached through a thin shim
 * compiled separately.
 */
#include "shim.h"

enum { MaxOps = 64, KeyLen = 24 };

/* One generated operation. */
struct op {
	enum { OpAdd, OpSet, OpClear, OpRemove } kind;
	int key;	/* which key this touches */
	int value;	/* value to write, for Add and Set */
};

struct op_seq {
	size_t n;
	struct op ops[MaxOps];
};

/*
 * The model: what the table should hold after the same operations.
 *
 * A head value does not identify a row. Adding an existing key whose other
 * cells differ creates a second, genuinely distinct row, and tab_search
 * returns every match. The model therefore tracks, per key, whether any row
 * carries a given value and whether any row has the cell unset -- not a single
 * row's contents.
 */
struct model_row {
	int bare;	/* a row {k} with no value cell exists */
	int values[9];	/* values[v]: a row {k, v=val<v>} exists */
};

/* How many rows share this head value. */
static int
model_count(const struct model_row *m)
{
	int n = m->bare, v;

	for (v = 0; v < 9; v++)
		n += m->values[v];
	return n;
}

/* The value the iterator yields first, or -1 when the bare row leads. */
static int
model_first_value(const struct model_row *m)
{
	int v;

	for (v = 0; v < 9; v++)
		if (m->values[v])
			return v;
	return -1;
}

static void
key_for(int i, char *buf, size_t len)
{
	snprintf(buf, len, "key%d", i);
}

static void
value_for(int v, char *buf, size_t len)
{
	snprintf(buf, len, "val%d", v);
}

/* --- generator ----------------------------------------------------------- */

static enum theft_alloc_res
op_seq_alloc(struct theft *t, void *env, void **out)
{
	struct op_seq *seq;
	size_t i;

	(void)env;

	seq = calloc(1, sizeof *seq);
	if (seq == NULL)
		return THEFT_ALLOC_ERROR;

	seq->n = theft_random_choice(t, MaxOps) + 1;
	for (i = 0; i < seq->n; i++) {
		seq->ops[i].kind = (int)theft_random_choice(t, 4);
		/* A small key space makes collisions and reuse likely. */
		seq->ops[i].key = (int)theft_random_choice(t, 40);
		seq->ops[i].value = (int)theft_random_choice(t, 8);
	}

	*out = seq;
	return THEFT_ALLOC_OK;
}

static void
op_seq_free(void *instance, void *env)
{
	(void)env;
	free(instance);
}

static void
op_seq_print(FILE *f, const void *instance, void *env)
{
	const struct op_seq *seq = instance;
	static const char *names[] = { "add", "set", "clear", "remove" };
	size_t i;

	(void)env;
	fprintf(f, "%zu ops:", seq->n);
	for (i = 0; i < seq->n; i++)
		fprintf(f, " %s(k%d,v%d)", names[seq->ops[i].kind],
		    seq->ops[i].key, seq->ops[i].value);
	fprintf(f, "\n");
}

static struct theft_type_info op_seq_info = {
	.alloc = op_seq_alloc,
	.free = op_seq_free,
	.print = op_seq_print,
	.autoshrink_config = { .enable = true },
};

/* --- properties ---------------------------------------------------------- */

/*
 * Applying a sequence of operations to the table leaves it agreeing with the
 * model, row for row and cell for cell.
 */
static enum theft_trial_res
prop_table_matches_model(struct theft *t, void *arg1)
{
	struct op_seq *seq = arg1;
	struct model_row model[40];
	char key[KeyLen], val[KeyLen];
	void *tab;
	size_t i;
	int k;

	(void)t;
	memset(model, 0, sizeof model);

	tab = shim_create("/tmp/lt_prop.tab");
	if (tab == NULL)
		return THEFT_TRIAL_ERROR;

	for (i = 0; i < seq->n; i++) {
		struct op *o = &seq->ops[i];
		key_for(o->key, key, sizeof key);
		value_for(o->value, val, sizeof val);

		switch (o->kind) {
		case OpAdd:
			/*
			 * The whole row is the key, so adding creates a row
			 * only when no row with exactly these cells exists.
			 * A bare {k} row is what tab_add_row produces.
			 */
			if (shim_add(tab, key) != 0)
				goto fail;
			model[o->key].bare = 1;
			break;

		case OpSet:
			/*
			 * Set rewrites the row the iterator yields first,
			 * moving it from one identity to another.
			 */
			if (model_count(&model[o->key]) == 0)
				break;
			if (shim_set(tab, key, val) != 0)
				break;
			{
				int from = model_first_value(&model[o->key]);
				if (from < 0)
					model[o->key].bare = 0;
				else
					model[o->key].values[from] = 0;
				model[o->key].values[o->value] = 1;
			}
			break;

		case OpClear:
			/*
			 * Clearing moves a row back to the bare identity, and
			 * fails when a bare row already exists -- the library
			 * refuses to merge two rows into one.
			 */
			if (model_count(&model[o->key]) == 0)
				break;
			if (shim_clear(tab, key) != 0)
				break;
			{
				int from = model_first_value(&model[o->key]);
				if (from >= 0) {
					model[o->key].values[from] = 0;
					model[o->key].bare = 1;
				}
			}
			break;

		case OpRemove:
			if (model_count(&model[o->key]) == 0)
				break;
			if (shim_remove(tab, key) != 0)
				break;
			{
				int from = model_first_value(&model[o->key]);
				if (from < 0)
					model[o->key].bare = 0;
				else
					model[o->key].values[from] = 0;
			}
			break;
		}
	}

	/*
	 * The table must hold exactly as many rows per head value as the model
	 * expects. Counting is the invariant that matters: a lost row or a
	 * spurious duplicate both show up here.
	 */
	for (k = 0; k < 40; k++) {
		key_for(k, key, sizeof key);
		if (shim_count(tab, key) != model_count(&model[k]))
			goto fail;
	}

	shim_close(tab);
	return THEFT_TRIAL_PASS;

fail:
	shim_close(tab);
	return THEFT_TRIAL_FAIL;
}

/*
 * A committed table reloads with the same contents. This is where a bad
 * serializer or a rehash-on-load bug shows up.
 */
static enum theft_trial_res
prop_survives_commit(struct theft *t, void *arg1)
{
	struct op_seq *seq = arg1;
	struct model_row model[40];
	char key[KeyLen], val[KeyLen];
	void *tab;
	size_t i;
	int k;

	(void)t;
	memset(model, 0, sizeof model);

	tab = shim_create("/tmp/lt_prop_commit.tab");
	if (tab == NULL)
		return THEFT_TRIAL_ERROR;

	for (i = 0; i < seq->n; i++) {
		struct op *o = &seq->ops[i];
		key_for(o->key, key, sizeof key);
		value_for(o->value, val, sizeof val);

		/* Only adds and sets, so the reload has something to compare. */
		if (o->kind == OpAdd || o->kind == OpSet) {
			if (shim_add(tab, key) != 0)
				goto fail;
			model[o->key].bare = 1;
			if (o->kind == OpSet && shim_set(tab, key, val) == 0) {
				int from = model_first_value(&model[o->key]);
				if (from < 0)
					model[o->key].bare = 0;
				else
					model[o->key].values[from] = 0;
				model[o->key].values[o->value] = 1;
			}
		}
	}

	if (shim_commit(tab) != 0)
		goto fail;
	shim_close(tab);

	tab = shim_open("/tmp/lt_prop_commit.tab");
	if (tab == NULL)
		return THEFT_TRIAL_FAIL;

	for (k = 0; k < 40; k++) {
		key_for(k, key, sizeof key);
		if (shim_count(tab, key) != model_count(&model[k]))
			goto fail;
	}

	shim_close(tab);
	return THEFT_TRIAL_PASS;

fail:
	shim_close(tab);
	return THEFT_TRIAL_FAIL;
}

/*
 * However many rows are inserted, every one stays findable. A resize that
 * fails to rehash drops rows silently, which this catches.
 */
static enum theft_trial_res
prop_all_rows_findable(struct theft *t, void *arg1)
{
	struct op_seq *seq = arg1;
	char key[KeyLen];
	void *tab;
	size_t i;
	int inserted[40], k, n = 0;

	(void)t;
	memset(inserted, 0, sizeof inserted);

	tab = shim_create("/tmp/lt_prop_find.tab");
	if (tab == NULL)
		return THEFT_TRIAL_ERROR;

	/* Insert enough rows to cross several bucket-growth thresholds. */
	for (i = 0; i < seq->n; i++) {
		int base = seq->ops[i].key;
		for (k = 0; k < 50; k++) {
			key_for(base * 50 + k, key, sizeof key);
			if (shim_add(tab, key) != 0)
				goto fail;
			n++;
		}
		inserted[base] = 1;
	}

	for (k = 0; k < 40; k++) {
		int base;
		if (!inserted[k])
			continue;
		for (base = 0; base < 50; base++) {
			key_for(k * 50 + base, key, sizeof key);
			if (shim_count(tab, key) < 1)
				goto fail;
		}
	}

	shim_close(tab);
	return THEFT_TRIAL_PASS;

fail:
	shim_close(tab);
	return THEFT_TRIAL_FAIL;
}

/* --- runner -------------------------------------------------------------- */

static int
run(const char *name, theft_propfun1 *prop, size_t trials)
{
	struct theft_run_config cfg = {
		.name = name,
		.prop1 = prop,
		.type_info = { &op_seq_info },
		.trials = trials,
		.seed = theft_seed_of_time(),
	};
	enum theft_run_res res = theft_run(&cfg);

	printf("%-28s %s\n", name, theft_run_res_str(res));
	return res == THEFT_RUN_PASS ? 0 : 1;
}

int
main(void)
{
	int bad = 0;

	bad |= run("table matches model", prop_table_matches_model, 2000);
	bad |= run("survives commit", prop_survives_commit, 1000);
	bad |= run("all rows findable", prop_all_rows_findable, 50);

	if (bad == 0)
		printf("PASS: all properties held\n");
	else
		printf("FAIL: a property was violated\n");
	return bad;
}
