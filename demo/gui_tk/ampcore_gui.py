#!/usr/bin/env python3
"""Tk GUI demo for the ampcore audio engine, driven by the `ampcore` pybind11
extension built alongside this script (see CMakeLists.txt / README.md).

Signal chain (fixed for this demo): input -> gate -> fuzz -> tone stack ->
compressor -> reverb -> meter -> output. The input is the microphone, or a
looping audio file if one is given on the command line. The GUI toggles fuzz
in/out and exposes every node's parameters through one generic panel driven entirely by
ampcore's parameter-introspection API (get_parameter_count/info/value) —
there is no per-node-type UI code. See README.md's "generic parameter panel"
section for why.
"""
import argparse
import math
import os
import signal
import sys
from pathlib import Path
import tkinter as tk
from tkinter import ttk

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "pybind"))
try:
    import ampcore
except ImportError:
    sys.exit(
        "Could not import the 'ampcore' extension module.\n"
        "Build it first: cmake --build build --target ampcore\n"
        "(run from the repo root; see demo/gui_tk/README.md)"
    )

CHANNELS = 2
SAMPLE_RATE = 44100
METER_POLL_MS = 50
METER_FLOOR_DB = -90.0


class ParameterRow(ttk.Frame):
    """One parameter slider, bound to a single NodeBase parameter index."""

    def __init__(self, parent, node: "ampcore.NodeBase", index: int):
        super().__init__(parent)
        self._node = node
        self._index = index
        info = node.get_parameter_info(index)

        label_text = info.name if not info.unit else f"{info.name} ({info.unit})"
        ttk.Label(self, text=label_text, width=16, anchor="w").pack(side="left")

        self._value_var = tk.StringVar()
        self._scale = ttk.Scale(
            self, from_=info.min_value, to=info.max_value,
            orient="horizontal", command=self._on_scale_move,
        )
        self._scale.set(node.get_parameter_value(index))
        self._scale.pack(side="left", fill="x", expand=True, padx=6)

        ttk.Label(self, textvariable=self._value_var, width=8, anchor="e").pack(side="left")
        self._update_label(node.get_parameter_value(index))

    def _on_scale_move(self, value_str: str):
        value = float(value_str)
        # parameters are atomics; no queue needed
        self._node.set_parameter_value(self._index, value)
        self._update_label(value)

    def _update_label(self, value: float):
        self._value_var.set(f"{value:.3f}")


class NodePanel(ttk.LabelFrame):
    """Generic parameter panel for one node — built purely from introspection,
    with zero knowledge of whether it's looking at a Fuzz, a Reverb, etc."""

    def __init__(self, parent, title: str, node: "ampcore.NodeBase"):
        super().__init__(parent, text=title, padding=8)
        count = node.get_parameter_count()
        for i in range(count):
            row = ParameterRow(self, node, i)
            row.pack(fill="x", pady=2)


class MeterPanel(ttk.LabelFrame):
    def __init__(self, parent, meter: "ampcore.MeterNode"):
        super().__init__(parent, text="Meter (RMS, dBFS)", padding=8)
        self._meter = meter
        self._bars = []
        for ch in range(CHANNELS):
            row = ttk.Frame(self)
            row.pack(fill="x", pady=2)
            ttk.Label(row, text=f"ch {ch}", width=6).pack(side="left")
            bar = ttk.Progressbar(row, maximum=-METER_FLOOR_DB, value=0)
            bar.pack(side="left", fill="x", expand=True, padx=6)
            value_label = ttk.Label(row, text="-inf", width=8, anchor="e")
            value_label.pack(side="left")
            self._bars.append((bar, value_label))

    def poll(self):
        for ch, (bar, label) in enumerate(self._bars):
            rms = self._meter.get_rms(ch)
            db = 20.0 * math.log10(rms) if rms > 0.0 else -math.inf
            bar["value"] = max(0.0, db - METER_FLOOR_DB)
            label.config(text=f"{db:+.1f} dB" if db > METER_FLOOR_DB else "-inf")


class AmpcoreGuiApp:
    def __init__(self, root: tk.Tk, audio_file: str | None = None):
        self.root = root
        root.title("ampcore — Tk demo (pybind11 backend)")

        # ── backend setup ────────────────────────────────────────────────
        self.graph = ampcore.ProcessorGraph(CHANNELS)
        self.engine = None
        self._status = ""
        try:
            self.engine = ampcore.AudioEngine(self.graph, SAMPLE_RATE)
        except RuntimeError as exc:
            self._status = f"No audio: {exc}"
        sr = self.engine.get_sample_rate() if self.engine else SAMPLE_RATE

        if audio_file:
            self.input = ampcore.FileInputNode(self.graph, os.fsencode(audio_file), CHANNELS, sr)
            self.input.set_looping(True)
        else:
            self.input = ampcore.AudioInputNode(self.graph, CHANNELS)
        self.gate = ampcore.NoiseGate(self.graph, CHANNELS, sr, -50.0, 0.005, 0.1)
        self.fuzz = ampcore.Fuzz(self.graph, CHANNELS, 8.0, 0.7)
        self.tonestack = ampcore.ToneStack(self.graph, CHANNELS, sr, 6.0, 4.0, 6.0)
        self.comp = ampcore.Compressor(self.graph, CHANNELS, sr, -18.0, 4.0, 0.01, 0.1, 6.0)
        self.reverb = ampcore.Reverb(self.graph, CHANNELS, sr, 0.5, 0.5, 0.2)
        self.meter = ampcore.MeterNode(self.graph, CHANNELS)

        self.graph.connect(self.input, self.gate)
        self.graph.connect(self.gate, self.fuzz)
        self.graph.connect(self.fuzz, self.tonestack)
        self.graph.connect(self.tonestack, self.comp)
        self.graph.connect(self.comp, self.reverb)
        self.graph.connect(self.reverb, self.meter)
        self.graph.connect_to_output(self.meter)

        if self.engine:
            self._start_engine(use_mic=not audio_file)

        # ── UI ───────────────────────────────────────────────────────────
        self._build_ui()

        # meters are polled from the Tk timer, never pushed from the audio thread
        self._poll_meter()

        root.protocol("WM_DELETE_WINDOW", self.close)

    def _start_engine(self, use_mic: bool):
        if use_mic:
            try:
                self.engine.set_input_node(self.input)
            except RuntimeError:
                self._status = "No microphone found. Pass an audio file to hear the chain."
        try:
            self.engine.start()
        except RuntimeError as exc:
            self._status = f"No audio: {exc}"

    def _build_ui(self):
        top = ttk.Frame(self.root, padding=10)
        top.pack(fill="both", expand=True)

        self.fuzz_var = tk.BooleanVar(value=True)
        ttk.Checkbutton(
            top, text="Fuzz active", variable=self.fuzz_var, command=self._toggle_fuzz
        ).pack(anchor="w", pady=(0, 8))

        panels = ttk.Frame(top)
        panels.pack(fill="both", expand=True)

        NodePanel(panels, "Noise Gate", self.gate).pack(fill="x", pady=4)
        NodePanel(panels, "Fuzz", self.fuzz).pack(fill="x", pady=4)
        NodePanel(panels, "Tone Stack", self.tonestack).pack(fill="x", pady=4)
        NodePanel(panels, "Compressor", self.comp).pack(fill="x", pady=4)
        NodePanel(panels, "Reverb", self.reverb).pack(fill="x", pady=4)

        self.meter_panel = MeterPanel(top, self.meter)
        self.meter_panel.pack(fill="x", pady=(8, 0))

        self.status_label = ttk.Label(top, text=self._status)
        self.status_label.pack(anchor="w", pady=(8, 0))

    def _toggle_fuzz(self):
        enable = self.fuzz_var.get()
        if self._set_fuzz(enable):
            self.status_label.config(text=self._status)
        else:
            self.fuzz_var.set(not enable)  # nothing audible changed
            self.status_label.config(text="Command queue full, try again.")

    def _set_fuzz(self, enable: bool) -> bool:
        """Rewire around the fuzz; False if the command queue was full.

        The edge out of the gate decides what is heard, and connecting it
        replaces the old one. It is posted when the rest of the path is already
        in place, so there is no gap even if the audio thread picks up the two
        commands in different callbacks, and a failed post leaves the old path
        playing.
        """
        if self.engine is None or not self.engine.is_started():
            # nothing drains the queue; wiring directly is safe here
            if enable:
                self.graph.connect(self.fuzz, self.tonestack)
            self.graph.connect(self.gate, self.fuzz if enable else self.tonestack)
            return True

        if enable:
            return (self.graph.post_connect(self.fuzz, self.tonestack)
                    and self.graph.post_connect(self.gate, self.fuzz))
        if not self.graph.post_connect(self.gate, self.tonestack):
            return False
        # Already bypassed. If this one is dropped, the fuzz just keeps
        # processing silence.
        self.graph.post_disconnect(self.fuzz)
        return True

    def _poll_meter(self):
        self.root.after(METER_POLL_MS, self._poll_meter)
        self.meter_panel.poll()

    def close(self):
        # stop the callback before nodes get garbage collected
        if self.engine:
            self.engine.stop()
        self.root.destroy()


def main():
    parser = argparse.ArgumentParser(description="ampcore Tk demo")
    parser.add_argument("file", nargs="?",
                        help="audio file to loop as the input (default: microphone)")
    args = parser.parse_args()

    root = tk.Tk()
    try:
        app = AmpcoreGuiApp(root, args.file)
    except RuntimeError as exc:
        sys.exit(f"{args.file}: {exc}" if args.file else str(exc))
    # Tk swallows a KeyboardInterrupt raised inside a callback
    signal.signal(signal.SIGINT, lambda *_: root.after_idle(app.close))
    root.mainloop()


if __name__ == "__main__":
    main()
