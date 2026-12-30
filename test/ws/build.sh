#!/bin/sh
# test/ws/build.sh OUT [CFLAGS ...]: the host (host.c)
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${1:?build.sh OUT [CFLAGS]}
shift
${CC:-cc} -O2 -g -Wall -Wextra "$@" "$here/host.c" "$here"/../../src/ws*.c -o "$out"
