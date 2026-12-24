# pedalboard

A strip of ampcore effects between a looping riff and the output. Add, remove,
drag to reorder and bypass pedals while audio runs; every edit goes through the
graph's lock-free command queue. Switch the source between the riff and the
microphone, and save or load the board, without stopping it. Each pedal's controls come from the node's
parameter introspection — there is no per-effect UI code.

```sh
pip install dearpygui
cmake -B build -G Ninja && cmake --build build
python3 demo/pedalboard/main.py
```

A saved board is an ordinary ampcore preset, which `ampcore_preset_load` can read
too: the pedals are listed in strip order, and a bypassed one has no connection.

`board.py` is the model (tested by `ctest`), `main.py` the Dear PyGui view,
`make_riff.py` renders the source clip and the cabinet's impulse response on
first run.
