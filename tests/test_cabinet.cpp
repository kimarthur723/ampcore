#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "wav.h"

#include <vector>

import processor_graph;
import cabinet;

namespace {

constexpr float kUnit = 32767.0f / 32768.0f;

std::vector<float> ramp(int n)
{
    std::vector<float> v(n);
    for (int i = 0; i < n; ++i) v[i] = static_cast<float>(i + 1) / n;
    return v;
}

} // namespace

TEST_CASE("Cabinet passes audio through until an IR is loaded", "[cabinet]")
{
    ProcessorGraph graph(1);
    CabinetNode cab(graph, 1);

    auto in = ramp(8);
    std::vector<float> out(8);
    cab.process(out.data(), in.data(), 8);
    REQUIRE(out == in);
}

TEST_CASE("Cabinet with a unit impulse IR is an identity", "[cabinet]")
{
    ProcessorGraph graph(1);
    CabinetNode cab(graph, 1, 16);
    REQUIRE(cab.loadIR(writeWav("ampcore_ir_unit.wav", {32767}).c_str(), 44100));

    auto in = ramp(16);
    std::vector<float> out(16);
    cab.process(out.data(), in.data(), 16);
    for (int i = 0; i < 16; ++i) REQUIRE(out[i] == Catch::Approx(in[i] * kUnit).margin(1e-5f));
}

TEST_CASE("Cabinet delayed impulse carries across variable block sizes", "[cabinet]")
{
    ProcessorGraph graph(1);
    CabinetNode cab(graph, 1, 16);
    REQUIRE(cab.loadIR(writeWav("ampcore_ir_delay.wav", {0, 0, 0, 0, 0, 32767}).c_str(), 44100));

    auto in = ramp(24);
    std::vector<float> out(24);
    cab.process(out.data(), in.data(), 8);
    cab.process(out.data() + 8, in.data() + 8, 16);

    for (int i = 0; i < 5; ++i) REQUIRE(out[i] == Catch::Approx(0.0f).margin(1e-5f));
    for (int i = 5; i < 24; ++i) REQUIRE(out[i] == Catch::Approx(in[i - 5] * kUnit).margin(1e-5f));
}

TEST_CASE("Cabinet passes through blocks larger than maxBlockSize", "[cabinet]")
{
    ProcessorGraph graph(1);
    CabinetNode cab(graph, 1, 8);
    REQUIRE(cab.loadIR(writeWav("ampcore_ir_unit.wav", {32767}).c_str(), 44100));

    auto in = ramp(16);
    std::vector<float> out(16);
    cab.process(out.data(), in.data(), 16);
    REQUIRE(out == in);
}

TEST_CASE("Cabinet mix blends dry and wet", "[cabinet]")
{
    ProcessorGraph graph(1);
    CabinetNode cab(graph, 1, 8);
    REQUIRE(cab.loadIR(writeWav("ampcore_ir_half.wav", {16384}).c_str(), 44100));
    cab.setParameterValue(0, 0.5f);

    float in[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    float out[4];
    cab.process(out, in, 4);
    for (float v : out) REQUIRE(v == Catch::Approx(0.5f + 0.5f * (16384.0f / 32768.0f)).margin(1e-5f));
}
