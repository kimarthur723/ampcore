import json
import unittest
from unittest import mock

import ampcore

from board import Board, QueueFull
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
