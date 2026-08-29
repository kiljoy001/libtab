#!/bin/sh
# Copy the C sources into a binding's vendored directory.
#
#	sh scripts/sync-to.sh ../go-libtab/clibtab
#	sh scripts/sync-to.sh ../py-libtab/vendor/libtab_c
#	sh scripts/sync-to.sh ../9lx/libtab
#
# Bindings vendor a copy because both cgo and CFFI need the sources in-tree.
# Run this after changing anything here, then run that binding's tests: a copy
# that drifts is what this repository was created to stop.

set -e

dest="$1"
if [ -z "$dest" ]; then
    echo "usage: $0 <destination-directory>" >&2
    exit 2
fi
if [ ! -d "$dest" ]; then
    echo "$dest: not a directory" >&2
    exit 1
fi

src=$(cd "$(dirname "$0")/.." && pwd)

for f in tab_codec.c tab_create.c tab_emit.c tab_encrypted.c tab_error.c \
         tab_hashed.c tab_iter.c tab_open.c tab_persist.c tab_row.c \
         tab_rowmap.c tab_serialize.c tab_signed.c tab_text.c tab_writer.c \
         libtab.h tab_internal.h
do
    cp "$src/$f" "$dest/$f"
done

# monocypher sits beside the sources here; some bindings keep it a level up.
if [ ! -f "$dest/monocypher.h" ] && [ -f "$dest/../monocypher.h" ]; then
    sed -i 's|#include "monocypher.h"|#include "../monocypher.h"|' \
        "$dest/tab_hashed.c" "$dest/tab_signed.c" "$dest/tab_encrypted.c"
    echo "adjusted monocypher include path for $dest"
else
    cp "$src/monocypher.c" "$src/monocypher.h" "$dest/" 2>/dev/null || true
fi

echo "synced $(basename "$src") -> $dest"
echo "now run that project's tests."
