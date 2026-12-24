# pedalboard

A strip of ampcore effects between a looping riff and the output. Add, remove,
drag to reorder and bypass pedals while audio runs; every edit goes through the
graph's lock-free command queue. Each pedal's controls come from the node's
parameter introspection — there is no per-effect UI code.

```sh
pip install dearpygui
cmake -B build -G Ninja && cmake --build build
python3 demo/pedalboard/main.py
```

`board.py` is the model (tested by `ctest`), `main.py` the Dear PyGui view,
`make_riff.py` renders the source clip and the cabinet's impulse response on
first run.
