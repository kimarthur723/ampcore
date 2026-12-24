"""Pedalboard demo: an ordered strip of ampcore effects, rewired live."""
import math
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "pybind"))

import dearpygui.dearpygui as dpg
import ampcore

from board import Board, NODE_TYPES, QueueFull
from make_riff import ensure as ensure_riff

CHANNELS = 2
SAMPLE_RATE = 44100
CARD_WIDTH = 190
CARD_HEIGHT = 420

PALETTE = {
    "bg": (43, 38, 34),
    "panel": (53, 47, 42),
    "frame": (66, 58, 52),
    "frame_hover": (78, 69, 62),
    "frame_active": (90, 79, 70),
    "text": (232, 221, 208),
    "muted": (163, 149, 132),
    "accent": (217, 144, 60),
    "accent_hover": (230, 164, 87),
    "meter": (143, 181, 115),
}


def make_theme():
    p = PALETTE
    with dpg.theme() as theme:
        with dpg.theme_component(dpg.mvAll):
            dpg.add_theme_color(dpg.mvThemeCol_WindowBg, p["bg"])
            dpg.add_theme_color(dpg.mvThemeCol_ChildBg, p["panel"])
            dpg.add_theme_color(dpg.mvThemeCol_Border, p["frame_hover"])
            dpg.add_theme_color(dpg.mvThemeCol_FrameBg, p["frame"])
            dpg.add_theme_color(dpg.mvThemeCol_FrameBgHovered, p["frame_hover"])
            dpg.add_theme_color(dpg.mvThemeCol_FrameBgActive, p["frame_active"])
            dpg.add_theme_color(dpg.mvThemeCol_Text, p["text"])
            dpg.add_theme_color(dpg.mvThemeCol_TextDisabled, p["muted"])
            dpg.add_theme_color(dpg.mvThemeCol_Button, p["frame"])
            dpg.add_theme_color(dpg.mvThemeCol_ButtonHovered, p["accent"])
            dpg.add_theme_color(dpg.mvThemeCol_ButtonActive, p["accent_hover"])
            dpg.add_theme_color(dpg.mvThemeCol_SliderGrab, p["accent"])
            dpg.add_theme_color(dpg.mvThemeCol_SliderGrabActive, p["accent_hover"])
            dpg.add_theme_color(dpg.mvThemeCol_CheckMark, p["accent"])
            dpg.add_theme_color(dpg.mvThemeCol_Header, p["frame"])
            dpg.add_theme_color(dpg.mvThemeCol_HeaderHovered, p["frame_hover"])
            dpg.add_theme_color(dpg.mvThemeCol_HeaderActive, p["frame_active"])
            dpg.add_theme_color(dpg.mvThemeCol_PopupBg, p["panel"])
            dpg.add_theme_color(dpg.mvThemeCol_PlotHistogram, p["meter"])
            dpg.add_theme_color(dpg.mvThemeCol_DragDropTarget, p["accent"])
            dpg.add_theme_style(dpg.mvStyleVar_WindowPadding, 14, 14)
            dpg.add_theme_style(dpg.mvStyleVar_FramePadding, 8, 5)
            dpg.add_theme_style(dpg.mvStyleVar_ItemSpacing, 8, 8)
            dpg.add_theme_style(dpg.mvStyleVar_FrameRounding, 3)
            dpg.add_theme_style(dpg.mvStyleVar_ChildRounding, 4)
            dpg.add_theme_style(dpg.mvStyleVar_ChildBorderSize, 1)
            dpg.add_theme_style(dpg.mvStyleVar_GrabMinSize, 10)
    return theme


def dbfs(rms):
    return 20.0 * math.log10(rms) if rms > 1e-6 else -120.0


class App:
    def __init__(self):
        self.graph = ampcore.ProcessorGraph(CHANNELS)
        self.status = ""
        try:
            self.engine = ampcore.AudioEngine(self.graph, SAMPLE_RATE)
        except RuntimeError as exc:
            self.engine = None
            self.status = f"no audio: {exc}"
        sr = self.engine.get_sample_rate() if self.engine else SAMPLE_RATE

        self.source = ampcore.FileInputNode(self.graph, str(ensure_riff()), CHANNELS, sr)
        self.source.set_looping(True)
        self.meter = ampcore.MeterNode(self.graph, CHANNELS)
        self.graph.connect_to_output(self.meter)
        self.board = Board(self.graph, self.source, self.meter, sr)

        for name in ("NoiseGate", "Fuzz", "ToneStack", "Reverb"):
            self.board.insert(len(self.board.slots), name)

    # ── board edits ─────────────────────────────────────────────────────
    def edit(self, fn, *args):
        try:
            fn(*args)
            self.status = ""
        except QueueFull:
            self.status = "command queue full; retrying"  # see frame()
        self.rebuild_strip()

    def add(self):
        self.edit(self.board.insert, len(self.board.slots), dpg.get_value("palette"))

    def set_on(self, sender, on, index):
        self.edit(self.board.bypass, index, not on)

    def remove(self, sender, value, index):
        self.edit(self.board.remove, index)

    @staticmethod
    def set_parameter(sender, value, target):
        node, index = target
        node.set_parameter_value(index, value)

    def drop(self, sender, index_from):
        index_to = dpg.get_item_user_data(sender)  # not passed to drop callbacks
        if index_from != index_to:
            self.edit(self.board.move, index_from, index_to)

    def running(self):
        return self.engine is not None and self.engine.is_started()

    def toggle_engine(self):
        if self.engine is None:
            return
        self.status = ""
        if self.engine.is_started():
            self.engine.stop()
        else:
            try:
                self.engine.start()
            except RuntimeError as exc:
                self.status = f"no audio: {exc}"
        dpg.set_item_label("transport", "stop" if self.running() else "start")
        dpg.set_value("status", self.status)

    # ── ui ──────────────────────────────────────────────────────────────
    def build(self):
        with dpg.window(tag="main"):
            with dpg.group(horizontal=True):
                dpg.add_button(label="start", tag="transport", callback=self.toggle_engine, width=70)
                dpg.add_text("source: riff.wav (looping)", color=PALETTE["muted"])
            dpg.add_spacer(height=4)
            with dpg.child_window(height=CARD_HEIGHT + 30, horizontal_scrollbar=True, border=False):
                with dpg.group(horizontal=True, tag="strip"):
                    pass
            dpg.add_spacer(height=4)
            with dpg.group(horizontal=True):
                dpg.add_combo(list(NODE_TYPES), default_value="Delay", tag="palette", width=130)
                dpg.add_button(label="add", callback=self.add, width=60)
                dpg.add_text("", tag="status", color=PALETTE["muted"])
        dpg.set_primary_window("main", True)
        self.rebuild_strip()

    def rebuild_strip(self):
        dpg.delete_item("strip", children_only=True)
        with dpg.child_window(parent="strip", width=90, height=CARD_HEIGHT, no_scrollbar=True):
            dpg.add_text("in")
            dpg.add_text("riff.wav", color=PALETTE["muted"])
        for i, slot in enumerate(self.board.slots):
            self.card(i, slot)
        with dpg.child_window(parent="strip", width=110, height=CARD_HEIGHT, no_scrollbar=True):
            dpg.add_text("out")
            dpg.add_progress_bar(tag="meter_l", width=-1)
            dpg.add_progress_bar(tag="meter_r", width=-1)
            dpg.add_text("", tag="meter_db", color=PALETTE["muted"])
        dpg.set_value("status", self.status)

    def card(self, i, slot):
        with dpg.child_window(parent="strip", width=CARD_WIDTH, height=CARD_HEIGHT,
                              drop_callback=self.drop, payload_type="slot", user_data=i):
            handle = dpg.add_button(label=slot.type_name, width=-1)
            with dpg.drag_payload(parent=handle, drag_data=i, payload_type="slot"):
                dpg.add_text(slot.type_name)
            with dpg.group(horizontal=True):
                dpg.add_checkbox(label="on", default_value=not slot.bypassed,
                                 callback=self.set_on, user_data=i)
                dpg.add_button(label="remove", callback=self.remove, user_data=i)
            dpg.add_spacer(height=2)
            node = slot.node
            for p in range(node.get_parameter_count()):
                info = node.get_parameter_info(p)
                label = f"{info.name} ({info.unit})" if info.unit else info.name
                dpg.add_text(label, color=PALETTE["muted"])
                dpg.add_slider_float(min_value=info.min_value, max_value=info.max_value,
                                     default_value=node.get_parameter_value(p), width=-1,
                                     format="%.3f",
                                     callback=self.set_parameter, user_data=(node, p))

    def frame(self):
        running = self.running()
        if not running:
            self.graph.read(0)  # no audio thread to drain the queue
        self.board.collect()
        if not self.board.synced and not self.graph.has_pending_commands():
            self.edit(self.board.resync)

        l, r = (self.meter.get_rms(0), self.meter.get_rms(1)) if running else (0.0, 0.0)
        dpg.set_value("meter_l", min(1.0, max(0.0, (dbfs(l) + 60) / 60)))
        dpg.set_value("meter_r", min(1.0, max(0.0, (dbfs(r) + 60) / 60)))
        dpg.set_value("meter_db", f"{dbfs(l):6.1f} dBFS")

    def run(self):
        dpg.create_context()
        # Run callbacks from the loop below rather than Dear PyGui's own thread:
        # the command queue allows a single producer.
        dpg.configure_app(manual_callback_management=True)
        dpg.bind_theme(make_theme())
        dpg.create_viewport(title="ampcore pedalboard", width=1180, height=560)
        self.build()
        dpg.setup_dearpygui()
        dpg.show_viewport()
        try:
            while dpg.is_dearpygui_running():
                dpg.run_callbacks(dpg.get_callback_queue())
                self.frame()
                dpg.render_dearpygui_frame()
        finally:
            if self.engine:
                self.engine.stop()
            dpg.destroy_context()


if __name__ == "__main__":
    App().run()
