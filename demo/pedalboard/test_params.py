import unittest
from types import SimpleNamespace

import ampcore

import params
from board import NODE_TYPES


def info(name="x", lo=0.0, hi=1.0, unit=""):
    return SimpleNamespace(name=name, min_value=lo, max_value=hi, unit=unit)


class ParamsTest(unittest.TestCase):
    def test_every_parameter_of_every_pedal(self):
        graph = ampcore.ProcessorGraph(1)
        for type_name, create in NODE_TYPES.items():
            node = create(graph, 1, 44100)
            for p in range(node.get_parameter_count()):
                i = node.get_parameter_info(p)
                with self.subTest(pedal=type_name, parameter=i.name):
                    self.assertTrue(params.label(i))
                    self.assertAlmostEqual(params.to_slider(i, i.min_value), 0.0)
                    self.assertAlmostEqual(params.to_slider(i, i.max_value), 1.0)
                    for value in (i.min_value, i.default_value, i.max_value):
                        self.assertTrue(params.text(i, value))
                        back = params.from_slider(i, params.to_slider(i, value))
                        self.assertAlmostEqual(back, value, delta=1e-5 * abs(i.max_value))
                    choices = params.CHOICES.get((type_name, i.name))
                    if choices:
                        self.assertEqual((i.min_value, i.max_value), (0, len(choices) - 1))

    def test_out_of_range_values_stay_on_the_slider(self):
        for i in (info(), info(lo=20.0, hi=20000.0, unit="Hz")):
            self.assertEqual(params.to_slider(i, -5.0), 0.0)
            self.assertEqual(params.to_slider(i, 1e9), 1.0)

    def test_text(self):
        hz, s, db = info(unit="Hz"), info(unit="s"), info(unit="dB")
        self.assertEqual(params.text(hz, 440.0), "440 Hz")
        self.assertEqual(params.text(hz, 1250.0), "1.25 kHz")
        self.assertEqual([params.text(s, v) for v in (0.0001, 0.05, 1.5)], ["0.1 ms", "50 ms", "1.50 s"])
        self.assertEqual(params.text(db, -40.0), "-40.0 dB")
        self.assertEqual(params.text(info(), 0.3), "30%")
        self.assertEqual(params.text(info(lo=0.1, hi=20.0), 0.707), "0.71")
        self.assertEqual(params.text(info(unit="x", hi=100.0), 10.0), "10.0x")

    def test_labels(self):
        self.assertEqual(params.label(info("roomSize")), "room size")
        self.assertEqual(params.label(info("dbGain")), "gain")
        self.assertEqual(params.words("NoiseGate"), "Noise Gate")


if __name__ == "__main__":
    unittest.main()
