# WonderSwan: Plays WonderSwan and WonderSwan Color games from the card.
#
#   cmake -B build -G Ninja -DPICO_SDK_PATH=$HOME/pico-sdk
#   ninja -C build                     -> build/WSWAN.CVP
#
# and copy the .CVP into the card's /PLUGINS folder (docs/getting-started.md).
# Made by tools/new-plugin.py.
cmake_minimum_required(VERSION 3.13)
include(cmake/parrotcart.cmake)
project(wonderswan C CXX ASM)
parrotcart_init()

# The same source makes the same file, whenever and wherever it's built (your
# Mac today, GitHub's release build tomorrow): __DATE__ and __TIME__ come from
# SOURCE_DATE_EPOCH, fixed here (2026-12-30).
set(BUILD_EPOCH 1798588800)
set(CMAKE_C_COMPILER_LAUNCHER ${CMAKE_COMMAND} -E env SOURCE_DATE_EPOCH=${BUILD_EPOCH})
set(CMAKE_CXX_COMPILER_LAUNCHER ${CMAKE_COMMAND} -E env SOURCE_DATE_EPOCH=${BUILD_EPOCH})

add_executable(wonderswan src/main.c src/game.c src/view.c src/tones.c src/page.c src/card.c src/load.c
               src/ws.c src/wscpu.c src/wsops.c src/wsvid.c src/wssnd.c src/wscolor.c
               lib/nescv/nescv.c lib/arcade/arclist.c lib/arcade/arcdac.c lib/scalen/scalen.c lib/scalen/scfit.c)
parrotcart_frames(wonderswan BACK_TO_BACK)      # lists with samples run one straight after another
target_include_directories(wonderswan PRIVATE src)
target_compile_definitions(wonderswan PRIVATE NESCV_PCM NESCV_FAST_KEYS NESCV_MEMO_BITS=10
                           PICO_PRINTF_SUPPORT_FLOAT=0 PICO_PRINTF_SUPPORT_EXPONENTIAL=0)

# The machine and the picture for speed, the rest for size. wsops.c is the
# CPU's instructions, and has five registers more to itself (src/wsops.c
# says why that is safe). -fno-if-conversion2: the CPU emulator that the
# timings are taken with (tools/armcount) can't run what it makes.
set(FAST -O3 -fno-data-sections -fno-if-conversion2)
set_source_files_properties(src/ws.c src/wscpu.c src/wsvid.c src/wssnd.c src/view.c src/game.c lib/nescv/nescv.c
                            PROPERTIES COMPILE_OPTIONS "${FAST}")
set_source_files_properties(src/wsops.c PROPERTIES COMPILE_OPTIONS
                            "${FAST};-fcall-used-r4;-fcall-used-r5;-fcall-used-r6;-fcall-used-r8;-fcall-used-r9")
set_source_files_properties(src/main.c src/card.c src/page.c src/load.c src/wscolor.c PROPERTIES COMPILE_OPTIONS "-Os")

# The features (docs/features.md). Each one links its code, sets up the
# USB port with only what it needs, and puts its flag in the .CVP's USES:
#   PADS KEYBOARD MOUSE MIDI_IN   the USB port as a host, through a powered hub
#   MIDI_OUT                      the USB port as a MIDI device, on a computer
#   MIDI_TIMED                    with MIDI_IN or MIDI_OUT: MIDI sent on time
#   PSRAM                         the 8 MB PSRAM
#   CARD                          the card: files and saves (a plugin with
#                                 OPENS needs it to read its file)
# To add one later, add its word here and its code to src/main.c.
cvcart_features(wonderswan PADS PSRAM CARD)

# The plugin (docs/plugin-rules.md): the ID is yours for good; the version
# is the release's tag without its v.
cvcart_plugin(wonderswan ID parrotcart.wonderswan NAME "WonderSwan" VERSION 0.1.2 BY "Parrot Cart"
              ICON src/icon.txt README CART-README.md FILE WSWAN.CVP
              HOME /WonderSwan OPENS .wsc .ws .zip FILE_ICON src/file_icon.txt)
set_property(TARGET wonderswan APPEND PROPERTY LINK_DEPENDS
             ${CMAKE_CURRENT_SOURCE_DIR}/src/icon.txt ${CMAKE_CURRENT_SOURCE_DIR}/src/file_icon.txt)
