"""How a parameter is shown: its label, its value as text, and where that value
sits on a slider that runs from 0 to 1."""
import math
import re

NAMES = {"freq": "frequency", "q": "Q", "dbGain": "gain"}

# the introspection API has numbers only; these are really lists of names
CHOICES = {
    ("Biquad", "mode"): ["low pass", "high pass", "band pass", "notch", "peak",
                         "low shelf", "high shelf"],
}


def words(name):
    """'NoiseGate' -> 'Noise Gate', 'roomSize' -> 'room Size'"""
    return re.sub(r"(?<=[a-z])(?=[A-Z])", " ", name)


def label(info):
    return NAMES.get(info.name) or words(info.name).lower()


def is_log(info):
    """Frequencies and times are heard as ratios, so they get a log slider."""
    return info.unit in ("Hz", "s") and 0 < info.min_value * 20 < info.max_value


def to_slider(info, value):
    value = min(max(value, info.min_value), info.max_value)
    if is_log(info):
        return math.log(value / info.min_value) / math.log(info.max_value / info.min_value)
    return (value - info.min_value) / (info.max_value - info.min_value)


def from_slider(info, position):
    if is_log(info):
        value = info.min_value * (info.max_value / info.min_value) ** position
    else:
        value = info.min_value + position * (info.max_value - info.min_value)
    return min(max(value, info.min_value), info.max_value)


def text(info, value):
    if info.unit == "Hz":
        return f"{value / 1000:.2f} kHz" if value >= 1000 else f"{value:.0f} Hz"
    if info.unit == "s":
        ms = value * 1000
        return f"{value:.2f} s" if ms >= 1000 else f"{ms:.0f} ms" if ms >= 10 else f"{ms:.1f} ms"
    if info.unit == "dB":
        return f"{value:.1f} dB"
    if info.unit:
        return f"{value:.1f}{info.unit}"
    if (info.min_value, info.max_value) == (0.0, 1.0):
        return f"{value * 100:.0f}%"
    return f"{value:.2f}" if 0 < info.min_value < 1 else f"{value:.1f}"
