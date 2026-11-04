#!/bin/sh
# Host tests for the escape-sequence parser (escape_seq.c) and the primitives it
# drives. Links the real renderer through ../../sim/sim_platform.c under
# ASan/UBSan; every case runs as its own process so a sanitizer abort is a FAIL.
#
#   ./run.sh            # run all cases
#   CC=gcc ./run.sh     # pick a compiler (default: cc)
set -e
cd "$(dirname "$0")"

CC="${CC:-cc}"
$CC -DHOST_SIM -O1 -g -w -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -I../../sim -I../../pico_core escape_test.c ../../sim/sim_platform.c \
    -lpthread -o _escape_test

rc=0
for c in $(./_escape_test list); do
    if ./_escape_test "$c" >_escape_test.log 2>&1; then
        echo "PASS  $c"
    else
        echo "FAIL  $c"; sed 's/^/      /' _escape_test.log | head -12; rc=1
    fi
done
rm -f _escape_test.log
exit $rc
