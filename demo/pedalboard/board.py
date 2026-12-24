"""Ordered effect slots between a fixed source and sink, mirrored onto a live
ProcessorGraph through its command queue. The Board is the source of truth;
the graph is rewired to match after every edit."""
from dataclasses import dataclass

import ampcore

from make_riff import ensure_ir


class QueueFull(RuntimeError):
    """The graph's command queue rejected a command. The edit is kept in the
    model; call Board.resync() once the queue has drained."""


@dataclass
class Slot:
    node: ampcore.NodeBase
    type_name: str
    bypassed: bool = False


def make_cabinet(graph, channels, sample_rate):
    node = ampcore.CabinetNode(graph, channels)
    path = str(ensure_ir())
    if not node.load_ir(path, sample_rate):
        raise RuntimeError(f"could not load {path}")
    return node


NODE_TYPES = {
    "Gain": lambda g, ch, sr: ampcore.Gain(g, ch),
    "Fuzz": lambda g, ch, sr: ampcore.Fuzz(g, ch),
    "Delay": lambda g, ch, sr: ampcore.Delay(g, ch, sr),
    "Biquad": lambda g, ch, sr: ampcore.Biquad(g, ch, sr),
    "NoiseGate": lambda g, ch, sr: ampcore.NoiseGate(g, ch, sr),
    "Compressor": lambda g, ch, sr: ampcore.Compressor(g, ch, sr),
    "ToneStack": lambda g, ch, sr: ampcore.ToneStack(g, ch, sr),
    "Reverb": lambda g, ch, sr: ampcore.Reverb(g, ch, sr),
    "Cabinet": make_cabinet,
    "Meter": lambda g, ch, sr: ampcore.MeterNode(g, ch),
}


class Board:
    def __init__(self, graph, source, sink, sample_rate):
        self.graph = graph
        self.source = source
        self.sink = sink
        self.sample_rate = sample_rate
        self.slots: list[Slot] = []
        self._detaching: list = []  # out of the model, post_remove not accepted yet
        self._removed: list = []    # posted; kept alive until the graph hands them back
        self.resync()

    def chain(self):
        return [self.source] + [s.node for s in self.slots if not s.bypassed] + [self.sink]

    def insert(self, index, type_name):
        node = NODE_TYPES[type_name](self.graph, self.graph.get_channels(), self.sample_rate)
        self.graph.register_node(type_name, node)
        old = self.chain()
        self.slots.insert(index, Slot(node, type_name))
        self._rewire(old)
        return self.slots[index]

    def remove(self, index):
        old = self.chain()
        self._detaching.append(self.slots.pop(index).node)
        self._rewire(old)

    def move(self, index, to):
        if not 0 <= to < len(self.slots):
            raise IndexError(to)
        old = self.chain()
        self.slots.insert(to, self.slots.pop(index))
        self._rewire(old)

    def bypass(self, index, on=True):
        old = self.chain()
        self.slots[index].bypassed = on
        self._rewire(old)

    def resync(self):
        """Post the whole chain, whatever the graph looks like now."""
        self.synced = False
        self._rewire([])

    def collect(self):
        """Release nodes the audio thread has finished detaching."""
        for node in self.graph.collect_garbage():
            self._removed.remove(node)

    def _rewire(self, old_chain):
        if not self.synced:
            old_chain = []  # an earlier edit only got through in part
        full = not self.synced
        self.synced = False

        # Back to front: the audio thread may apply any prefix of these. Every
        # node then points into a finished tail or along the old chain, so the
        # source always reaches the sink and there is never a cycle.
        new_chain = self.chain()
        old_edges = set(zip(old_chain, old_chain[1:]))
        for a, b in reversed(list(zip(new_chain, new_chain[1:]))):
            if (a, b) not in old_edges:
                self._post(self.graph.post_connect, a, b)
        for slot in self.slots:
            if slot.bypassed and (full or slot.node in old_chain):
                self._post(self.graph.post_disconnect, slot.node)
        while self._detaching:
            self._post(self.graph.post_remove, self._detaching[0])
            self._removed.append(self._detaching.pop(0))
        self.synced = True

    @staticmethod
    def _post(fn, *args):
        if not fn(*args):
            raise QueueFull(fn.__name__)
