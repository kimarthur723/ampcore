"""Pedalboard demo: an ordered strip of ampcore effects, rewired live."""
import argparse
import math
import os
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "pybind"))

import dearpygui.dearpygui as dpg
import ampcore

import params
import theme
from board import Board, NODE_TYPES, QueueFull
from make_riff import ensure as ensure_riff

CHANNELS = 2
SAMPLE_RATE = 44100

SIDE_WIDTH = 150
CARD_WIDTH = 200
CARD_INNER = CARD_WIDTH - 28  # window padding
VALUE_COLUMN = 100
METER_TOP_DB, METER_FLOOR_DB = 0.0, -60.0
PEAK_FALL_DB = 0.4  # per frame

HINT = "Drag a pedal by its name to reorder. Right-click a slider to reset it."
# the dialog's filter is case-sensitive
AUDIO_FILES = "Audio (*.wav *.flac *.mp3){.wav,.flac,.mp3,.WAV,.FLAC,.MP3}"


def dbfs(level):
    return 20.0 * math.log10(level) if level > 1e-6 else -120.0


def shorten(name, limit=18):
    return name if len(name) <= limit else name[:limit - 3] + "..."


class App:
    def __init__(self, audio_file=None):
        self.graph = ampcore.ProcessorGraph(CHANNELS)
        self.status = ""
        try:
            self.engine = ampcore.AudioEngine(self.graph, SAMPLE_RATE)
        except RuntimeError as exc:
            self.engine = None
            self.status = f"No audio: {exc}"
        self.sample_rate = self.engine.get_sample_rate() if self.engine else SAMPLE_RATE

        self.sources = {"riff": self.file_node(str(ensure_riff()))}
        if self.engine and self.engine.get_capture_channels() == CHANNELS:
            self.sources["mic"] = ampcore.AudioInputNode(self.graph, CHANNELS)
            self.engine.set_input_node(self.sources["mic"])
        self.source_name = "riff"
        self.file_name = ""
        if audio_file:
            self.sources["file"] = self.file_node(audio_file)
            self.source_name = "file"
            self.file_name = os.path.basename(audio_file)

        self.meter = ampcore.MeterNode(self.graph, CHANNELS)
        self.graph.connect_to_output(self.meter)
        self.laid_out = None
        self.strip_size = 0, 0
        self.held_peak = [METER_FLOOR_DB] * CHANNELS
        self.board = Board(self.graph, self.sources[self.source_name], self.meter, self.sample_rate)

        for name in ("NoiseGate", "Fuzz", "ToneStack", "Reverb"):
            self.board.insert(len(self.board.slots), name)

    def file_node(self, path):
        node = ampcore.FileInputNode(self.graph, os.fsencode(path), CHANNELS, self.sample_rate)
        node.set_looping(True)
        return node

    # ── board edits ─────────────────────────────────────────────────────
    def edit(self, fn, *args):
        try:
            fn(*args)
            self.set_status("")
        except QueueFull:
            self.set_status("Command queue full, retrying...")  # see frame()
        except (ValueError, RuntimeError, OSError) as exc:
            # a full board, a bad preset or no impulse response; nothing changed
            self.set_status(f"{exc}")
        self.rebuild_strip()

    def set_status(self, message):
        self.status = message
        dpg.set_value("status", message or HINT)
        dpg.configure_item("status", color=theme.TEXT if message else theme.MUTED)

    def add(self):
        type_name = {params.words(t): t for t in NODE_TYPES}[dpg.get_value("palette")]
        count = len(self.board.slots)
        self.edit(self.board.insert, count, type_name)
        if len(self.board.slots) > count:  # scroll to it, once it has been laid out
            dpg.set_frame_callback(dpg.get_frame_count() + 2, lambda: dpg.set_x_scroll(
                "scroller", dpg.get_x_scroll_max("scroller")))

    def set_on(self, sender, on, index):
        self.edit(self.board.bypass, index, not on)

    def remove(self, sender, value, index):
        self.edit(self.board.remove, index)

    def drop(self, sender, index_from):
        index_to = dpg.get_item_user_data(sender)  # not passed to drop callbacks
        if index_from != index_to:
            self.edit(self.board.move, index_from, index_to)

    # ── parameters ──────────────────────────────────────────────────────
    def slide(self, sender, position, target):
        node, index, value_text = target
        info = node.get_parameter_info(index)
        value = params.from_slider(info, position)
        node.set_parameter_value(index, value)
        dpg.set_value(value_text, params.text(info, value))

    def reset_slider(self, sender, click):
        slider = click[1]
        node, index, _ = target = dpg.get_item_user_data(slider)
        info = node.get_parameter_info(index)
        position = params.to_slider(info, info.default_value)
        dpg.set_value(slider, position)
        self.slide(slider, position, target)

    @staticmethod
    def choose(sender, name, target):
        node, index, names = target
        node.set_parameter_value(index, names.index(name))

    # ── source ──────────────────────────────────────────────────────────
    def set_source(self, sender, name):
        self.source_name = name
        self.edit(self.board.set_source, self.sources[name])

    def open_file(self, sender, selection):
        path = self.chosen(selection)
        try:
            node = self.file_node(path)
        except RuntimeError as exc:
            self.set_status(f"{exc}: {path}")
            return
        old = self.sources.get("file")
        self.sources["file"] = node
        self.source_name = "file"
        self.file_name = os.path.basename(path)
        self.edit(self.board.set_source, node, old)
        self.show_sources()

    def show_sources(self):
        dpg.configure_item("source", items=list(self.sources))
        dpg.set_value("source", self.source_name)
        dpg.set_value("file_name", shorten(self.file_name))
        dpg.configure_item("file_name", show=bool(self.file_name))

    # ── presets ─────────────────────────────────────────────────────────
    @staticmethod
    def chosen(selection):
        """The existing file that was picked, or else the name that was typed."""
        return next(iter(selection.get("selections", {}).values()), selection["file_path_name"])

    def save(self, sender, selection):
        # ask first: the dialog doesn't, and it turns "board.v2" into board.json
        path = selection["file_path_name"]
        if os.path.exists(path):
            dpg.set_value("replace_path", path)
            # a popup opened while the file dialog is still closing gets lost
            dpg.set_frame_callback(dpg.get_frame_count() + 2,
                                   lambda: dpg.show_item("replace_dialog"))
        else:
            self.write(path)

    def replace(self):
        dpg.hide_item("replace_dialog")
        self.write(dpg.get_value("replace_path"))

    def write(self, path):
        tmp = path + ".tmp"
        try:
            # rename into place, so a failed save can't ruin the old preset
            with open(tmp, "w", encoding="utf-8") as f:
                f.write(self.board.to_json())
            os.replace(tmp, path)
            self.set_status(f"Saved {os.path.basename(path)}")
        except OSError as exc:
            self.set_status(f"Not saved: {exc}")

    def load(self, sender, selection):
        try:
            with open(self.chosen(selection), encoding="utf-8") as f:
                text = f.read()
        except (OSError, UnicodeDecodeError) as exc:
            self.set_status(f"Not loaded: {exc}")
            return
        self.edit(self.board.load_json, text)

    # ── engine ──────────────────────────────────────────────────────────
    def running(self):
        return self.engine is not None and self.engine.is_started()

    def toggle_engine(self):
        if self.engine is None:
            return
        self.set_status("")
        if self.engine.is_started():
            self.engine.stop()
        else:
            try:
                self.engine.start()
            except RuntimeError as exc:
                self.set_status(f"No audio: {exc}")
        self.show_transport()

    def show_transport(self):
        running = self.shown_running = self.running()
        dpg.set_item_label("transport", "Stop" if running else "Start")
        dpg.bind_item_theme("transport", 0 if running else self.primary_theme)

    # ── ui ──────────────────────────────────────────────────────────────
    def build(self):
        theme.bind_font()
        dpg.bind_theme(theme.app())
        self.primary_theme = theme.primary_button()
        self.ghost_theme = theme.ghost_button()
        self.control_theme = theme.control()
        self.slider_theme = theme.slider()
        self.pedal_theme = theme.pedal()
        self.bypassed_theme = theme.bypassed()
        with dpg.item_handler_registry() as self.slider_handlers:
            dpg.add_item_clicked_handler(button=dpg.mvMouseButton_Right, callback=self.reset_slider)

        with dpg.window(tag="main", no_scrollbar=True, no_scroll_with_mouse=True):
            with dpg.group(horizontal=True):
                dpg.add_button(label="Start", tag="transport", callback=self.toggle_engine,
                               width=SIDE_WIDTH, enabled=self.engine is not None)
                dpg.add_button(label="Save...", callback=lambda: dpg.show_item("save_dialog"))
                dpg.add_button(label="Load...", callback=lambda: dpg.show_item("load_dialog"))
            with dpg.group(horizontal=True, tag="board"):
                self.build_input()
                with dpg.child_window(tag="scroller", horizontal_scrollbar=True, border=False) as area:
                    dpg.add_group(horizontal=True, tag="strip")
                dpg.bind_item_theme(area, theme.strip())
                self.build_output()
            with dpg.group(horizontal=True):
                dpg.add_combo([params.words(t) for t in NODE_TYPES], default_value="Delay",
                              tag="palette", width=SIDE_WIDTH)
                dpg.add_button(label="Add pedal", callback=self.add)
                dpg.add_text("", tag="status")
        self.build_dialogs()
        dpg.set_primary_window("main", True)
        self.show_transport()
        self.show_sources()
        self.set_status(self.status)
        self.rebuild_strip()

    def build_input(self):
        with dpg.child_window(width=SIDE_WIDTH, tag="input"):
            dpg.add_text("Input")
            dpg.add_radio_button(list(self.sources), tag="source", callback=self.set_source)
            dpg.add_text("", tag="file_name", color=theme.MUTED)
            dpg.add_button(label="Open file...", width=-1,
                           callback=lambda: dpg.show_item("audio_dialog"))
            dpg.add_text("Use headphones with the mic, or it will feed back."
                         if "mic" in self.sources else "No microphone found.",
                         color=theme.MUTED, wrap=SIDE_WIDTH - 28)

    def build_output(self):
        with dpg.child_window(width=SIDE_WIDTH, tag="output", no_scrollbar=True,
                              no_scroll_with_mouse=True):
            dpg.add_text("Output")
            dpg.add_drawlist(SIDE_WIDTH - 28, 100, tag="meter")
            dpg.add_text("", tag="meter_db", color=theme.MUTED)
        self.draw_meter(100)  # layout() makes it fit

    def build_dialogs(self):
        for tag, label, callback, name, extension in (
                ("save_dialog", "Save board", self.save, "board", ".json"),
                ("load_dialog", "Load board", self.load, "", ".json"),
                ("audio_dialog", "Open audio file", self.open_file, "", AUDIO_FILES)):
            with dpg.file_dialog(tag=tag, label=label, show=False, modal=True, width=720, height=440,
                                 default_filename=name, callback=callback,
                                 cancel_callback=lambda: None):
                dpg.add_file_extension(extension)
        with dpg.window(tag="replace_dialog", label="Replace this file?", modal=True, show=False,
                        no_resize=True, width=520, pos=(320, 200)):
            dpg.add_text("", tag="replace_path", wrap=480)
            with dpg.group(horizontal=True):
                ok = dpg.add_button(label="Replace", tag="replace_ok", callback=self.replace)
                dpg.bind_item_theme(ok, self.primary_theme)
                dpg.add_button(label="Cancel", callback=lambda: dpg.hide_item("replace_dialog"))

    def layout(self):
        """Fit the cards to the window: two rows of buttons, the rest is board."""
        button_height = dpg.get_item_rect_size("transport")[1]  # 0 until it has been drawn
        size = dpg.get_viewport_client_width(), dpg.get_viewport_client_height()
        if not button_height or size == self.laid_out:
            return
        self.laid_out = size
        width = size[0] - 2 * 14
        height = max(200, size[1] - 2 * 12 - 2 * (button_height + 8))
        for tag in ("input", "output"):
            dpg.configure_item(tag, height=height)
        self.strip_size = max(CARD_WIDTH, width - 2 * (SIDE_WIDTH + 8)), height
        dpg.configure_item("scroller", width=self.strip_size[0], height=height)
        self.rebuild_strip()
        self.draw_meter(height - 2 * 12 - 2 * (button_height + 8))

    def draw_meter(self, height):
        dpg.configure_item("meter", height=height)
        dpg.delete_item("meter", children_only=True)
        self.meter_height = height - 16
        for db in range(int(METER_TOP_DB), int(METER_FLOOR_DB) - 1, -12):
            y = self.meter_y(db)
            dpg.draw_text((0, y - 7), str(db), size=13, color=theme.MUTED, parent="meter")
            dpg.draw_line((28, y), (SIDE_WIDTH - 28, y), color=theme.FRAME, parent="meter")
        for ch in range(CHANNELS):
            x = 36 + ch * 42
            bottom = self.meter_y(METER_FLOOR_DB)
            dpg.draw_rectangle((x, self.meter_y(METER_TOP_DB)), (x + 34, bottom), rounding=3,
                               color=theme.FRAME, fill=theme.BG, parent="meter")
            dpg.draw_rectangle((x + 2, bottom), (x + 32, bottom), color=theme.CLEAR, rounding=2,
                               fill=theme.GREEN, tag=f"rms{ch}", parent="meter")
            dpg.draw_line((x + 2, bottom), (x + 32, bottom), thickness=2, color=theme.GREEN,
                          tag=f"peak{ch}", parent="meter")

    def meter_y(self, db):
        db = min(max(db, METER_FLOOR_DB), METER_TOP_DB)
        return 8 + self.meter_height * (METER_TOP_DB - db) / (METER_TOP_DB - METER_FLOOR_DB)

    def rebuild_strip(self):
        dpg.delete_item("strip", children_only=True)
        width, height = self.strip_size
        if len(self.board.slots) * (CARD_WIDTH + 8) - 8 > width:
            height -= 16  # room for the scrollbar
        for i, slot in enumerate(self.board.slots):
            self.card(i, slot, height)
        if not self.board.slots:
            dpg.add_text("\n   No pedals. The input goes straight to the output.",
                         parent="strip", color=theme.MUTED)

    def card(self, i, slot, height):
        with dpg.child_window(parent="strip", width=CARD_WIDTH, height=height,
                              drop_callback=self.drop, payload_type="slot", user_data=i) as card:
            name = params.words(slot.type_name)
            with dpg.group(horizontal=True, horizontal_spacing=6):
                dpg.add_checkbox(default_value=not slot.bypassed, callback=self.set_on, user_data=i)
                handle = dpg.add_button(label=name, width=CARD_INNER - 66)
                remove = dpg.add_button(label="x", width=26, callback=self.remove, user_data=i)
                dpg.bind_item_theme(remove, self.ghost_theme)
            with dpg.drag_payload(parent=handle, drag_data=i, payload_type="slot"):
                dpg.add_text(name)
            for p in range(slot.node.get_parameter_count()):
                self.control(slot, p)
        dpg.bind_item_theme(card, self.bypassed_theme if slot.bypassed else self.pedal_theme)

    def control(self, slot, p):
        node, info = slot.node, slot.node.get_parameter_info(p)
        value = node.get_parameter_value(p)
        muted = {} if slot.bypassed else {"color": theme.MUTED}
        choices = params.CHOICES.get((slot.type_name, info.name))
        with dpg.group() as group:
            dpg.bind_item_theme(group, self.control_theme)
            if choices:
                dpg.add_text(params.label(info), **muted)
                dpg.add_combo(choices, default_value=choices[int(value)], width=-1,
                              callback=self.choose, user_data=(node, p, choices))
                return
            shown = params.text(info, value)
            with dpg.group(horizontal=True, xoffset=VALUE_COLUMN):
                dpg.add_text(params.label(info), **muted)
                value_text = dpg.add_text(shown)
            slider = dpg.add_slider_float(
                default_value=params.to_slider(info, value), min_value=0.0, max_value=1.0, format="",
                width=-1, no_input=True, callback=self.slide, user_data=(node, p, value_text))
            dpg.bind_item_theme(slider, self.slider_theme)
            dpg.bind_item_handler_registry(slider, self.slider_handlers)

    def frame(self):
        self.layout()
        running = self.running()
        if self.shown_running and not running:  # e.g. the interface was unplugged
            self.show_transport()
            self.set_status("The audio device stopped.")
        if not running:
            self.graph.read(0)  # no audio thread to drain the queue
        self.board.collect()
        if not self.board.synced and not self.graph.has_pending_commands():
            self.edit(self.board.resync)

        for ch in range(CHANNELS):
            rms = dbfs(self.meter.get_rms(ch)) if running else METER_FLOOR_DB
            peak = dbfs(self.meter.get_peak(ch)) if running else METER_FLOOR_DB
            held = self.held_peak[ch] = max(peak, self.held_peak[ch] - PEAK_FALL_DB, METER_FLOOR_DB)
            x = 38 + ch * 42
            dpg.configure_item(f"rms{ch}", pmin=(x, self.meter_y(rms)))
            dpg.configure_item(f"peak{ch}", p1=(x, self.meter_y(held)), p2=(x + 30, self.meter_y(held)),
                               color=theme.RED if held >= METER_TOP_DB else theme.ACCENT)
        loudest = max(self.held_peak)
        dpg.set_value("meter_db", f"peak {loudest:.1f} dB" if loudest > METER_FLOOR_DB else "silent")

    def run(self):
        dpg.create_context()
        # Run callbacks from the loop below rather than Dear PyGui's own thread:
        # the command queue allows a single producer.
        dpg.configure_app(manual_callback_management=True)
        dpg.create_viewport(title="ampcore pedalboard", width=1200, height=500,
                            min_width=760, min_height=360)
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


def main():
    parser = argparse.ArgumentParser(description="ampcore pedalboard")
    parser.add_argument("file", nargs="?", help="audio file to loop as the input")
    audio_file = parser.parse_args().file
    try:
        app = App(audio_file)
    except RuntimeError as exc:
        sys.exit(f"{exc}: {audio_file}" if audio_file else str(exc))
    except OSError as exc:  # the riff could not be written
        sys.exit(str(exc))
    app.run()


if __name__ == "__main__":
    main()
