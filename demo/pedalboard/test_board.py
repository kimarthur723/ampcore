import json
import math
import unittest
from unittest import mock

import ampcore

from board import MAX_SLOTS, Board, PresetError, QueueFull
from make_riff import ensure

SR = 44100


class BoardTest(unittest.TestCase):
    def setUp(self):
        self.graph = ampcore.ProcessorGraph(1)
        self.src = ampcore.Gain(self.graph, 1)
        self.sink = ampcore.MeterNode(self.graph, 1)
        self.graph.register_node("Source", self.src)
        self.graph.register_node("Sink", self.sink)
        self.board = Board(self.graph, self.src, self.sink, SR)

    def edges(self):
        self.graph.read(8)
        preset = json.loads(self.graph.serialize_to_json())
        names = {n["id"]: n["type"] for n in preset["nodes"]}
        return sorted((names[c["from"]], names.get(c["to"], "output")) for c in preset["connections"])

    def test_empty_board_wires_source_to_sink(self):
        self.assertEqual(self.edges(), [("Source", "Sink")])

    def test_insert_splices_into_the_chain(self):
        self.board.insert(0, "Fuzz")
        self.board.insert(1, "Reverb")
        self.assertEqual(self.edges(), [("Fuzz", "Reverb"), ("Reverb", "Sink"), ("Source", "Fuzz")])

    def test_move_reorders(self):
        self.board.insert(0, "Fuzz")
        self.board.insert(1, "Reverb")
        self.board.move(1, 0)
        self.assertEqual(self.edges(), [("Fuzz", "Sink"), ("Reverb", "Fuzz"), ("Source", "Reverb")])

    def test_move_to_a_bad_index_changes_nothing(self):
        self.board.insert(0, "Fuzz")
        for to in (-1, 1):
            with self.assertRaises(IndexError):
                self.board.move(0, to)
        self.assertEqual(len(self.board.slots), 1)

    def test_bypass_routes_around_and_back(self):
        self.board.insert(0, "Fuzz")
        self.board.bypass(0)
        self.assertEqual(self.edges(), [("Source", "Sink")])
        self.board.bypass(0, False)
        self.assertEqual(self.edges(), [("Fuzz", "Sink"), ("Source", "Fuzz")])

    def test_remove_then_collect_releases_the_node(self):
        fuzz = self.board.insert(0, "Fuzz").node
        self.board.remove(0)
        self.assertEqual(self.edges(), [("Source", "Sink")])
        self.assertEqual(self.graph.find_node_id(fuzz), -1)
        self.assertIn(fuzz, self.board._removed)
        self.board.collect()
        self.assertEqual(self.board._removed, [])

    def test_every_prefix_of_an_edit_is_a_working_graph(self):
        # the audio thread may drain the queue between any two posts
        for name in ("Fuzz", "Gain", "Reverb", "Delay"):
            self.board.insert(0, name)
        post = Board._post

        def checked_post(fn, *args):
            post(fn, *args)
            edges = dict(self.edges())
            node, seen = "Source", set()
            while node != "Sink":
                self.assertNotIn(node, seen, "cycle")
                seen.add(node)
                node = edges[node]  # KeyError: the source is cut off
            for start in edges:
                node, steps = start, 0
                while node in edges:
                    node, steps = edges[node], steps + 1
                    self.assertLessEqual(steps, len(edges), "cycle")

        with mock.patch.object(Board, "_post", staticmethod(checked_post)):
            for i in range(4):
                for j in range(4):
                    self.board.move(i, j)
            self.board.bypass(1)
            self.board.move(1, 3)
            self.board.bypass(3, False)
            self.board.remove(2)
            self.board.resync()

    def test_edits_made_while_the_queue_is_full_all_arrive(self):
        fuzz = self.board.insert(0, "Fuzz").node
        self.board.insert(1, "Gain")
        self.board.insert(2, "Reverb")
        self.graph.read(8)
        while self.graph.post_connect(self.board.slots[2].node, self.sink):
            pass
        for edit in (lambda: self.board.remove(0), lambda: self.board.bypass(0),
                     lambda: self.board.insert(1, "Delay")):
            with self.assertRaises(QueueFull):
                edit()
            self.assertFalse(self.board.synced)
        self.graph.read(8)
        self.board.resync()
        self.assertTrue(self.board.synced)
        self.assertEqual(self.edges(), [("Delay", "Reverb"), ("Reverb", "Sink"), ("Source", "Delay")])
        self.assertIn(fuzz, self.board._removed)
        self.board.collect()
        self.assertEqual(self.board._removed, [])

    def test_cabinet_has_an_impulse_response(self):
        def render(graph, source):
            riff = ampcore.FileInputNode(graph, str(ensure()), 1, SR)
            graph.connect(riff, source)
            graph.connect_to_output(self.sink)
            return graph.read(4096)

        dry = render(self.graph, self.src)
        self.setUp()
        self.board.insert(0, "Cabinet")
        wet = render(self.graph, self.src)
        self.assertGreater(max(map(abs, wet)), 0.01)
        self.assertNotEqual(wet, dry)

    def pedals(self):
        return [(s.type_name, s.bypassed) for s in self.board.slots]

    def test_a_pedal_switched_back_on_does_not_replay_old_sound(self):
        self.graph.connect_to_output(self.sink)
        for name in ("Delay", "Reverb"):
            with self.subTest(pedal=name):
                self.setUp()
                self.graph.connect_to_output(self.sink)
                pedal = self.board.insert(0, name)
                pedal.node.set_parameter_value(1, 0.8)
                riff = ampcore.FileInputNode(self.graph, str(ensure()), 1, SR)
                self.graph.connect(riff, self.src)
                self.graph.read(SR)
                self.assertGreater(max(map(abs, self.graph.read(2048))), 0.01)
                self.board.bypass(0)
                self.board.set_source(ampcore.Gain(self.graph, 1))  # silence
                self.silence = self.board.source
                self.graph.read(2048)
                self.board.bypass(0, False)
                self.assertEqual(max(map(abs, self.graph.read(SR))), 0.0)
                self.assertAlmostEqual(pedal.node.get_parameter_value(1), 0.8, places=6)
                self.board.collect()
                self.assertEqual(self.board._removed, [])

    def test_preset_round_trip(self):
        for i, name in enumerate(("Fuzz", "Delay", "Biquad", "Cabinet", "Meter")):
            self.board.insert(i, name)
        self.board.slots[0].node.set_parameter_value(0, 12.345)
        self.board.bypass(1)
        self.board.bypass(4)
        self.board.move(2, 0)
        self.graph.read(8)
        text, pedals, edges = self.board.to_json(), self.pedals(), self.edges()

        self.board.load_json('{"nodes": [], "connections": []}')
        self.assertEqual(self.edges(), [("Source", "Sink")])
        self.board.load_json(text)
        self.assertEqual(self.pedals(), pedals)
        self.assertEqual(self.edges(), edges)
        self.assertEqual(self.board.to_json(), text)
        self.board.collect()
        self.assertEqual(self.board._removed, [])

    def test_a_preset_from_another_program(self):
        # out of order, with an audio input, a value out of range and an extra one
        self.board.load_json("""{"nodes": [
            {"id": 7, "type": "Reverb"}, {"id": 2, "type": "Gain"},
            {"id": 5, "type": "Fuzz", "params": {"gain": 1e9, "colour": 1}},
            {"id": 1, "type": "AudioInput"}],
            "connections": [{"from": 5, "to": 7}, {"from": 7, "to": "output"}, {"from": 1, "to": 5}]}""")
        self.assertEqual(self.pedals(), [("Fuzz", False), ("Reverb", False), ("Gain", True)])
        self.assertEqual(self.board.slots[0].node.get_parameter_value(0), 100.0)
        self.assertEqual(self.edges(), [("Fuzz", "Reverb"), ("Reverb", "Sink"), ("Source", "Fuzz")])

    def test_bad_presets_change_nothing(self):
        self.board.insert(0, "Fuzz")
        before = self.board.to_json()

        def preset(nodes, connections):
            return json.dumps({"nodes": nodes, "connections": connections})

        gain = [{"id": i, "type": "Gain"} for i in (1, 2, 3)]
        bad = [before[:n] for n in range(len(before))]
        bad += ["[]", "null", "[" * 100000, '{"nodes": 1, "connections": []}', '{"nodes": []}',
                preset([{"id": 1, "type": "Nope"}], []),
                preset([{"id": [], "type": "Gain"}], []),
                preset([{"id": 1, "type": []}], []),
                preset([{"id": 1, "type": "Gain", "params": {"gain": "loud"}}], []),
                preset([{"id": 1, "type": "Gain", "params": {"gain": math.nan}}], []),
                preset([{"id": 1, "type": "Gain", "params": {"gain": 10 ** 400}}], []),
                preset(gain + gain[:1], []),
                preset(gain, [{"from": 1, "to": 1}]),
                preset(gain, [{"from": 1, "to": []}]),
                preset(gain, [{"from": 1, "to": 2}, {"from": 2, "to": 1}]),
                preset(gain, [{"from": 1, "to": 2}]),
                preset(gain, [{"from": 1, "to": 9}, {"from": 9, "to": "output"}]),
                preset(gain, [{"from": 1, "to": "output"}, {"from": 2, "to": "output"}]),
                preset(gain, [{"from": 1, "to": "output"}, {"from": 2, "to": 3}, {"from": 3, "to": 2}]),
                preset(gain, [{"from": 1, "to": 2}, {"from": 1, "to": 3}]),
                preset([{"id": i, "type": "Gain"} for i in range(MAX_SLOTS + 1)], [])]
        for text in bad:
            with self.subTest(text=text[:80]), self.assertRaises(PresetError):
                self.board.load_json(text)
        self.assertEqual(self.board.to_json(), before)
        self.assertEqual(self.edges(), [("Fuzz", "Sink"), ("Source", "Fuzz")])

    def test_a_full_board_can_be_replaced(self):
        for i in range(MAX_SLOTS):
            self.board.insert(i, "Gain")
            self.graph.read(8)
        with self.assertRaises(ValueError):
            self.board.insert(0, "Gain")
        text = self.board.to_json()
        with self.assertRaises(QueueFull):
            self.board.load_json(text)
        for _ in range(3):
            self.graph.read(8)
            self.board.collect()
            if not self.board.synced:
                try:
                    self.board.resync()
                except QueueFull:
                    pass
        self.assertTrue(self.board.synced)
        self.graph.read(8)
        self.board.collect()
        self.assertEqual(self.board._removed, [])
        self.assertEqual(self.board.to_json(), text)

    def test_source_can_be_swapped(self):
        other = ampcore.Gain(self.graph, 1)
        self.graph.register_node("Other", other)
        self.board.insert(0, "Fuzz")
        self.board.set_source(other)
        self.assertEqual(self.edges(), [("Fuzz", "Sink"), ("Other", "Fuzz")])
        self.board.set_source(other)

        while self.graph.post_connect(self.board.slots[0].node, self.sink):
            pass
        for source in (self.src, other, self.src):
            with self.assertRaises(QueueFull):
                self.board.set_source(source)
        self.graph.read(8)
        self.board.resync()
        self.assertEqual(self.edges(), [("Fuzz", "Sink"), ("Source", "Fuzz")])

    def test_discarded_sources_are_released(self):
        self.board.insert(0, "Fuzz")
        first, second = (ampcore.Gain(self.graph, 1) for _ in range(2))
        self.board.set_source(first)
        self.board.set_source(second, discard=first)  # in use
        self.board.set_source(self.src)
        self.board.set_source(self.src, discard=second)  # not in use
        self.assertEqual(self.board._removed, [first, second])
        self.assertEqual(self.edges(), [("Fuzz", "Sink"), ("Source", "Fuzz")])
        self.board.collect()
        self.assertEqual(self.board._removed, [])

    def test_queue_full_raises_and_resync_recovers(self):
        while self.graph.post_connect(self.src, self.sink):
            pass
        with self.assertRaises(QueueFull):
            self.board.insert(0, "Fuzz")
        self.graph.read(8)
        self.board.resync()
        self.assertEqual(self.edges(), [("Fuzz", "Sink"), ("Source", "Fuzz")])


if __name__ == "__main__":
    unittest.main()
