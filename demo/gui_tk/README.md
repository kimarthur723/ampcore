# ampcore Tk GUI

A fixed chain (gate, fuzz, tone stack, compressor, reverb) with a live fuzz
toggle, a slider for every parameter and an output meter. `ampcore_gui.py`
drives the engine through `bindings.cpp`, a pybind11 module.

```sh
cmake -B build -G Ninja      # from the repo root
cmake --build build --target ampcore
python3 demo/gui_tk/ampcore_gui.py              # microphone
python3 demo/gui_tk/ampcore_gui.py riff.wav     # loop a file instead
```

The microphone goes straight to the output with gain on top, so use headphones
or it will feed back. Without a microphone the engine runs playback only; pass
a file to have something to listen to.

The module needs pybind11, the Python headers and tkinter (on Fedora:
`dnf install python3-devel pybind11-devel python3-tkinter`) and is skipped if
they are missing. It is built into this directory for the `python3` on `PATH`;
pass `-DPython3_EXECUTABLE=...` to build for another interpreter.

## Why pybind11 and not the C API

The C API is for languages that can't compile against C++; `demo/main.cpp`
shows it. Python can, and gets more from it: real classes
(`isinstance(fuzz, ampcore.NodeBase)`), C++ exceptions as Python exceptions,
and no create/destroy pair per node.

## Rules the GUI follows

**Lifetime.** A live node or engine keeps its graph alive, and an engine keeps
its input node alive (`py::keep_alive` in `bindings.cpp`). The graph does *not*
keep its nodes alive. Dropping the last Python reference to a node that is
still connected, or named in a queued command, destroys it while the audio
thread may be using it. The app holds every node on `self` and stops the engine
before letting go of them.

**Wiring.** `connect` and `connect_to_output` are for a stopped engine. While it
runs, use the `post_*` versions, which queue the change for the audio thread to
apply before its next block. They return `False` when the queue is full, and
nothing drains the queue while the engine is stopped. The order of the posts
matters too, because a block may be rendered between any two of them: see
`_set_fuzz`.

**Parameters and meters** are atomics. They can be read and written from the GUI
thread at any time, so sliders call `set_parameter_value` directly and a 50 ms
timer polls the meter.

**Panels are generic.** `NodePanel` builds its sliders from
`get_parameter_count` and `get_parameter_info`, with no code per effect. Nodes
without parameters report a count of zero.

## Not bound

- `CabinetNode`: importing `cabinet` next to pybind11 trips a GCC 14 modules bug
  (`failed to load pendings for std::__format::__formatter_int`). It works
  through the C API.
- Presets: `serializeToJson` and `loadFromJson`.
