#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "wav.h"

#include <cmath>
#include <random>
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

TEST_CASE("Cabinet splits blocks larger than maxBlockSize", "[cabinet]")
{
    ProcessorGraph graph(1);
    CabinetNode cab(graph, 1, 8);
    REQUIRE(cab.loadIR(writeWav("ampcore_ir_late_half.wav", {0, 0, 0, 16384}).c_str(), 44100));

    auto in = ramp(20);
    std::vector<float> out(20);
    cab.process(out.data(), in.data(), 20);
    for (int i = 0; i < 20; ++i)
        REQUIRE(out[i] == Catch::Approx(i < 3 ? 0.0f : 0.5f * in[i - 3]).margin(1e-5f));
}

TEST_CASE("Cabinet matches direct convolution", "[cabinet]")
{
    std::mt19937 rng(1);
    std::uniform_int_distribution<int> noise(-3000, 3000);
    std::vector<int16_t> ir(1500);
    for (std::size_t i = 0; i < ir.size(); ++i)
        ir[i] = static_cast<int16_t>(noise(rng) * std::exp(-4.0 * i / ir.size()));
    auto path = writeWav("ampcore_ir_noise.wav", ir);

    for (int channels : {1, 2, 3})
    {
        ProcessorGraph graph(channels);
        CabinetNode cab(graph, channels, 480);
        REQUIRE(cab.loadIR(path.c_str(), 44100));

        const std::vector<int> blocks = {480, 32, 1, 700, 480, 307};
        int frames = 0;
        for (int b : blocks) frames += b;

        std::vector<float> in(frames * channels), out(in.size());
        for (float& v : in) v = noise(rng) / 6000.0f;
        for (int pos = 0; int b : blocks)
        {
            cab.process(&out[pos * channels], &in[pos * channels], b);
            pos += b;
        }

        double worst = 0.0;
        for (int ch = 0; ch < channels; ++ch)
            for (int i = 0; i < frames; ++i)
            {
                double y = 0.0;
                for (int k = 0; k <= i && k < static_cast<int>(ir.size()); ++k)
                    y += in[(i - k) * channels + ch] * (ir[k] / 32768.0);
                worst = std::max(worst, std::fabs(y - out[i * channels + ch]));
            }
        REQUIRE(worst < 1e-5);
    }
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

TEST_CASE("Cabinet is as loud at any engine sample rate", "[cabinet]")
{
    std::vector<int16_t> ir(480);
    for (std::size_t i = 0; i < ir.size(); ++i)
        ir[i] = static_cast<int16_t>(8000 * std::exp(-0.01 * i));
    auto path = writeWav("ampcore_ir_48k.wav", ir, 48000);

    auto gain = [&](unsigned rate) {
        ProcessorGraph graph(1);
        CabinetNode cab(graph, 1);
        REQUIRE(cab.loadIR(path.c_str(), rate));
        std::vector<float> in(4096, 0.01f), out(4096);
        cab.process(out.data(), in.data(), 4096);
        return out.back() / 0.01f;
    };
    REQUIRE(gain(44100) == Catch::Approx(gain(48000)).epsilon(0.02));
    REQUIRE(gain(96000) == Catch::Approx(gain(48000)).epsilon(0.02));
}

TEST_CASE("Cabinet refuses a sample rate of 0", "[cabinet]")
{
    ProcessorGraph graph(1);
    CabinetNode cab(graph, 1);
    REQUIRE_FALSE(cab.loadIR(writeWav("ampcore_ir_unit.wav", {32767}).c_str(), 0));
}
