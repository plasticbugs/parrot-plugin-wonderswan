#!/bin/sh
# test/run.sh -- everything about the kit that a Mac can check.
#
#   test/run.sh [test ...]         default: the template's plugin and every example
#   test/run.sh --plugin [test ...]  the plugin's own tests (and those named)
#
# For each plugin:
#   1. its own main.c is built for the Mac and run against models of the
#      console, the card, the pads and the PSRAM (test/host/host.c), with a
#      script of inputs; what it showed, played, sent and wrote is checked
#   2. the lists it sent the console are played to the SDK's real Z80
#      kernel in headless MAME (tools/mame-replay.sh), and MAME's picture
#      must be the model's, pixel for pixel
# and for the card examples, on FAT16, FAT32 and exFAT images made by
# tools/mkcard.sh (hdiutil on a Mac), macOS's own fsck and a mount afterwards.
# On Linux, with dosfstools and mtools, the FAT16 and FAT32 cards in an MBR
# (the ones tools/new-plugin.py's tests make) work too: fsck.fat checks
# them and mtools reads the save. exFAT and GPT images need a Mac, and are
# skipped elsewhere. NO_HDIUTIL=1 takes the Linux way on a Mac.
#
# Output in $TMPDIR/parrotcart-test (pictures: */screen.png).
# NO_MAME=1 skips step 2. Step 2 needs mame, sjasmplus and the ColecoVision
# BIOS, coleco.zip (MAME's name for it), which the kit doesn't have. Put
# coleco.zip in a folder of your own and name that folder in MAME_ROMPATH:
#   MAME_ROMPATH=$HOME/mame/roms test/run.sh
# or put it where MAME already looks: the rompath in its mame.ini, or with
# no mame.ini, a roms folder in the folder you run this from. Without it,
# step 2 is skipped and the script says why.
# What this can't check is the cart itself: USB, the real card, the PSRAM
# chip, timing on the bus. docs/testing.md has the console test plan.
set -e
kit=$(cd "$(dirname "$0")/.." && pwd)
out=${TMPDIR:-/tmp}/parrotcart-test
mkdir -p "$out"
# The tests: each name given to wanted as a command, outside comments (`if
# wanted NAME; then`, `if wanted a || wanted b; then`, `wanted NAME &&`).
# --plugin: the ones in the plugin's part, between "# ---- the plugin in
# src/" and "# ---- the examples ----". A name that isn't a test here would
# run nothing and pass: say so instead.
test_names() {
    grep -v '^[[:space:]]*#' | grep -oE '(^|[;&|{!]|then|do|if)[[:space:]]*wanted[[:space:]]+["'"'"']?[A-Za-z0-9_-]+' |
        sed 's/.*wanted[[:space:]][[:space:]]*["'"'"']*//' | sort -u
}
names=$(test_names < "$0")
plugin_names=$(sed -n '/^# ---- the plugin in src\//,/^# ---- the examples ----/p' "$0" | test_names)
asked=
for want in "$@"; do
    if [ "$want" = --plugin ]; then
        [ -n "$plugin_names" ] || { echo "test/run.sh: --plugin, but the plugin's part has no tests" >&2; exit 2; }
        asked="$asked $plugin_names"; continue
    fi
    printf '%s\n' "$names" | grep -qx -- "$want" || {
        echo "test/run.sh: no test called \"$want\". The tests:" $names >&2
        exit 2
    }
    asked="$asked $want"
done
nl='
'
status=0
have_mame=1
[ -n "$NO_MAME" ] && have_mame=0
command -v mame >/dev/null 2>&1 && command -v sjasmplus >/dev/null 2>&1 || have_mame=0
[ $have_mame = 1 ] || echo "(no MAME step: NO_MAME is set, or mame or sjasmplus isn't installed)"
# is the BIOS where MAME looks? (asked headless, as tools/mame-replay.sh runs MAME)
. "$kit/tools/mame/bios.sh"
if [ $have_mame = 1 ] && ! bios_check; then
    have_mame=0
    echo "(no MAME step, so the lists aren't played to the real kernel:"
    printf '%s\n' "$bios_why" | sed 's/^/  /'
    echo "  docs/testing.md has more.)"
fi

# run NAME DIR [build options] [patterns] -- with PC_* in the environment;
# then the log must match each pattern (grep -E), and must not match a
# pattern that starts with ! ('!psg.* F0': no such line). The build options come
# first, as test/host/build.sh and sim/run.sh take them, for a plugin with
# sources outside DIR: --src PATTERN, --vendor PATTERN (someone else's
# code: no UBSan, no warnings), --include DIR, --define NAME[=V]. (sh keeps
# a function's PC_*=... after it returns: they are cleared, so one run's
# script isn't the next's.)
# A frame plugin whose lists run back to back says so in its CMakeLists.txt
# (parrotcart_frames(TARGET BACK_TO_BACK)), or PC_BACK_TO_BACK=1 here: the
# model and the MAME step then check that the console goes straight from
# one list into the next, instead of failing lists longer than a frame.
# MAME plays the lists for as long as the run took in the model, so its
# limit is the run's PC_END and a minute more (120 s at the least).
# PC_MAME_SECONDS=N sets it for a run that needs more.
run() {
    run_one "$@"
    unset PC_SCRIPT PC_END PC_CARD PC_OPEN PC_ID PC_NO_PSRAM PC_NO_LAUNCH PC_LIGHT_OFF PC_BACK_TO_BACK PC_B2B_T PC_B2B_PSG PC_NEED0 PC_NEED1 PC_NEED2 PC_NEED3 PC_MAME_SECONDS
}
run_one() {
    name=$1; dir=$2; shift 2
    o=$out/$name
    rm -rf "$o"; mkdir -p "$o"
    printf '%s\n' "$name"
    # the build's options, a line each (so a value keeps its spaces), and no globbing until build.sh
    bopts=
    while [ $# -gt 1 ]; do
        case "$1" in --src|--vendor|--include|--define) bopts="$bopts$1$nl$2$nl"; shift 2 ;; *) break ;; esac
    done
    [ -d "$dir" ] || { echo "  (not here: $dir)"; return 0; }
    set -f; IFS=$nl
    # shellcheck disable=SC2086
    if ! "$kit/test/host/build.sh" "$dir" "$o/run" $bopts 2>"$o/build.log"; then built=0; else built=1; fi
    set +f; IFS=' 	'"$nl"
    if [ $built = 0 ]; then
        echo "  the Mac build FAILED:"; sed 's/^/    /' "$o/build.log" | head -20; status=1
        unset PC_SCRIPT PC_OPEN PC_CARD PC_NO_PSRAM PC_END PC_BACK_TO_BACK PC_B2B_T PC_B2B_PSG PC_NEED0 PC_NEED1 PC_NEED2 PC_NEED3; return 0
    fi
    if grep -v '^ld: warning' "$o/build.log" | grep -q 'warning:'; then echo "  FAIL: warnings:"; grep 'warning:' "$o/build.log" | sed 's/^/    /' | head; status=1; fi
    PC_OUT=$o "$o/run" || status=1
    # MAME's time for the replay: the run's (PC_END, 3 s by default) and a minute more, 120 s at
    # the least, or PC_MAME_SECONDS
    mame_s=$(( ${PC_END:-3000} / 1000 + 60 )); [ $mame_s -lt 120 ] && mame_s=120
    mame_s=${PC_MAME_SECONDS:-$mame_s}
    # (sh keeps a function's VAR=value prefixes set after it: not into the next run)
    unset PC_SCRIPT PC_OPEN PC_CARD PC_NO_PSRAM PC_END PC_BACK_TO_BACK PC_B2B_T PC_B2B_PSG PC_NEED0 PC_NEED1 PC_NEED2 PC_NEED3
    log_check "$o/log.txt" "$@" || status=1
    python3 -I "$kit/tools/png256.py" check "$o/screen.png" >/dev/null || { echo "  FAIL: screen.png isn't a 256x192 screenshot"; status=1; }
    if [ $have_mame = 1 ]; then
        if "$kit/tools/mame-replay.sh" "$o/lists.bin" "$o" "$mame_s" >"$o/mame.log" 2>&1 &&
           python3 -I "$kit/tools/png256.py" same "$o/screen.png" "$o/mame-256x192.png" >>"$o/mame.log" 2>&1; then
            echo "  MAME: the real kernel shows the same picture ($(grep -o '[0-9]* of [0-9]* lists run' "$o/mame.log"))"
            if grep -q 'longer than their TV frame' "$o/mame.log" && ! grep -q 'replay: 0 lists took longer' "$o/mame.log"; then
                echo "  FAIL in MAME: $(grep 'longer than' "$o/mame.log")"; status=1
            fi
            if grep -q 'lists back to back' "$o/mame.log"; then
                if grep -q ' 0 of them followed by a wait' "$o/mame.log"; then
                    echo "  MAME: $(grep -o '[0-9]* lists back to back' "$o/mame.log"), none followed by a wait"
                else echo "  FAIL in MAME: $(grep 'back to back' "$o/mame.log" | sed 's/^replay: //')"; status=1; fi
            fi
        else
            echo "  FAIL in MAME:"; tail -3 "$o/mame.log" | sed 's/^/    /'; status=1
        fi
    fi
}

# log_check LOG PATTERN... -- LOG must match each pattern (grep -E), and
# not one that starts with !; 1 if it doesn't, saying why
log_check() (
    log=$1; shift
    ok=0
    for want in "$@"; do
        case $want in
        !*) ! grep -Eq -- "${want#!}" "$log" ||
                { echo "  FAIL: $log has: ${want#!}"; grep -E -- "${want#!}" "$log" | head -3 | sed 's/^/    /'; ok=1; } ;;
        *) grep -Eq -- "$want" "$log" || { echo "  FAIL: nothing in $log matches: $want"; ok=1; } ;;
        esac
    done
    exit $ok
)

wanted() { [ -z "$ONLY" ] && return 0; case " $ONLY " in *" $1 "*) return 0 ;; esac; return 1; }
ONLY=$(echo $asked)

# The card helpers leave the caller's variables alone: each runs in a
# subshell, ( ... ), so the names it uses are its own, and a check that
# fails sets status=1 through its exit code.

# a card image: FILESYSTEM:LAYOUT:NAME -> $out/card-NAME.cdr, from a small
# tree, with more folders and files if asked:
#   card SPEC [/FOLDER ...] [FILE=/PATH ...]
# a FILE=/PATH copies FILE (on this computer) to /PATH on the card, making
# its folders: card "MS-DOS FAT32:MBRSPUD:game" "$out/game.rom=/GAMES/Game one.rom".
# FILESYSTEM and LAYOUT are hdiutil's names; tools/mkcard.sh makes it (a
# plugin's own cards too: it gives the volume a name, which hdiutil needs
# when the folder's name is longer than 11 characters)
card() (
    fsname=${1%%:*}; rest=${1#*:}; layout=${rest%%:*}; cname=${rest#*:}
    shift
    tree=$out/tree
    rm -rf "$tree" "$out/card-$cname.cdr"
    mkdir -p "$tree/NOTES" "$tree/PLUGINS"
    for d in "$@"; do
        case $d in
        *=/*) src=${d%%=/*}; dst=/${d#*=/}     # (first: FILE is often a full path)
            [ -f "$src" ] || { echo "  FAIL: card: no file $src"; exit 1; }
            mkdir -p "$tree$(dirname "$dst")"; cp "$src" "$tree$dst" ;;
        /*) mkdir -p "$tree$d" ;;
        *) echo "  FAIL: card: $d is neither /FOLDER nor FILE=/PATH"; exit 1 ;;
        esac
    done
    printf 'Hello from the card.\nThis is the first file.\n' > "$tree/A first file.txt"
    i=1; : > "$tree/NOTES/Long story.txt"
    while [ $i -le 60 ]; do echo "Line $i of a story long enough to scroll, and to wrap around the screen's 30 columns." >> "$tree/NOTES/Long story.txt"; i=$((i + 1)); done
    case $fsname in "MS-DOS FAT16") fs=fat16 ;; "MS-DOS FAT32") fs=fat32 ;; *) fs=exfat ;; esac
    case $layout in GPT*) lay=gpt ;; *) lay=mbr ;; esac
    "$kit/tools/mkcard.sh" "$tree" "$out/card-$cname.cdr" $fs $lay
)

# hdiutil detach, again with -force if the disk is busy (Spotlight, or
# another test's attach at the same moment)
detach() { hdiutil detach -quiet "$1" 2>/dev/null || { sleep 1; hdiutil detach -quiet -force "$1"; }; }

# without hdiutil (Linux): the first partition's byte offset in an MBR image
part_offset() { python3 -I -c 'import struct,sys; d=open(sys.argv[1],"rb").read(512); print(struct.unpack_from("<I", d, 454)[0] * 512 if d[510:512] == b"\x55\xaa" else 0)' "$1"; }
# (NO_HDIUTIL=1: the Linux way on a Mac too, with Homebrew's dosfstools
# and mtools)
have_hdiutil=0
[ -n "${NO_HDIUTIL:-}" ] || ! command -v hdiutil >/dev/null 2>&1 || have_hdiutil=1
# a card spec only a Mac can make (exFAT, or GPT): say so, and skip it
mac_only() {
    [ $have_hdiutil = 0 ] || return 1
    case $1 in ExFAT:*|*:GPT*) echo "  (skipped on this computer: $1 needs a Mac's hdiutil)"; return 0 ;; esac
    return 1
}

# macOS's opinion of an image the plugin wrote to: fsck (card_fsck NAME FS,
# FS as hdiutil names it: "MS-DOS FAT32", ExFAT)
card_fsck() { fsck_card "$@" || status=1; }
fsck_card() (
    cname=$1; fs=$2
    img=$out/card-$cname.cdr
    if [ $have_hdiutil = 0 ]; then
        # (Linux: fsck.fat on a copy of the partition, as it takes no offset)
        case $fs in ExFAT) echo "  FAIL: an exFAT card needs a Mac's hdiutil"; exit 1 ;; esac
        command -v fsck.fat >/dev/null 2>&1 || { echo "  FAIL: no fsck.fat: install dosfstools (and mtools)"; exit 1; }
        off=$(part_offset "$img")
        dd if="$img" of="$out/fsck-$cname.part" bs=512 skip=$((off / 512)) 2>/dev/null
        fsck_ok=1
        fsck.fat -n "$out/fsck-$cname.part" >"$out/fsck-$cname.log" 2>&1 || { echo "  FAIL: fsck.fat"; fsck_ok=0; }
        rm -f "$out/fsck-$cname.part"
        [ $fsck_ok = 1 ] && [ $# = 2 ] && echo "  fsck.fat: clean"
        [ $fsck_ok = 1 ]
        exit
    fi
    dev=$(hdiutil attach -nomount -readonly "$img" | awk '$1 ~ /s[0-9]+$/ {d = $1} END {print d}')
    whole=${dev%s*}
    fsck_ok=1
    case $fs in ExFAT) fsck_exfat -n "$dev" >"$out/fsck-$cname.log" 2>&1 || { echo "  FAIL: fsck_exfat"; fsck_ok=0; } ;;
                *) fsck_msdos -n "$dev" >"$out/fsck-$cname.log" 2>&1 || { echo "  FAIL: fsck_msdos"; fsck_ok=0; } ;; esac
    detach "$whole"
    [ $fsck_ok = 1 ] && [ $# = 2 ] && echo "  macOS: fsck clean"
    [ $fsck_ok = 1 ]
)

# a file from a card image, to check its bytes: card_get NAME /PATH FILE
# copies /PATH on card-NAME.cdr to FILE (a save, a <set>.dip, a <set>.nv),
# and fails if the card hasn't one:
#   card_get game /ARCADE/digdug.dip "$out/digdug.dip" &&
#       python3 -I -c 'import sys; d = open(sys.argv[1], "rb").read(); sys.exit(d[:4] != b"DIPS")' "$out/digdug.dip" ||
#       { echo "  FAIL: no digdug.dip"; status=1; }
card_get() (
    img=$out/card-$1.cdr
    rm -f "$3"
    if [ $have_hdiutil = 1 ]; then
        mnt=$out/mnt-$1
        mkdir -p "$mnt"
        hdiutil attach -quiet -readonly -nobrowse -mountpoint "$mnt" "$img"
        got=0
        [ -f "$mnt$2" ] && cp "$mnt$2" "$3" && got=1
        detach "$mnt"
        [ $got = 1 ]
    else
        # (Linux: mtools copies it out, the partition at its byte offset)
        MTOOLS_SKIP_CHECK=1 mcopy -n -i "$img@@$(part_offset "$img")" "::$2" "$3" 2>/dev/null
    fi
)

# card_fsck, then the save file's bytes: 512 of them, starting with MAGIC,
# a run count at byte 8 (card_check NAME FS RUNS [/PATH/OF.SAV MAGIC]:
# /SDCARD.SAV and PCSAVE1)
card_check() { check_card "$@" || status=1; }
check_card() (
    cname=$1; fs=$2; runs=$3; save=${4:-/SDCARD.SAV}; magic=${5:-PCSAVE1}
    ok=1
    fsck_card "$cname" "$fs" quiet || ok=0
    file=$out/save-$cname.bin
    card_get "$cname" "$save" "$file" || true
    got=$(python3 -I -c 'import struct,sys; d=open(sys.argv[1],"rb").read(); print(len(d), d[:len(sys.argv[2])].decode(), struct.unpack_from("<I", d, 8)[0])' "$file" "$magic" 2>&1) || true
    # (and tools/cardcat.sh, the cart's file system code, must read the same bytes)
    if ! "$kit/tools/cardcat.sh" "$out/card-$cname.cdr" "$save" "$out/cardcat-$cname.bin" || ! cmp -s "$file" "$out/cardcat-$cname.bin"; then
        echo "  FAIL: tools/cardcat.sh doesn't read $save as $([ $have_hdiutil = 1 ] && echo macOS || echo mtools) does"; ok=0
    fi
    if [ "$got" = "512 $magic $runs" ]; then echo "  $([ $have_hdiutil = 1 ] && echo macOS || echo fsck.fat): fsck clean, $save is 512 bytes, run $runs"
    else echo "  FAIL: $save on the card: $got (wanted run $runs)"; ok=0; fi
    [ $ok = 1 ]
)

# test/b2b, made wrong on purpose: the model must fail it with PATTERN
# (b2b_fails NAME LIST_T BLANK_WRITES PATTERN [K]: K, its sound as 100
# writes of K bytes), and MAME see the gaps
b2b_fails() {
    o=$out/$1
    rm -rf "$o"; mkdir -p "$o"
    printf '%s\n' "$1"
    "$kit/test/host/build.sh" "$kit/test/b2b" "$o/run" 2>"$o/build.log" || { echo "  the Mac build FAILED"; status=1; return 0; }
    if PC_OUT=$o PC_END=500 PC_BACK_TO_BACK=1 PC_B2B_T=$2 PC_B2B_VB=$3 PC_B2B_PSG=${5:-0} "$o/run" >"$o/out.txt"; then
        echo "  FAIL: the model passed it"; status=1
    elif grep -q "$4" "$o/out.txt"; then
        echo "  the model fails it, as it should: $(grep -o "$4" "$o/out.txt" | head -1)"
    else
        echo "  FAIL: the model failed it for something else:"; head -3 "$o/out.txt" | sed 's/^/    /'; status=1
    fi
    if [ $have_mame = 1 ] && [ "$3" = 0 ]; then
        "$kit/tools/mame-replay.sh" "$o/lists.bin" "$o" 60 >"$o/mame.log" 2>&1 || true
        if grep -q ' [1-9][0-9]* of them followed by a wait' "$o/mame.log"; then
            echo "  MAME: $(grep -o '[0-9]* of them followed by a wait' "$o/mame.log")"
        else echo "  FAIL in MAME: no wait seen"; tail -3 "$o/mame.log" | sed 's/^/    /'; status=1; fi
    fi
}

# ---- the plugin in src/ (tools/new-plugin.py rewrites this part) ----
# The games are our own two (test/ws/mkrom.py), one held upright, one on its
# side: both count their starts and frames in the cartridge's RAM, so their
# saves show whether it was kept. The defines are CMakeLists.txt's.
wswan_defines="--define NESCV_PCM --define NESCV_FAST_KEYS --define NESCV_MEMO_BITS=10"
if wanted wswan; then           # the machine by itself, and no game picked
    echo "test/ws"
    "$kit/test/ws/run.sh" >"$out/ws.txt" 2>&1 && tail -1 "$out/ws.txt" | sed 's/^/  /' || { sed 's/^/  /' "$out/ws.txt"; status=1; }
    PC_END=3000 PC_SCRIPT="500:joy=up+fire 900:joy= 1200:key=5 1500:key= 2000:joy=fire2 2300:joy=" \
        run wswan "$kit/src" $wswan_defines 'note "NO GAME YET"' 'back to the menu'
fi
# save_word IMAGE /PATH OFFSET: a word of a save's newest copy (card.c: a header sector, then the data, twice)
save_word() {
    "$kit/tools/cardcat.sh" "$1" "$2" "$out/save.bin" && python3 -I - "$out/save.bin" "$3" <<'PY'
import struct, sys
d, at = open(sys.argv[1], 'rb').read(), int(sys.argv[2], 0)
half = len(d) // 2
good = [(struct.unpack_from('<I', d, k + 8)[0], k) for k in (0, half) if d[k:k + 8] == b'WSWANSV1']
print(struct.unpack_from('<H', d, max(good)[1] + 512 + at)[0] if good else 'no save')
PY
}
if wanted wswan-card; then
    python3 -I "$kit/test/ws/zips.py" "$kit/test/ws/testrom.wsc" "$out"
    card "MS-DOS FAT32:MBRSPUD:wswan" "$kit/test/ws/testrom.ws=/WonderSwan/Test one.ws" "$out/packed.zip=/WonderSwan/Side.zip" "$out/bad.zip=/WonderSwan/Bad.zip"
    img=$out/card-wswan.cdr
    # twice, with its save read back the second time
    for n in 1 2; do
        PC_CARD=$img PC_OPEN='/WonderSwan/Test one.ws' PC_END=8000 PC_SCRIPT="4000:joy=right 5000:joy=down+fire2 6000:joy=" \
            run "wswan-card-$n" "$kit/src" $wswan_defines 'note "WonderSwan [0-9]+/s, 0 late' '![1-9] late|[1-9]0+ late' 'back to the menu' "on_exit's function"
        got=$(save_word "$img" '/WonderSwan/Test one.sav' 0x1000)
        [ "$got" = $n ] && echo "  the save: started $n" || { echo "  FAIL: the game's save says it has started $got times, not $n"; status=1; }
    done
    # on its side, from a zip: a state saved, then brought back after the game has gone on
    PC_CARD=$img PC_OPEN='/WonderSwan/Side.zip' PC_END=16000 PC_SCRIPT="3000:joy=right 3500:joy= 4000:key=# 4100:key= 4300:joy=down 4400:joy= 4500:joy=down 4600:joy= 4700:joy=down 4800:joy= 5000:joy=fire 5100:joy= 7000:key=# 7100:key= 7300:joy=down 9000:joy= 10000:key=# 10100:key= 10300:joy=up 10400:joy= 10500:joy=up 10600:joy= 11000:joy=fire 11100:joy= 15000:snap=loaded" \
        run wswan-side "$kit/src" $wswan_defines 'note "WonderSwan [0-9]+/s, 0 late' '![1-9] late|[1-9]0+ late' 'back to the menu'
    # the sprite where the state had it: MAME plays the same lists, so its picture is checked there too
    PC_CARD=$img PC_OPEN='/WonderSwan/Side.zip' PC_END=9000 PC_SCRIPT="3000:joy=right 3500:joy=" \
        run wswan-side-short "$kit/src" $wswan_defines 'back to the menu'
    # tones, kept for the game on the card
    PC_CARD=$img PC_OPEN='/WonderSwan/Side.zip' PC_END=8000 PC_SCRIPT="4000:key=# 4100:key= 4300:joy=down 4400:joy= 4500:joy=right 4600:joy= 4800:key=# 4900:key=" \
        run wswan-tones-1 "$kit/src" $wswan_defines 'back to the menu'
    PC_CARD=$img PC_OPEN='/WonderSwan/Side.zip' PC_END=8000 \
        run wswan-tones-2 "$kit/src" $wswan_defines '!lists back to back' 'psg 8' 'back to the menu'
    PC_CARD=$img PC_OPEN='/WonderSwan/Bad.zip' PC_END=4000 \
        run wswan-bad "$kit/src" $wswan_defines 'note "THE FILE IS DAMAGED"' 'back to the menu'
    fsck_card wswan "MS-DOS FAT32" || status=1
fi
if wanted wswan-usb; then
    card "MS-DOS FAT32:MBRSPUD:wswanu" "$kit/test/ws/testrom.wsc=/Side.wsc"
    PC_CARD=$out/card-wswanu.cdr PC_OPEN=/Side.wsc PC_END=6000 PC_SCRIPT="2500:pad=south+l 2700:lstick=1500,-900 3500:rstick=-2048,2047 4000:pad=east+up 5800:snap=usb" \
        run wswan-usb "$kit/src" $wswan_defines 'usb: the port is a host' 'back to the menu'
fi
# ---- the examples ----
# (left out with examples/: tools/new-plugin.py --examples keeps them)

[ $status = 0 ] && if [ $have_mame = 1 ]; then echo "all checks passed (pictures: $out/*/screen.png)"
else echo "all checks passed on the models, with no MAME step (above: why) (pictures: $out/*/screen.png)"; fi
exit $status
