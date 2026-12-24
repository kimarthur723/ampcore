"""Colours, font and Dear PyGui themes of the pedalboard."""
from pathlib import Path

import dearpygui.dearpygui as dpg

BG = (32, 28, 25)
CARD = (48, 43, 38)
FRAME = (68, 60, 53)
HOVER = (84, 75, 66)
ACTIVE = (98, 87, 77)
TEXT = (236, 226, 214)
MUTED = (166, 152, 136)
ACCENT = (222, 148, 62)
ACCENT_LIGHT = (238, 174, 98)
GREEN = (143, 181, 115)
RED = (212, 90, 72)
CLEAR = (0, 0, 0, 0)

FONTS = [
    "C:/Windows/Fonts/segoeui.ttf",
    "/System/Library/Fonts/SFNS.ttf",
    "/usr/share/fonts/google-noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/liberation-sans-fonts/LiberationSans-Regular.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
    "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
]


def bind_font(size=16):
    """Use a system font; Dear PyGui's built-in bitmap one is the fallback."""
    path = next((p for p in FONTS if Path(p).exists()), None)
    if path:
        with dpg.font_registry():
            dpg.bind_font(dpg.add_font(path, size))


def _theme(colors, styles):
    with dpg.theme() as theme, dpg.theme_component(dpg.mvAll):
        for name, color in colors.items():
            dpg.add_theme_color(getattr(dpg, f"mvThemeCol_{name}"), color)
        for name, value in styles.items():
            value = value if isinstance(value, tuple) else (value,)
            dpg.add_theme_style(getattr(dpg, f"mvStyleVar_{name}"), *value)
    return theme


def app():
    return _theme({
        "WindowBg": BG, "ChildBg": CARD, "PopupBg": CARD, "Border": FRAME,
        "Text": TEXT, "TextDisabled": MUTED, "CheckMark": ACCENT,
        "FrameBg": FRAME, "FrameBgHovered": HOVER, "FrameBgActive": ACTIVE,
        "Button": FRAME, "ButtonHovered": HOVER, "ButtonActive": ACTIVE,
        "Header": FRAME, "HeaderHovered": HOVER, "HeaderActive": ACTIVE,
        "SliderGrab": ACCENT, "SliderGrabActive": ACCENT_LIGHT,
        "TitleBg": CARD, "TitleBgActive": FRAME, "TitleBgCollapsed": CARD,
        "ScrollbarBg": CLEAR, "ScrollbarGrab": FRAME,
        "ScrollbarGrabHovered": HOVER, "ScrollbarGrabActive": ACTIVE,
        "ResizeGrip": FRAME, "ResizeGripHovered": HOVER, "ResizeGripActive": ACTIVE,
        "Separator": FRAME, "TextSelectedBg": ACTIVE, "TableHeaderBg": FRAME,
        "TableRowBgAlt": (255, 255, 255, 8), "DragDropTarget": ACCENT,
        "ModalWindowDimBg": (0, 0, 0, 130),
    }, {
        "WindowPadding": (14, 12), "FramePadding": (10, 6), "ItemSpacing": (8, 8),
        "WindowBorderSize": 0, "ChildBorderSize": 1, "FrameRounding": 4,
        "ChildRounding": 6, "PopupRounding": 6, "WindowRounding": 6, "GrabRounding": 4,
        "GrabMinSize": 14, "ScrollbarSize": 12, "ScrollbarRounding": 6,
    })


def strip():
    """The scrolling area behind the pedals."""
    return _theme({"ChildBg": BG}, {"WindowPadding": (0, 0), "ChildBorderSize": 0})


def pedal():
    return _theme({"ChildBg": CARD}, {"WindowPadding": (14, 12), "ChildBorderSize": 1})


def control():
    """Keeps a slider close to its own label."""
    return _theme({}, {"ItemSpacing": (8, 3)})


def slider():
    return _theme({}, {"FramePadding": (2, 1)})


def primary_button():
    return _theme({"Button": ACCENT, "ButtonHovered": ACCENT_LIGHT, "ButtonActive": ACCENT_LIGHT,
                   "Text": BG}, {})


def ghost_button():
    return _theme({"Button": CLEAR, "Text": MUTED}, {"FramePadding": (6, 6)})


def bypassed():
    """A pedal that is switched off."""
    dim = (122, 112, 101)
    return _theme({"ChildBg": (39, 35, 31), "Text": dim, "Button": (52, 46, 41),
                   "FrameBg": (52, 46, 41), "SliderGrab": (98, 88, 78),
                   "SliderGrabActive": dim, "CheckMark": dim},
                  {"WindowPadding": (14, 12), "ChildBorderSize": 1})
