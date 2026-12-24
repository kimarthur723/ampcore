#include <catch2/catch_test_macros.hpp>

#include <vector>

import processor_graph;
import audio_input_node;
import primitives;

TEST_CASE("audio input feeds a device block larger than miniaudio's chunk size", "[audio_input]")
{
    constexpr int channels = 2;
    constexpr int frames = 1100; // read as 480 + 480 + 140 behind an effect

    ProcessorGraph graph(channels);
    AudioInputNode input(graph, channels);
    Gain gain(graph, channels, 1.0f);
    graph.connect(&input, &gain);
    graph.connectToOutput(&gain);

    std::vector<float> in(frames * channels), out(frames * channels);

    // the second block must start from its own first frame
    for (int block = 0; block < 2; ++block)
    {
        for (std::size_t i = 0; i < in.size(); ++i)
            in[i] = static_cast<float>(block * 10000 + static_cast<int>(i) + 1);

        input.writeInput(in.data(), frames);
        REQUIRE(graph.read(out.data(), frames) == frames);
        input.clearInput();
        REQUIRE(out == in);
    }
}

TEST_CASE("audio input is silent past the end of the block", "[audio_input]")
{
    ProcessorGraph graph(1);
    AudioInputNode input(graph, 1);
    graph.connectToOutput(&input);

    std::vector<float> in(4, 1.0f), out(8, -1.0f);
    input.writeInput(in.data(), 4);
    graph.read(out.data(), 8);
    REQUIRE(out == std::vector<float>{1, 1, 1, 1, 0, 0, 0, 0});
}
