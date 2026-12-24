# pedalboard

A strip of ampcore effects between an input and the output, rewired while audio
runs. Add, remove, reorder and bypass pedals, turn their knobs, and save or load
the whole board without stopping the engine.

![The pedalboard](../../docs/pedalboard.png)

```sh
python3 -m venv .venv && . .venv/bin/activate     # from the repo root
pip install dearpygui
cmake -B build -G Ninja && cmake --build build
python3 demo/pedalboard/main.py                   # built-in riff
python3 demo/pedalboard/main.py song.wav          # loop a file instead
```

The build also needs pybind11 and the Python headers, and skips the Python module
without them. It is built for the `python3` on `PATH`; use a fresh build directory
after switching to another.

- Fedora: `dnf install python3-devel pybind11-devel`
- Ubuntu 24.04: `apt install g++-14 ninja-build python3-dev python3-venv
  pybind11-dev`, and add `-DCMAKE_CXX_COMPILER=g++-14` to the first `cmake` call

The input can be the riff, a file, or the microphone if there is one. Use
headphones with the microphone, or it will feed back.

## Why a strip and not a node canvas

A node has one output and the graph can't have cycles, so a free-form canvas
would mostly be a way to draw connections that aren't allowed. Every state of a
strip is valid.

## Rewiring without a gap

Edits go through the graph's lock-free command queue. The audio thread applies
whatever has arrived before each block, so it may see only the first half of an
edit. `Board` therefore posts new connections from the output backwards: at every
step each pedal leads either into the finished end of the new chain or along the
old one. The input always reaches the output, and there is never a loop.

The queue holds 63 commands. When it is full the edit stays in the model, and the
whole chain is posted again once the queue has drained.

## Rules for using the bindings

`demo/pybind` binds the C++ classes directly. The C API is for languages that
can't compile against C++; Python can, and gets real classes and exceptions
instead of handles and error codes.

- **Lifetime.** A node or engine keeps its graph alive, but the graph does not
  keep its nodes alive. Dropping the last Python reference to a node that is
  still connected destroys it while the audio thread may be using it. Remove it
  with `post_remove` and hold on to it until `collect_garbage` returns it.
- **Wiring.** `connect` is for a stopped engine. While it runs, use the `post_*`
  versions and check the result: `False` means the queue is full. All of them
  must be called from one thread.
- **Parameters and meters** are atomics, safe to read and write at any time.

## Presets

A saved board is an ordinary ampcore preset, which `ampcore_preset_load` can read
too: the pedals are listed in strip order, and a bypassed one has no connection.

## Files

| | |
|---|---|
| `board.py` | the model: ordered slots, rewiring, presets |
| `params.py` | how a parameter is labelled, formatted and scaled |
| `main.py`, `theme.py` | the Dear PyGui view |
| `make_riff.py` | renders the riff and the cabinet's impulse response on first run |

The controls come from the nodes' parameter introspection, so a new effect only
needs an entry in `NODE_TYPES`. `ctest` runs the tests of the first two.
