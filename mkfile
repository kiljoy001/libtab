# libtab: tabular storage in ndb syntax, with hashed, signed and encrypted
# cells backed by Monocypher.
#
#	mk		build libtab.a
#	mk test		build and run the test suite
#	mk clean	remove objects and the archive
#
# Built with plan9port by default.  On native amd64 Plan 9, override the tool
# variables: mk 'CC=6c' 'LD=6l' 'AR=ar' 'O=6' test

# plan9port supplies the C compiler wrappers; there is no $objtype here.
CC=9c
LD=9l
AR=9ar
O=o

LIB=libtab.a

OFILES=\
	tab_codec.$O\
	tab_create.$O\
	tab_emit.$O\
	tab_encrypted.$O\
	tab_error.$O\
	tab_hashed.$O\
	tab_iter.$O\
	tab_open.$O\
	tab_persist.$O\
	tab_row.$O\
	tab_rowmap.$O\
	tab_serialize.$O\
	tab_signed.$O\
	tab_text.$O\
	tab_writer.$O\
	monocypher.$O\
	stub_9pclient.$O\
	getrandom_compat.$O\

HFILES=\
	libtab.h\
	tab_internal.h\
	monocypher.h\

CFLAGS=$CFLAGS -I.

all:V: $LIB

$LIB: $OFILES
	$AR rvc $LIB $OFILES

%.$O: %.c $HFILES
	$CC $CFLAGS -o $target $stem.c

test:V: $LIB
	$CC $CFLAGS -o tests/test_libtab.$O tests/test_libtab.c
	$LD -o tests/test_libtab tests/test_libtab.$O $LIB
	tests/test_libtab

# Property tests, using theft. The property runner is host C and libtab is
# Plan 9 C, so they meet through tests/shim.c and are compiled separately.
THEFT=tests/vendor/theft

# theft is vendored as source and built here rather than committed, so the
# archive can never drift from the sources beside it.
$THEFT/build/libtheft.a:
	cd $THEFT && make build/libtheft.a

prop:V: $LIB $THEFT/build/libtheft.a
	$CC $CFLAGS -o tests/shim.$O tests/shim.c
	cc -std=c99 -g -O1 -I$THEFT/inc -Itests -c tests/prop_libtab.c -o tests/prop_libtab.o
	cc -o tests/prop_libtab tests/prop_libtab.o tests/shim.$O $LIB $THEFT/build/libtheft.a -L$PLAN9/lib -lndb -lbio -l9 -lpthread -lm
	tests/prop_libtab

# Both suites under AddressSanitizer and UndefinedBehaviorSanitizer. Leaks and
# undefined behaviour do not show up in a passing functional run.
SAN='-fsanitize=address,undefined' '-fno-omit-frame-pointer' -g

sanitize:V: $THEFT/build/libtheft.a
	rm -f *.$O libtab-asan.a
	$CC $SAN $CFLAGS tab_codec.c tab_create.c tab_emit.c tab_encrypted.c tab_error.c tab_hashed.c tab_iter.c tab_open.c tab_persist.c tab_row.c tab_rowmap.c tab_serialize.c tab_signed.c tab_text.c tab_writer.c monocypher.c stub_9pclient.c getrandom_compat.c
	$AR rvc libtab-asan.a *.$O
	$CC $SAN $CFLAGS -o tests/test_libtab.$O tests/test_libtab.c
	$LD $SAN -o tests/test_libtab-asan tests/test_libtab.$O libtab-asan.a
	tests/test_libtab-asan
	$CC $SAN $CFLAGS -o tests/shim.$O tests/shim.c
	cc -std=c99 $SAN -O1 -I$THEFT/inc -Itests -c tests/prop_libtab.c -o tests/prop_libtab.o
	cc $SAN -o tests/prop_libtab-asan tests/prop_libtab.o tests/shim.$O libtab-asan.a $THEFT/build/libtheft.a -L$PLAN9/lib -lndb -lbio -l9 -lpthread -lm
	tests/prop_libtab-asan
	rm -f *.$O libtab-asan.a

check:V: test prop sanitize

clean:V:
	rm -f *.$O $LIB libtab-asan.a
	rm -f *.6 tests/*.6
	rm -f tests/*.$O tests/*.o
	rm -f tests/test_libtab tests/test_libtab-asan
	rm -f tests/prop_libtab tests/prop_libtab-asan
