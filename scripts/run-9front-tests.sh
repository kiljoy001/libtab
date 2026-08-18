#!/bin/sh
# Run the libtab test suite on the 9front box over drawterm.
#
#	sh scripts/run-9front-tests.sh
#
# Authentication comes from a plan9port factotum running on this machine;
# drawterm finds it on the namespace socket ($NAMESPACE/factotum) and asks for
# no password.  Start one per boot and give it the key:
#
#	9 factotum
#	echo 'key proto=dp9ik dom=rentonsoftworks.coin user=scott !hex=...' \
#		| 9 9p write factotum/ctl
#
# The key is the 16-byte dp9ik AES key, 32 hex characters, as held in
# /mnt/keys/$user/aeskey on the auth server.  Loading it as !hex needs a
# factotum with the dp9ik keyprompt fix; stock plan9port rejects such a key
# before it reaches p9skcheck.
#
# Without a factotum, drawterm falls back to secstore and prompts on the
# terminal (see cpu.c:378), so this script must then be run interactively.
#
# Only 'mk test' runs there.  'mk prop' and 'mk sanitize' shell out to a host
# cc with -fsanitize= and link -L$PLAN9/lib -lpthread; that is plan9port on
# Linux, not native 9front.

set -e

host=${LIBTAB9_HOST:-dev9p.rentonsoftworks.coin}
auth=${LIBTAB9_AUTH:-Authomatic.rentonsoftworks.coin}
user=${LIBTAB9_USER:-scott}
dir=${LIBTAB9_DIR:-/usr/$user/libtab}

# getns() in drawterm resolves the namespace the same way plan9port does:
# $NAMESPACE, else /tmp/ns.$USER.$DISPLAY.  The display suffix varies, so ask
# plan9port rather than guessing it.
ns=${NAMESPACE:-$(9 namespace 2>/dev/null)}
if [ -n "$ns" ] && [ ! -e "$ns/factotum" ]; then
    echo "$0: no factotum at $ns/factotum; drawterm will prompt for a password" >&2
    echo "$0: start one with: 9 factotum" >&2
fi

# Native amd64 Plan 9 toolchain; the mkfile defaults to the plan9port wrappers.
exec drawterm -h "$host" -a "$auth" -u "$user" -G \
    -c "@{if(! test -d $dir){echo $dir: no such directory >[1=2]; exit nodir}; cd $dir; mk 'CC=6c' 'LD=6l' 'AR=ar' 'O=6' test}"
