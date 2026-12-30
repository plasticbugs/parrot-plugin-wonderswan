# The WonderSwan's tests

- `run.sh`: the machine by itself with our own two games, and the loader. `test/run.sh --plugin` runs it.
- `testrom.ws`, `testrom.wsc`: those games, built. `mkrom.py` makes them, with only Python.
- `host.c`, `build.sh`: the machine on a computer. Its first lines list the options.
- `bench.c`: the lists of a game from any moment of it, for `tools/armcount`.
- `wscolor.desc`: what MAME and the machine both write each frame, for `tools/mame-compare`.
- `sums.txt`: what `run.sh` expects.

## Against MAME

Build the host with `-DWS_TRACE -DWS_MAME=1`. `WS_MAME` makes it do what MAME 0.288 does and the unit doesn't: a taken jump on carry costs 10 cycles, an interrupt 2, a halted CPU goes on at every line, sprites come a frame later, a repeated string instruction isn't interrupted, the keys raise no interrupt, and the pads are turned a quarter for a game held on its side. It needs a boot ROM and games of your own, which are never in the repository.
