#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "wav.h"

#include <cmath>
#include <cstring>
#include <filesystem>
#include <vector>

import processor_graph;
import file_input_node;

namespace {

constexpr int kFrames = 8;

std::vector<int16_t> ramp()
{
    std::vector<int16_t> s;
    for (int i = 0; i < kFrames; ++i) s.push_back(static_cast<int16_t>((i + 1) * 1000));
    return s;
}

float expected(int frame) { return ((frame % kFrames) + 1) * 1000.0f / 32768.0f; }

} // namespace

TEST_CASE("FileInputNode goes silent at EOF when not looping", "[file_input]")
{
    ProcessorGraph graph(1);
    FileInputNode node(graph, writeWav("ampcore_ramp.wav", ramp()).c_str(), 1, 44100);
    REQUIRE_FALSE(node.isLooping());

    float out[20];
    std::memset(out, 0x7f, sizeof(out));
    node.process(out, nullptr, 20);

    for (int i = 0; i < kFrames; ++i) REQUIRE(out[i] == Catch::Approx(expected(i)));
    for (int i = kFrames; i < 20; ++i) REQUIRE(out[i] == 0.0f);
}

TEST_CASE("FileInputNode wraps around at EOF when looping", "[file_input]")
{
    ProcessorGraph graph(1);
    FileInputNode node(graph, writeWav("ampcore_ramp.wav", ramp()).c_str(), 1, 44100);
    node.setLooping(true);

    // 20 frames from an 8-frame file spans two wraps inside one call
    float out[20];
    node.process(out, nullptr, 20);
    for (int i = 0; i < 20; ++i) REQUIRE(out[i] == Catch::Approx(expected(i)));

    // and the wrap position carries across calls
    float next[4];
    node.process(next, nullptr, 4);
    for (int i = 0; i < 4; ++i) REQUIRE(next[i] == Catch::Approx(expected(20 + i)));
}

TEST_CASE("FileInputNode looping an empty file yields silence, not a hang", "[file_input]")
{
    ProcessorGraph graph(1);
    FileInputNode node(graph, writeWav("ampcore_empty.wav", {}).c_str(), 1, 44100);
    node.setLooping(true);

    float out[16];
    std::memset(out, 0x7f, sizeof(out));
    node.process(out, nullptr, 16);
    for (float v : out) REQUIRE(v == 0.0f);
}

TEST_CASE("FileInputNode does not read the file while playing", "[file_input]")
{
    std::vector<int16_t> samples(200000);
    for (std::size_t i = 0; i < samples.size(); ++i) samples[i] = static_cast<int16_t>(i % 30000);
    auto path = writeWav("ampcore_long.wav", samples);

    ProcessorGraph graph(1);
    FileInputNode node(graph, path.c_str(), 1, 44100);
    std::filesystem::resize_file(path, 44);

    std::vector<float> out(samples.size());
    for (std::size_t pos = 0; pos < out.size(); pos += 500) node.process(&out[pos], nullptr, 500);
    bool same = true;
    for (std::size_t i = 0; i < out.size(); ++i) same = same && out[i] == samples[i] / 32768.0f;
    REQUIRE(same);
}

TEST_CASE("FileInputNode throws when the file is missing", "[file_input]")
{
    ProcessorGraph graph(1);
    REQUIRE_THROWS(FileInputNode(graph, "/no/such/file.wav", 1, 44100));
}

TEST_CASE("looping a file of another sample rate is seamless", "[file_input]")
{
    for (unsigned rate : {22050u, 48000u, 96000u})
    {
        ProcessorGraph graph(1);
        std::vector<int16_t> samples(rate / 10, 16384);
        FileInputNode node(graph, writeWav("resampled.wav", samples, rate).c_str(), 1, 44100);
        node.setLooping(true);

        std::vector<float> out(3 * 4410);
        node.process(out.data(), nullptr, static_cast<unsigned>(out.size()));
        for (std::size_t i = 100; i < out.size(); ++i)
            if (std::fabs(out[i] - 0.5f) > 0.01f) FAIL("rate " << rate << " frame " << i << ": " << out[i]);
    }
}

TEST_CASE("looping can be turned on after the end was reached", "[file_input]")
{
    ProcessorGraph graph(1);
    FileInputNode node(graph, writeWav("late.wav", ramp()).c_str(), 1, 44100);
    float out[kFrames * 2];
    node.process(out, nullptr, kFrames * 2);
    node.setLooping(true);
    node.process(out, nullptr, kFrames);
    REQUIRE(out[0] == Catch::Approx(expected(0)));
    REQUIRE(out[kFrames - 1] == Catch::Approx(expected(kFrames - 1)));
}
