/*
 * Plan 9 side of the property-test shim. Compiled with 9c against libtab's
 * headers; the property tests call these through shim.h with host libc.
 */
#include <u.h>
#include <libc.h>
#include "tab_internal.h"

static TabRow*
find(Tab *t, const char *key)
{
	TabIter *it;
	TabRow *r;

	it = tab_search(t, "k", key);
	if(it == nil)
		return nil;
	r = tab_iter_next(it);
	tab_iter_close(it);
	return r;
}

void*
shim_create(const char *path)
{
	TabColSpec cols[2];

	memset(cols, 0, sizeof cols);
	cols[0].name = "k";
	cols[1].name = "v";
	remove((char*)path);
	return tab_create((char*)path, "prop", cols, 2);
}

void*
shim_open(const char *path)
{
	return tab_open((char*)path);
}

void
shim_close(void *tab)
{
	if(tab != nil)
		tab_close((Tab*)tab);
}

int
shim_add(void *tab, const char *key)
{
	return tab_add_row((Tab*)tab, "k", key) != nil ? 0 : -1;
}

int
shim_set(void *tab, const char *key, const char *value)
{
	TabRow *r = find((Tab*)tab, key);

	if(r == nil)
		return -1;
	return tab_set((Tab*)tab, r, "v", value);
}

int
shim_clear(void *tab, const char *key)
{
	TabRow *r = find((Tab*)tab, key);

	if(r == nil)
		return -1;
	return tab_clear((Tab*)tab, r, "v");
}

int
shim_remove(void *tab, const char *key)
{
	TabRow *r = find((Tab*)tab, key);

	if(r == nil)
		return -1;
	return tab_remove_row((Tab*)tab, r);
}

int
shim_commit(void *tab)
{
	return tab_commit((Tab*)tab);
}

int
shim_count(void *tab, const char *key)
{
	TabIter *it;
	int n = 0;

	it = tab_search((Tab*)tab, "k", key);
	if(it == nil)
		return 0;
	while(tab_iter_next(it) != nil)
		n++;
	tab_iter_close(it);
	return n;
}

int
shim_any_cell_equals(void *tab, const char *key, const char *value)
{
	TabIter *it;
	TabRow *r;
	const char *got;

	it = tab_search((Tab*)tab, "k", key);
	if(it == nil)
		return 0;
	while((r = tab_iter_next(it)) != nil){
		got = tab_get(r, "v");
		if(got != nil && strcmp((char*)got, (char*)value) == 0){
			tab_iter_close(it);
			return 1;
		}
	}
	tab_iter_close(it);
	return 0;
}

int
shim_any_cell_is_nil(void *tab, const char *key)
{
	TabIter *it;
	TabRow *r;

	it = tab_search((Tab*)tab, "k", key);
	if(it == nil)
		return 0;
	while((r = tab_iter_next(it)) != nil){
		if(tab_cell_is_nil(tab_get(r, "v")) != 0){
			tab_iter_close(it);
			return 1;
		}
	}
	tab_iter_close(it);
	return 0;
}
