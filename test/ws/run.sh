#!/bin/sh
# test/ws/run.sh: the WonderSwan by itself, checked with our own two games
# (mkrom.py), which are in the repository: what they show, play and leave in
# memory, and the loader on them, plain, zipped and damaged. Needs a C
# compiler and Python 3. The sums (sums.txt) are this model's on the day it
# matched MAME on the same two games (test/ws/README.md): a change in one is
# a change in what the machine does.
set -e
here=$(cd "$(dirname "$0")" && pwd)
o=${TMPDIR:-/tmp}/parrotcart-test/ws
rm -rf "$o"; mkdir -p "$o"
py=
for p in python3 python; do "$p" -c 'import sys' >/dev/null 2>&1 && { py=$p; break; }; done
[ -n "$py" ] || { echo "test/ws/run.sh: needs Python 3"; exit 2; }
status=0
"$py" "$here/mkrom.py" --check || status=1
san="-fsanitize=address,undefined -fno-sanitize-recover=undefined"
"$here/build.sh" "$o/host" $san
printf '100 x 1\n100 y 1\n140 x 2\n140 y 2\n180 x 0\n180 y 0\n200 buttons 4\n260 buttons 0\n' > "$o/script"
for t in "testrom.ws -mono" "testrom.wsc"; do
    set -- $t
    got=$("$o/host" "$here/$1" $2 -frames 400 -script "$o/script" -sum)
    want=$(sed -n "s/^$1 //p" "$here/sums.txt")
    if [ "$got" = "$want" ]; then echo "$1: ok"; else echo "FAIL $1: $got, not $want"; status=1; fi
done
${CC:-cc} -O2 -g -Wall -Wextra $san -I"$here/../../src" "$here/loadtest.c" "$here/../../src/load.c" -o "$o/load"
"$py" -I "$here/zips.py" "$here/testrom.wsc" "$o"
"$o/load" "$here/testrom.ws" "$here/testrom.wsc" "$o/stored.zip" "$o/packed.zip" || { echo "FAIL: a good file didn't load"; status=1; }
for f in cut.zip bad.zip none.zip small.wsc; do
    if "$o/load" "$o/$f" >/dev/null; then echo "FAIL: $f loaded"; status=1; fi
done
[ $status = 0 ] && echo "test/ws: all ok"
exit $status
