// The documented contract with two real threads: one reads, one edits.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <thread>
#include <vector>

import node_base;
import processor_graph;
import audio_input_node;
import delay;
import primitives;

TEST_CASE("editing a live graph loses no node and no block", "[threads]")
{
    ProcessorGraph graph(1);
    AudioInputNode input(graph, 1);
    graph.connectToOutput(&input);

    std::atomic<bool> stop{false};
    std::atomic<int> blocks{0}, silent{0};
    std::thread audio([&] {
        std::vector<float> in(512, 1.0f), out(512);
        while (!stop)
        {
            input.writeInput(in.data(), 512);
            graph.read(out.data(), 512);
            input.clearInput();
            // dry signal reaches the output through every version of the chain
            if (std::fabs(out[511]) < 0.4f) ++silent;
            ++blocks;
        }
    });

    int made = 0, freed = 0;
    auto collect = [&] { graph.collectGarbage([&](NodeBase* n) { delete n; ++freed; }); };
    auto post = [&](auto&& command) {
        while (!command()) { collect(); std::this_thread::yield(); }
    };
    for (int round = 0; round < 1500; ++round)
    {
        NodeBase* node = round % 2 ? static_cast<NodeBase*>(new Gain(graph, 1))
                                   : static_cast<NodeBase*>(new Delay(graph, 1, 44100, 0.01f));
        ++made;
        post([&] { return graph.postConnectToOutput(node); });
        post([&] { return graph.postConnect(&input, node); });
        node->setParameterValue(0, 1.0f);
        post([&] { return graph.postConnectToOutput(&input); });
        post([&] { return graph.postRemove(node); });
        collect();
    }
    while (graph.hasPendingCommands()) std::this_thread::yield();
    collect();
    stop = true;
    audio.join();

    REQUIRE(blocks > 0);
    REQUIRE(silent == 0);
    REQUIRE(freed == made);
}
