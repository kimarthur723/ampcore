"""Ordered effect slots between a fixed source and sink, mirrored onto a live
ProcessorGraph through its command queue. The Board is the source of truth;
the graph is rewired to match after every edit."""
import json
from dataclasses import dataclass

import ampcore

from make_riff import ensure_ir


class QueueFull(RuntimeError):
    """The graph's command queue rejected a command. The edit is kept in the
    model; call Board.resync() once the queue has drained."""


class PresetError(ValueError):
    """Not a preset this board can show; the board is unchanged."""


# A full resync plus removals has to make progress through a 63-command queue.
MAX_SLOTS = 32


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
        self._unplugged: list = []  # former sources, post_disconnect not accepted yet
        self._detaching: list = []  # out of the model, post_remove not accepted yet
        self._removed: list = []    # posted; kept alive until the graph hands them back
        self.resync()

    def chain(self):
        return [self.source] + [s.node for s in self.slots if not s.bypassed] + [self.sink]

    def _create(self, type_name):
        return NODE_TYPES[type_name](self.graph, self.graph.get_channels(), self.sample_rate)

    def insert(self, index, type_name):
        if len(self.slots) >= MAX_SLOTS:
            raise ValueError(f"the board is full ({MAX_SLOTS} pedals)")
        node = self._create(type_name)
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
        slot = self.slots[index]
        if slot.bypassed == on:
            return
        old = self.chain()
        if not on:
            # Nothing runs a bypassed node, so a delay or reverb still holds what
            # it heard before. Start afresh instead of playing that back.
            fresh = self._create(slot.type_name)
            for p in range(fresh.get_parameter_count()):
                fresh.set_parameter_value(p, slot.node.get_parameter_value(p))
            self.graph.register_node(slot.type_name, fresh)
            self._detaching.append(slot.node)
            slot.node = fresh
        slot.bypassed = on
        self._rewire(old)

    def set_source(self, node, discard=None):
        """Swap the source. The caller keeps every source alive, except one passed
        as discard: that is removed from the graph, and the board holds on to it
        until the audio thread is done with it."""
        old = self.chain()
        if node is not self.source:
            self._unplugged.append(self.source)
        self._unplugged = [n for n in self._unplugged if n is not node and n is not discard]
        self.source = node
        if discard is not None:
            self._detaching.append(discard)
        self._rewire(old)

    def to_json(self):
        """The board as an ampcore preset: nodes in strip order, the active ones
        chained to the output, bypassed ones left unconnected."""
        nodes, active = [], []
        for id_, slot in enumerate(self.slots, 1):
            node = slot.node
            params = {node.get_parameter_info(p).name: node.get_parameter_value(p)
                      for p in range(node.get_parameter_count())}
            nodes.append({"id": id_, "type": slot.type_name, "params": params})
            if not slot.bypassed:
                active.append(id_)
        connections = [{"from": a, "to": b} for a, b in zip(active, active[1:] + ["output"])]
        return json.dumps({"nodes": nodes, "connections": connections}, indent=2, allow_nan=False)

    def load_json(self, text):
        """Replace every pedal. Raises PresetError before changing anything."""
        slots = []
        for type_name, params, bypassed in read_preset(text):
            node = self._create(type_name)
            for p in range(node.get_parameter_count()):
                info = node.get_parameter_info(p)
                if info.name in params:
                    node.set_parameter_value(
                        p, min(max(params[info.name], info.min_value), info.max_value))
            slots.append(Slot(node, type_name, bypassed))

        old = self.chain()
        self._detaching += [s.node for s in self.slots]
        self.slots = slots
        for s in slots:
            self.graph.register_node(s.type_name, s.node)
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
        while self._unplugged:
            self._post(self.graph.post_disconnect, self._unplugged[0])
            self._unplugged.pop(0)
        while self._detaching:
            self._post(self.graph.post_remove, self._detaching[0])
            self._removed.append(self._detaching.pop(0))
        self.synced = True

    @staticmethod
    def _post(fn, *args):
        if not fn(*args):
            raise QueueFull(fn.__name__)


def read_preset(text):
    """Pedals of a preset in strip order, as (type_name, params, bypassed)."""
    try:
        preset = json.loads(text)
        nodes = {n["id"]: (n["type"], dict(n.get("params", {}))) for n in preset["nodes"]}
        edges = {c["from"]: c["to"] for c in preset["connections"]}
        targets = set(edges.values())
        complete = len(nodes) == len(preset["nodes"]) and len(edges) == len(preset["connections"])
    except (ValueError, KeyError, TypeError, AttributeError, RecursionError) as exc:
        raise PresetError(f"not a preset: {exc}") from None
    if not complete:
        raise PresetError("duplicate node, or a node with two outputs")

    for type_name, params in nodes.values():
        if type_name not in [*NODE_TYPES, "AudioInput"]:
            raise PresetError(f"unknown node type {type_name!r}")
        for name, value in params.items():
            if type(value) not in (int, float) or not abs(value) < 1e38:  # nor nan
                raise PresetError(f"{type_name}: bad value for {name}")

    # follow the chain; presets saved by other programs may list it out of order
    heads = set(edges) - targets
    if edges and len(heads) != 1:
        raise PresetError("the connections are not a single chain")
    chain, node = [], heads.pop() if heads else "output"
    while node != "output":
        if node not in edges or node not in nodes:
            raise PresetError("the connections don't lead to the output")
        chain.append(node)
        node = edges[node]
    if len(chain) != len(edges):
        raise PresetError("the connections are not a single chain")

    order = list(nodes)
    if [n for n in order if n in edges] != chain:
        order = chain + [n for n in order if n not in edges]
    # the board brings its own source
    pedals = [(*nodes[n], n not in edges) for n in order if nodes[n][0] != "AudioInput"]
    if len(pedals) > MAX_SLOTS:
        raise PresetError(f"more than {MAX_SLOTS} pedals")
    return pedals
