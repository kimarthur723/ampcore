// pybind11 bindings against the C++ module interfaces, not the C ABI (see README.md)
// pybind11 headers must be included before any import — GCC 14 modules quirk
#include <pybind11/pybind11.h>
#include "miniaudio.h"

import node_base;
import processor_graph;
import audio_engine;
import source_node;
import effect_node;
import audio_input_node;
import file_input_node;
import fuzz;
import delay;
import primitives;
import noise_gate;
import compressor;
import reverb;
import tone_stack;
import meter_node;
import cabinet;


namespace py = pybind11;

PYBIND11_MODULE(ampcore, m)
{
    m.doc() = "Direct pybind11 bindings for the ampcore C++ audio engine";

    // ── ParameterInfo ───────────────────────────────────────────────────────
    py::class_<ParameterInfo>(m, "ParameterInfo")
        .def_readonly("name", &ParameterInfo::name)
        .def_readonly("min_value", &ParameterInfo::min_value)
        .def_readonly("max_value", &ParameterInfo::max_value)
        .def_readonly("default_value", &ParameterInfo::default_value)
        .def_readonly("unit", &ParameterInfo::unit);

    // ── NodeBase ────────────────────────────────────────────────────────────
    py::class_<NodeBase>(m, "NodeBase")
        .def("get_parameter_count", &NodeBase::getParameterCount)
        .def("get_parameter_info", &NodeBase::getParameterInfo)
        .def("get_parameter_value", &NodeBase::getParameterValue)
        .def("set_parameter_value", &NodeBase::setParameterValue);

    // ── ProcessorGraph ──────────────────────────────────────────────────────
    py::class_<ProcessorGraph>(m, "ProcessorGraph")
        .def(py::init<ma_uint32>(), py::arg("channels"))
        .def("get_channels", &ProcessorGraph::getChannels)
        // immediate — before the engine starts
        .def("connect", &ProcessorGraph::connect, py::arg("from_node").none(false), py::arg("to_node").none(false))
        .def("connect_to_output", &ProcessorGraph::connectToOutput, py::arg("node").none(false))
        // queued — once the engine is running
        .def("post_connect", &ProcessorGraph::postConnect, py::arg("from_node").none(false), py::arg("to_node").none(false))
        .def("post_connect_to_output", &ProcessorGraph::postConnectToOutput, py::arg("node").none(false))
        .def("post_disconnect", &ProcessorGraph::postDisconnect, py::arg("node").none(false));

    // ── AudioEngine ─────────────────────────────────────────────────────────
    // keep_alive<1, 2>: the graph must outlive the engine
    py::class_<AudioEngine>(m, "AudioEngine")
        .def(py::init<ProcessorGraph&, ma_uint32, ma_uint32, ma_uint32>(),
             py::arg("graph"), py::arg("sample_rate") = 44100,
             py::arg("capture_channels") = 0, py::arg("frames_per_buffer") = 512,
             py::keep_alive<1, 2>())
        // both block on the device; other Python threads can run meanwhile
        .def("start", &AudioEngine::start, py::call_guard<py::gil_scoped_release>())
        .def("stop", &AudioEngine::stop, py::call_guard<py::gil_scoped_release>())
        .def("is_started", &AudioEngine::isStarted)
        .def("get_sample_rate", &AudioEngine::getSampleRate)
        // keep_alive<1, 2>: the input node must outlive the engine
        .def("set_input_node", &AudioEngine::setInputNode, py::arg("node"),
             py::keep_alive<1, 2>());

    // ── Nodes ───────────────────────────────────────────────────────────────
    // keep_alive<1, 2> on every ctor: a live node keeps its graph alive

    py::class_<AudioInputNode, NodeBase>(m, "AudioInputNode")
        .def(py::init<ProcessorGraph&, ma_uint32>(),
             py::arg("graph"), py::arg("channels"), py::keep_alive<1, 2>());

    py::class_<FileInputNode, NodeBase>(m, "FileInputNode")
        .def(py::init<ProcessorGraph&, const char*, ma_uint32, ma_uint32>(),
             py::arg("graph"), py::arg("path"), py::arg("channels"), py::arg("sample_rate"),
             py::keep_alive<1, 2>())
        .def("set_looping", &FileInputNode::setLooping, py::arg("loop"))
        .def("is_looping", &FileInputNode::isLooping);

    py::class_<Fuzz, NodeBase>(m, "Fuzz")
        .def(py::init<ProcessorGraph&, ma_uint32, float, float>(),
             py::arg("graph"), py::arg("channels"),
             py::arg("gain") = 10.0f, py::arg("threshold") = 0.3f,
             py::keep_alive<1, 2>());

    py::class_<Delay, NodeBase>(m, "Delay")
        .def(py::init<ProcessorGraph&, ma_uint32, ma_uint32, float, float, float>(),
             py::arg("graph"), py::arg("channels"), py::arg("sample_rate"),
             py::arg("delay_seconds") = 0.5f, py::arg("feedback") = 0.4f, py::arg("mix") = 0.5f,
             py::keep_alive<1, 2>());

    py::class_<Gain, NodeBase>(m, "Gain")
        .def(py::init<ProcessorGraph&, ma_uint32, float>(),
             py::arg("graph"), py::arg("channels"), py::arg("gain") = 1.0f,
             py::keep_alive<1, 2>());

    py::class_<Biquad, NodeBase> biquad(m, "Biquad");
    py::enum_<Biquad::Mode>(biquad, "Mode")
        .value("LOW_PASS", Biquad::Mode::LowPass)
        .value("HIGH_PASS", Biquad::Mode::HighPass)
        .value("BAND_PASS", Biquad::Mode::BandPass)
        .value("NOTCH", Biquad::Mode::Notch)
        .value("PEAK", Biquad::Mode::Peak)
        .value("LOW_SHELF", Biquad::Mode::LowShelf)
        .value("HIGH_SHELF", Biquad::Mode::HighShelf);
    biquad.def(py::init<ProcessorGraph&, ma_uint32, ma_uint32, Biquad::Mode, float, float, float>(),
               py::arg("graph"), py::arg("channels"), py::arg("sample_rate"),
               py::arg("mode") = Biquad::Mode::LowPass, py::arg("freq") = 1000.0f,
               py::arg("q") = 0.707f, py::arg("db_gain") = 0.0f,
               py::keep_alive<1, 2>());

    py::class_<NoiseGate, NodeBase>(m, "NoiseGate")
        .def(py::init<ProcessorGraph&, ma_uint32, ma_uint32, float, float, float>(),
             py::arg("graph"), py::arg("channels"), py::arg("sample_rate"),
             py::arg("threshold_db") = -40.0f, py::arg("attack") = 0.001f, py::arg("release") = 0.1f,
             py::keep_alive<1, 2>());

    py::class_<Compressor, NodeBase>(m, "Compressor")
        .def(py::init<ProcessorGraph&, ma_uint32, ma_uint32, float, float, float, float, float>(),
             py::arg("graph"), py::arg("channels"), py::arg("sample_rate"),
             py::arg("threshold_db") = -20.0f, py::arg("ratio") = 4.0f,
             py::arg("attack") = 0.01f, py::arg("release") = 0.1f, py::arg("makeup_gain_db") = 0.0f,
             py::keep_alive<1, 2>());

    py::class_<Reverb, NodeBase>(m, "Reverb")
        .def(py::init<ProcessorGraph&, ma_uint32, ma_uint32, float, float, float>(),
             py::arg("graph"), py::arg("channels"), py::arg("sample_rate") = 44100,
             py::arg("room_size") = 0.5f, py::arg("damping") = 0.5f, py::arg("mix") = 0.3f,
             py::keep_alive<1, 2>());

    py::class_<ToneStack, NodeBase>(m, "ToneStack")
        .def(py::init<ProcessorGraph&, ma_uint32, ma_uint32, float, float, float>(),
             py::arg("graph"), py::arg("channels"), py::arg("sample_rate"),
             py::arg("bass") = 5.0f, py::arg("mid") = 5.0f, py::arg("treble") = 5.0f,
             py::keep_alive<1, 2>());

    py::class_<CabinetNode, NodeBase>(m, "CabinetNode")
        .def(py::init<ProcessorGraph&, ma_uint32, ma_uint32>(),
             py::arg("graph"), py::arg("channels"), py::arg("max_block_size") = 4096,
             py::keep_alive<1, 2>())
        .def("load_ir", &CabinetNode::loadIR, py::arg("path"), py::arg("sample_rate"))
        .def("set_mix", &CabinetNode::setMix, py::arg("mix"));

    py::class_<MeterNode, NodeBase>(m, "MeterNode")
        .def(py::init<ProcessorGraph&, ma_uint32>(),
             py::arg("graph"), py::arg("channels"), py::keep_alive<1, 2>())
        .def("get_rms", &MeterNode::getRMS, py::arg("channel"))
        .def("get_peak", &MeterNode::getPeak, py::arg("channel"));
}
