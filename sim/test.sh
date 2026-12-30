#!/bin/sh
# sim/test.sh [NAME...] -- the simulator, checked headless: the kit's
# examples and the template's plugin, each built with sim/run.sh and run
# with --headless and a script of inputs, as test/run.sh runs them on the
# models alone. No window opens and nothing plays.
#
# For each: the log must say what test/run.sh's does; the picture must be a
# 256x192 screenshot; and where test/run.sh has run first (its pictures in
# $TMPDIR/parrotcart-test), the simulator's picture and log must be the
# same as its. Beyond that, what only the simulator does: the Sound
# example's scale, in tune in the WAV; the SD card as a folder, the save
# landing in it as a file; a file opened with --open.
#
#   sim/test.sh                 everything
#   sim/test.sh sound sd-card   just those
#   sim/test.sh --plugin        the plugin's own (its part below)
#
# The names: hello screen sound usb-gamepad usb-keyboard-mouse usb-midi-out
# sd-card open-file frames samples two-controllers psram lua vdp usb
# midi-timed font timers leave vendor. Pictures and logs: build-sim/test/.
set -e
# (on Windows, in Git Bash or MSYS2: C:/... paths throughout, and the shell
# told not to turn the card's "/NOTES/..." into a path on this computer)
kit=$(cd "$(dirname "$0")/.." && { pwd -W 2>/dev/null || pwd; })
export MSYS_NO_PATHCONV=1 MSYS2_ARG_CONV_EXCL='*'
out=$kit/build-sim/test
host=${TMPDIR:-/tmp}/parrotcart-test
mkdir -p "$out"
export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy  # (the simulator insists, headless, anyway)
py=
for p in python3 python; do "$p" -c 'import sys' >/dev/null 2>&1 && { py=$p; break; }; done
[ -n "$py" ] || { echo "sim/test.sh: needs Python 3"; exit 2; }
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) windows=1 ;; *) windows=0 ;; esac
status=0
# the tests, as test/run.sh finds them: each name given to wanted as a
# command; --plugin, the ones in the plugin's part
test_names() {
    grep -v '^[[:space:]]*#' | grep -oE '(^|[;&|{!]|then|do|if)[[:space:]]*wanted[[:space:]]+["'"'"']?[A-Za-z0-9_-]+' |
        sed 's/.*wanted[[:space:]][[:space:]]*["'"'"']*//' | sort -u
}
names=$(test_names < "$0")
plugin_names=$(sed -n '/^# ---- the plugin in src\//,/^# ---- the examples ----/p' "$0" | test_names)
asked=
for want in "$@"; do
    if [ "$want" = --plugin ]; then
        [ -n "$plugin_names" ] || { echo "sim/test.sh: --plugin, but the plugin's part has no tests" >&2; exit 2; }
        asked="$asked $plugin_names"; continue
    fi
    printf '%s\n' "$names" | grep -qx -- "$want" || {
        echo "sim/test.sh: no test called \"$want\". The tests:" $names >&2
        exit 2
    }
    asked="$asked $want"
done
ONLY=$(echo $asked)
wanted() { [ -z "$ONLY" ] && return 0; case " $ONLY " in *" $1 "*) return 0 ;; esac; return 1; }
fail() { echo "  FAIL: $*"; status=1; }
compared=0

# run NAME DIR [simulator options] -- the plugin in DIR, headless; o= its
# output, $out/NAME. A run clears that folder only if a run made it (it holds
# .sim-test, or run.txt from an older sim/test.sh), so a card folder with the
# test's name is left alone and the test fails.
run() {
    name=$1; dir=$2; shift 2
    o=$out/$name
    echo "$name"
    skip=
    if [ -e "$o" ] && [ ! -f "$o/.sim-test" ] && [ ! -f "$o/run.txt" ] && [ -n "$(ls -A "$o" 2>/dev/null)" ]; then
        fail "$o isn't a test's output, so it stays: give the test or that folder another name"
        skip=1; return 0
    fi
    rm -rf "$o"; mkdir -p "$o"; : > "$o/.sim-test"
    [ -d "$dir" ] || { echo "  (not here: $dir)"; skip=1; return 0; }
    if "$kit/sim/run.sh" "$dir" --headless --out "$o" "$@" >"$o/run.txt" 2>&1; then :; else
        fail "the simulator stopped with an error:"; sed 's/^/    /' "$o/run.txt" | tail -15
    fi
    # (warnings fail the check, as in test/run.sh; not MSVC's, about code written for GCC)
    if grep -q 'compiler warnings' "$o/run.txt"; then
        if [ $windows = 1 ]; then grep 'compiler warnings' "$o/run.txt"; else fail "$(grep 'compiler warnings' "$o/run.txt")"; fi
    fi
    grep '^  [0-9]* ms' "$o/run.txt" || true
    [ -f "$o/screen.png" ] && { "$py" -I "$kit/tools/png256.py" check "$o/screen.png" >/dev/null || fail "screen.png isn't a 256x192 screenshot"; }
    same_as "$name"
}

# midi_log FILE LINE... -- what --midi-log wrote: these lines, no others
midi_log() {
    [ -z "$skip" ] || return 0
    f=$1; shift
    printf '%s\n' "$@" > "$f.want"
    cmp -s "$f" "$f.want" || { fail "$f isn't what the plugin should have sent:"; diff "$f.want" "$f" | head -8 | sed 's/^/    /'; }
}

# same_as NAME [picture] -- the last run's picture and log against test/run.sh's
# NAME, if it has run (the picture only: a card folder isn't macOS's image, so
# its sector reads, and the log's times, differ)
same_as() {
    [ -z "$skip" ] && [ -f "$host/$1/screen.png" ] || return 0
    compared=$((compared + 1))
    if "$py" -I "$kit/tools/png256.py" same "$o/screen.png" "$host/$1/screen.png" >"$o/same.txt" 2>&1; then
        echo "  test/host: the same picture"
    else fail "the picture isn't test/host's $1: $(cat "$o/same.txt")"; fi
    if [ "$2" != picture ] && [ -f "$host/$1/log.txt" ] && ! cmp -s "$o/log.txt" "$host/$1/log.txt"; then
        fail "the log isn't test/host's $1:"; diff "$host/$1/log.txt" "$o/log.txt" | head -8 | sed 's/^/    /'
    fi
}

# expect PATTERN... -- in the last run's log (grep -E); one that starts
# with ! must not be in it
expect() {
    [ -z "$skip" ] || return 0
    for want in "$@"; do
        case $want in
        !*) ! grep -Eq -- "${want#!}" "$o/log.txt" || fail "$o/log.txt has: ${want#!}" ;;
        *) grep -Eq -- "$want" "$o/log.txt" || fail "nothing in $o/log.txt matches: $want" ;;
        esac
    done
}

# save_check FILE MAGIC RUNS -- a save file a plugin wrote in a card folder:
# 512 bytes, starting with MAGIC, a run count at byte 8 (as test/run.sh's
# card_check reads it on a card image)
save_check() {
    got=$("$py" -I -c 'import struct,sys; d=open(sys.argv[1],"rb").read(); print(len(d), d[:len(sys.argv[2])].decode(), struct.unpack_from("<I", d, 8)[0])' "$1" "$2" 2>&1) || true
    if [ "$got" = "512 $2 $3" ]; then echo "  the folder: $(basename "$1") is 512 bytes, run $3"
    else fail "$1: $got (wanted run $3)"; fi
}

# a card, as a folder: test/run.sh's tree
tree() {
    rm -rf "$1"
    mkdir -p "$1/NOTES" "$1/PLUGINS"
    printf 'Hello from the card.\nThis is the first file.\n' > "$1/A first file.txt"
    i=1; : > "$1/NOTES/Long story.txt"
    while [ $i -le 60 ]; do echo "Line $i of a story long enough to scroll, and to wrap around the screen's 30 columns." >> "$1/NOTES/Long story.txt"; i=$((i + 1)); done
}

# ---- the plugin in src/ (tools/new-plugin.py rewrites this part) ----
# With our own two games (test/ws/mkrom.py), as in test/run.sh, whose
# defines these are too.
wswan_defines="--define NESCV_PCM --define NESCV_FAST_KEYS --define NESCV_MEMO_BITS=10"
if wanted wswan; then
    run wswan "$kit/src" $wswan_defines --ms 3000 --script "500:joy=up+fire 900:joy= 1200:key=5 1500:key= 2000:joy=fire2 2300:joy="
    expect 'note "NO GAME YET"' 'back to the menu'
fi
if wanted wswan-card; then
    tree "$out/card"
    mkdir -p "$out/card/WonderSwan"
    cp "$kit/test/ws/testrom.ws" "$out/card/WonderSwan/Test one.ws"
    cp "$kit/test/ws/testrom.wsc" "$out/card/WonderSwan/Side.wsc"
    for n in 1 2; do
        run "wswan-card-folder-$n" "$kit/src" $wswan_defines --card "$out/card" --open 'WonderSwan/Test one.ws' --ms 8000 --script "4000:joy=right 5000:joy=down+fire2 6000:joy="
        expect 'note "WonderSwan [0-9]+/s' 'back to the menu' "on_exit's function"
        [ -n "$skip" ] || "$py" -I - "$out/card/WonderSwan/Test one.sav" $n <<'PY' || fail "the game's save isn't its start number $n"
import struct, sys
d = open(sys.argv[1], 'rb').read()
half = len(d) // 2
good = [(struct.unpack_from('<I', d, k + 8)[0], k) for k in (0, half) if d[k:k + 8] == b'WSWANSV1']
sys.exit(not good or struct.unpack_from('<H', d, max(good)[1] + 512 + 0x1000)[0] != int(sys.argv[2]))
PY
    done
    # its newest copy spoiled, as a power cut would: the one before it is used, which had 1 start, so 2 again
    [ -n "$skip" ] || "$py" -I - "$out/card/WonderSwan/Test one.sav" <<'PY'
import struct, sys
d = bytearray(open(sys.argv[1], 'rb').read())
half = len(d) // 2
k = max((struct.unpack_from('<I', d, k + 8)[0], k) for k in (0, half))[1]
d[k + 512 + 0x1000] ^= 0xFF
open(sys.argv[1], 'wb').write(d)
PY
    run wswan-card-folder-cut "$kit/src" $wswan_defines --card "$out/card" --open 'WonderSwan/Test one.ws' --ms 6000
    [ -n "$skip" ] || "$py" -I - "$out/card/WonderSwan/Test one.sav" <<'PY' || fail "a spoiled save didn't fall back to the copy before it"
import struct, sys
d = open(sys.argv[1], 'rb').read()
half = len(d) // 2
k = max((struct.unpack_from('<I', d, k + 8)[0], k) for k in (0, half))[1]
sys.exit(struct.unpack_from('<H', d, k + 512 + 0x1000)[0] != 2)
PY
    run wswan-side-folder "$kit/src" $wswan_defines --card "$out/card" --open WonderSwan/Side.wsc --ms 6000
    expect 'note "WonderSwan [0-9]+/s' 'back to the menu'
fi
if wanted wswan-usb; then
    run wswan-usb-folder "$kit/src" $wswan_defines --card "$out/card" --open WonderSwan/Side.wsc --ms 5000 --script "2500:pad=south+l 2700:lstick=1500,-900 3500:rstick=-2048,2047 4000:pad=east+up"
    expect 'usb: the port is a host' 'back to the menu'
fi
# ---- the examples ----
# (left out with examples/: tools/new-plugin.py --examples keeps them)

[ $compared = 0 ] && echo "(no test/host pictures to compare with: test/run.sh hasn't run here)"
[ $status = 0 ] && echo "all simulator checks passed (pictures: $out/*/screen.png)"
exit $status
