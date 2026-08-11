/*
 * Host-C view of the libtab operations the property tests drive.
 *
 * libtab's headers are Plan 9 style (u.h, libc.h) and collide with the host
 * libc that theft needs, so the two are compiled separately and meet here.
 * Every function returns 0 for success and -1 for failure, except the
 * predicates, which return 1, 0, or -1 on error.
 */
#ifndef LIBTAB_TEST_SHIM_H
#define LIBTAB_TEST_SHIM_H

void *shim_create(const char *path);
void *shim_open(const char *path);
void shim_close(void *tab);

int shim_add(void *tab, const char *key);
int shim_set(void *tab, const char *key, const char *value);
int shim_clear(void *tab, const char *key);
int shim_remove(void *tab, const char *key);
int shim_commit(void *tab);

/*
 * A head value is not unique: tab_add_row on an existing key with different
 * cells creates a second, genuinely distinct row, and tab_search returns every
 * match. These report over all matches rather than picking one arbitrarily.
 */
int shim_count(void *tab, const char *key);
int shim_any_cell_equals(void *tab, const char *key, const char *value);
int shim_any_cell_is_nil(void *tab, const char *key);

#endif
