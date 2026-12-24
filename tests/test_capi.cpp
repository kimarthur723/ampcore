#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <string>

#include "ampcore_capi.h"

TEST_CASE("c api rejects a handle of the wrong node type", "[capi]")
{
    AmpcoreNode graph = nullptr, fuzz = nullptr, gain = nullptr;
    REQUIRE(ampcore_graph_create(1, &graph) == AMPCORE_OK);
    REQUIRE(ampcore_fuzz_create(graph, 1, 1.0f, 0.5f, &fuzz) == AMPCORE_OK);
    REQUIRE(ampcore_gain_create(graph, 1, 1.0f, &gain) == AMPCORE_OK);

    REQUIRE(ampcore_fuzz_set_gain(fuzz, 2.0f) == AMPCORE_OK);
    REQUIRE(ampcore_fuzz_set_gain(gain, 2.0f) == AMPCORE_ERROR_INVALID_ARG);
    REQUIRE(ampcore_meter_get_rms(fuzz, 0) == 0.0f);

    REQUIRE(ampcore_graph_connect(graph, fuzz, gain) == AMPCORE_OK);
    REQUIRE(ampcore_node_get_parameter_count(gain) > 0);

    ampcore_fuzz_destroy(fuzz);
    ampcore_gain_destroy(gain);
    ampcore_graph_destroy(graph);
}

TEST_CASE("c api nodes may be destroyed after their graph", "[capi]")
{
    AmpcoreNode graph = nullptr, fuzz = nullptr, gain = nullptr;
    REQUIRE(ampcore_graph_create(1, &graph) == AMPCORE_OK);
    REQUIRE(ampcore_fuzz_create(graph, 1, 1.0f, 0.5f, &fuzz) == AMPCORE_OK);
    REQUIRE(ampcore_gain_create(graph, 1, 1.0f, &gain) == AMPCORE_OK);
    REQUIRE(ampcore_graph_connect(graph, fuzz, gain) == AMPCORE_OK);
    REQUIRE(ampcore_graph_connect_to_output(graph, gain) == AMPCORE_OK);

    ampcore_graph_destroy(graph);
    ampcore_gain_destroy(gain);
    ampcore_fuzz_destroy(fuzz);
}

TEST_CASE("c api rejects impossible connections", "[capi]")
{
    AmpcoreNode graph = nullptr, mono = nullptr, stereo = nullptr;
    REQUIRE(ampcore_graph_create(2, &graph) == AMPCORE_OK);
    REQUIRE(ampcore_gain_create(graph, 1, 1.0f, &mono) == AMPCORE_OK);
    REQUIRE(ampcore_gain_create(graph, 2, 1.0f, &stereo) == AMPCORE_OK);

    REQUIRE(ampcore_graph_connect(graph, mono, stereo) == AMPCORE_ERROR_INVALID_ARG);
    REQUIRE(ampcore_graph_post_connect(graph, mono, stereo) == AMPCORE_ERROR_INVALID_ARG);
    REQUIRE(ampcore_graph_connect_to_output(graph, mono) == AMPCORE_ERROR_INVALID_ARG);
    REQUIRE(ampcore_graph_post_connect_to_output(graph, mono) == AMPCORE_ERROR_INVALID_ARG);

    ampcore_node_destroy(mono);
    ampcore_node_destroy(stereo);
    ampcore_node_destroy(nullptr);
    ampcore_graph_destroy(graph);
}

TEST_CASE("c api delay checks its arguments", "[capi]")
{
    AmpcoreNode graph = nullptr, delay = nullptr;
    REQUIRE(ampcore_graph_create(1, &graph) == AMPCORE_OK);
    REQUIRE(ampcore_delay_create(graph, 1, 44100, -1.0f, 0.4f, 0.5f, &delay) == AMPCORE_ERROR_INIT_FAILED);
    REQUIRE(ampcore_delay_create(graph, 1, 0, 0.5f, 0.4f, 0.5f, &delay) == AMPCORE_ERROR_INIT_FAILED);
    REQUIRE(ampcore_delay_create(graph, 1, 44100, 0.0f, 0.4f, 0.5f, &delay) == AMPCORE_OK);
    REQUIRE(ampcore_delay_set_time(delay, 0.25f) == AMPCORE_OK);
    REQUIRE(ampcore_node_get_parameter_value(delay, 2) == 0.25f);
    ampcore_delay_destroy(delay);
    ampcore_graph_destroy(graph);
}

TEST_CASE("c api hands out the nodes of a loaded preset", "[capi]")
{
    auto path = (std::filesystem::temp_directory_path() / "ampcore_capi_preset.json").string();
    AmpcoreNode graph = nullptr, input = nullptr, delay = nullptr;
    REQUIRE(ampcore_graph_create(1, &graph) == AMPCORE_OK);
    REQUIRE(ampcore_audio_input_create(graph, 1, &input) == AMPCORE_OK);
    REQUIRE(ampcore_delay_create(graph, 1, 44100, 0.3f, 0.4f, 0.5f, &delay) == AMPCORE_OK);
    REQUIRE(ampcore_graph_connect(graph, input, delay) == AMPCORE_OK);
    REQUIRE(ampcore_graph_connect_to_output(graph, delay) == AMPCORE_OK);
    REQUIRE(ampcore_preset_save(graph, path.c_str()) == AMPCORE_OK);

    REQUIRE(ampcore_preset_load(graph, path.c_str(), 0) == AMPCORE_ERROR_INVALID_ARG);
    REQUIRE(ampcore_preset_load(graph, path.c_str(), 44100) == AMPCORE_OK);
    std::filesystem::remove(path);

    REQUIRE(ampcore_graph_get_node_count(graph) == 2);
    REQUIRE(ampcore_graph_get_node(graph, 2, nullptr) == nullptr);
    REQUIRE(ampcore_graph_get_node(graph, -1, nullptr) == nullptr);

    const char* type = nullptr;
    REQUIRE(ampcore_graph_get_node(graph, 0, &type) == input);
    REQUIRE(std::string(type) == "AudioInput");
    AmpcoreNode loaded = ampcore_graph_get_node(graph, 1, &type);
    REQUIRE(std::string(type) == "Delay");
    REQUIRE(ampcore_node_get_parameter_value(loaded, 2) == 0.3f);

    ampcore_node_destroy(loaded);
    REQUIRE(ampcore_graph_get_node_count(graph) == 1);

    // removed, but no audio has run yet, so there is nothing to hand back
    REQUIRE(ampcore_graph_post_remove(graph, input) == AMPCORE_OK);
    REQUIRE(ampcore_graph_get_node_count(graph) == 0);
    REQUIRE(ampcore_graph_collect(graph) == nullptr);

    ampcore_graph_destroy(graph);
    ampcore_node_destroy(input);
}
