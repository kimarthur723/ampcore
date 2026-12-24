import json
import os
import struct
import tempfile
import unittest
import wave

import ampcore

SR = 44100


TMP = tempfile.TemporaryDirectory()


def write_wav(samples):
    path = os.path.join(TMP.name, "test.wav")
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(SR)
        w.writeframes(struct.pack(f"<{len(samples)}h", *samples))
    return path


class Registry(unittest.TestCase):
    def setUp(self):
        self.graph = ampcore.ProcessorGraph(1)
        self.fuzz = ampcore.Fuzz(self.graph, 1, gain=3.0)
        self.gain = ampcore.Gain(self.graph, 1)
        self.fid = self.graph.register_node("Fuzz", self.fuzz)
        self.gid = self.graph.register_node("Gain", self.gain)

    def test_ids_and_lookup(self):
        self.assertNotEqual(self.fid, self.gid)
        self.assertEqual(self.graph.find_node_id(self.fuzz), self.fid)
        self.assertEqual(self.graph.find_node_id(ampcore.Gain(self.graph, 1)), -1)
        names = [r.type_name for r in self.graph.get_registered_nodes()]
        self.assertEqual(names, ["Fuzz", "Gain"])

    def test_registry_entries_are_snapshots(self):
        first = self.graph.get_registered_nodes()[0]
        self.graph.unregister_node(self.fuzz)
        self.assertEqual((first.id, first.type_name), (self.fid, "Fuzz"))
        self.assertIs(first.node, self.fuzz)

    def test_a_node_is_registered_once(self):
        with self.assertRaises(ValueError):
            self.graph.register_node("Again", self.fuzz)

    def test_bad_connections_raise(self):
        with self.assertRaises(ValueError):
            self.graph.connect(self.gain, self.gain)
        with self.assertRaises(ValueError):
            self.graph.post_connect(self.gain, ampcore.Gain(self.graph, 2))
        with self.assertRaises(TypeError):
            self.graph.post_connect(self.gain, None)

    def test_posted_edges_are_serialized(self):
        self.assertTrue(self.graph.post_connect(self.fuzz, self.gain))
        self.assertTrue(self.graph.post_connect_to_output(self.gain))
        self.assertTrue(self.graph.has_pending_commands())
        self.graph.read(16)
        self.assertFalse(self.graph.has_pending_commands())

        preset = json.loads(self.graph.serialize_to_json())
        edges = {(c["from"], c["to"]) for c in preset["connections"]}
        self.assertEqual(edges, {(self.fid, self.gid), (self.gid, "output")})
        params = {n["type"]: n["params"] for n in preset["nodes"]}
        self.assertEqual(params["Fuzz"]["gain"], 3.0)

    def test_remove_then_collect(self):
        self.assertTrue(self.graph.post_remove(self.fuzz))
        self.assertEqual(self.graph.find_node_id(self.fuzz), -1)
        self.assertEqual(self.graph.collect_garbage(), [])
        self.graph.read(16)
        self.assertEqual(self.graph.collect_garbage(), [self.fuzz])


class Engine(unittest.TestCase):
    def test_has_what_the_pedalboard_uses(self):
        # constructing one needs an audio device
        for name in ("start", "stop", "is_started", "get_sample_rate", "get_capture_channels", "set_input_node"):
            self.assertTrue(callable(getattr(ampcore.AudioEngine, name)))


class OfflineRender(unittest.TestCase):
    def test_file_through_gain(self):
        graph = ampcore.ProcessorGraph(1)
        src = ampcore.FileInputNode(graph, write_wav([16384] * 8), 1, SR)
        src.set_looping(True)
        gain = ampcore.Gain(graph, 1, gain=2.0)
        graph.connect(src, gain)
        graph.connect_to_output(gain)

        out = graph.read(32)
        self.assertEqual(len(out), 32)
        for v in out:
            self.assertAlmostEqual(v, 1.0, places=3)


if __name__ == "__main__":
    unittest.main()
