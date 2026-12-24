#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <functional>
#include <string>
#include <vector>

#include "ampcore_capi.h"
#include "wav.h"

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
    auto path = tempFile("preset.json");
    AmpcoreNode graph = nullptr, input = nullptr, delay = nullptr;
    REQUIRE(ampcore_graph_create(1, &graph) == AMPCORE_OK);
    REQUIRE(ampcore_audio_input_create(graph, 1, &input) == AMPCORE_OK);
    REQUIRE(ampcore_delay_create(graph, 1, 44100, 0.3f, 0.4f, 0.5f, &delay) == AMPCORE_OK);
    REQUIRE(ampcore_graph_connect(graph, input, delay) == AMPCORE_OK);
    REQUIRE(ampcore_graph_connect_to_output(graph, delay) == AMPCORE_OK);
    REQUIRE(ampcore_preset_save(graph, path.c_str()) == AMPCORE_OK);

    REQUIRE(ampcore_preset_load(graph, path.c_str(), 0) == AMPCORE_ERROR_INVALID_ARG);
    REQUIRE(ampcore_preset_load(graph, path.c_str(), 44100) == AMPCORE_OK);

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
    REQUIRE(ampcore_preset_load(graph, path.c_str(), 44100) == AMPCORE_ERROR_QUEUE_FULL);

    // with no engine running, a read applies the queue
    REQUIRE(ampcore_graph_read(graph, nullptr, 0) == AMPCORE_OK);
    REQUIRE(ampcore_graph_collect(graph) == input);
    REQUIRE(ampcore_preset_load(graph, path.c_str(), 44100) == AMPCORE_OK);

    ampcore_node_destroy(input);
    while (ampcore_graph_get_node_count(graph) > 0)
        ampcore_node_destroy(ampcore_graph_get_node(graph, 0, nullptr));
    ampcore_graph_destroy(graph);
}

TEST_CASE("c api refuses channel counts and sample rates that can't work", "[capi]")
{
    AmpcoreNode graph = nullptr, node = nullptr;
    REQUIRE(ampcore_graph_create(300, &graph) == AMPCORE_ERROR_INIT_FAILED);
    REQUIRE(ampcore_graph_create(2, &graph) == AMPCORE_OK);
    REQUIRE(ampcore_gain_create(graph, 258, 1.0f, &node) == AMPCORE_ERROR_INIT_FAILED);
    REQUIRE(ampcore_audio_input_create(graph, 258, &node) == AMPCORE_ERROR_INIT_FAILED);
    REQUIRE(ampcore_biquad_create(graph, 2, 0, 0, 1000.0f, 0.7f, 0.0f, &node) == AMPCORE_ERROR_INIT_FAILED);
    REQUIRE(ampcore_tone_stack_create(graph, 2, 0, &node) == AMPCORE_ERROR_INIT_FAILED);
    REQUIRE(ampcore_compressor_create(graph, 2, 0, &node) == AMPCORE_ERROR_INIT_FAILED);
    REQUIRE(ampcore_noise_gate_create(graph, 2, 0, &node) == AMPCORE_ERROR_INIT_FAILED);
    ampcore_graph_destroy(graph);
}

TEST_CASE("every typed setter changes its own parameter only", "[capi]")
{
    AmpcoreNode g = nullptr, fuzz, delay, gain, biquad, gate, comp, reverb, tone, cab;
    REQUIRE(ampcore_graph_create(1, &g) == AMPCORE_OK);
    REQUIRE(ampcore_fuzz_create(g, 1, 10.0f, 0.3f, &fuzz) == AMPCORE_OK);
    REQUIRE(ampcore_delay_create(g, 1, 44100, 0.5f, 0.4f, 0.5f, &delay) == AMPCORE_OK);
    REQUIRE(ampcore_gain_create(g, 1, 1.0f, &gain) == AMPCORE_OK);
    REQUIRE(ampcore_biquad_create(g, 1, 44100, 0, 1000.0f, 0.707f, 0.0f, &biquad) == AMPCORE_OK);
    REQUIRE(ampcore_noise_gate_create(g, 1, 44100, &gate) == AMPCORE_OK);
    REQUIRE(ampcore_compressor_create(g, 1, 44100, &comp) == AMPCORE_OK);
    REQUIRE(ampcore_reverb_create(g, 1, &reverb) == AMPCORE_OK);
    REQUIRE(ampcore_tone_stack_create(g, 1, 44100, &tone) == AMPCORE_OK);
    REQUIRE(ampcore_cabinet_create(g, 1, &cab) == AMPCORE_OK);

    struct Case { AmpcoreNode node; const char* parameter; std::function<AmpcoreResult(float)> set; float value; };
    const std::vector<Case> cases = {
        {fuzz, "gain", [&](float v) { return ampcore_fuzz_set_gain(fuzz, v); }, 20.0f},
        {fuzz, "threshold", [&](float v) { return ampcore_fuzz_set_threshold(fuzz, v); }, 0.9f},
        {delay, "feedback", [&](float v) { return ampcore_delay_set_feedback(delay, v); }, 0.1f},
        {delay, "mix", [&](float v) { return ampcore_delay_set_mix(delay, v); }, 0.2f},
        {delay, "time", [&](float v) { return ampcore_delay_set_time(delay, v); }, 0.3f},
        {gain, "gain", [&](float v) { return ampcore_gain_set_gain(gain, v); }, 2.0f},
        {biquad, "freq", [&](float v) { return ampcore_biquad_set_freq(biquad, v); }, 500.0f},
        {biquad, "q", [&](float v) { return ampcore_biquad_set_q(biquad, v); }, 2.0f},
        {biquad, "dbGain", [&](float v) { return ampcore_biquad_set_db_gain(biquad, v); }, 3.0f},
        {biquad, "mode", [&](float v) { return ampcore_biquad_set_mode(biquad, static_cast<int>(v)); }, 4.0f},
        {gate, "threshold", [&](float v) { return ampcore_noise_gate_set_threshold(gate, v); }, -55.0f},
        {gate, "attack", [&](float v) { return ampcore_noise_gate_set_attack(gate, v); }, 0.02f},
        {gate, "release", [&](float v) { return ampcore_noise_gate_set_release(gate, v); }, 0.3f},
        {comp, "threshold", [&](float v) { return ampcore_compressor_set_threshold(comp, v); }, -33.0f},
        {comp, "ratio", [&](float v) { return ampcore_compressor_set_ratio(comp, v); }, 8.0f},
        {comp, "attack", [&](float v) { return ampcore_compressor_set_attack(comp, v); }, 0.05f},
        {comp, "release", [&](float v) { return ampcore_compressor_set_release(comp, v); }, 0.4f},
        {comp, "makeupGain", [&](float v) { return ampcore_compressor_set_makeup_gain(comp, v); }, 7.0f},
        {reverb, "roomSize", [&](float v) { return ampcore_reverb_set_room_size(reverb, v); }, 0.9f},
        {reverb, "damping", [&](float v) { return ampcore_reverb_set_damping(reverb, v); }, 0.1f},
        {reverb, "mix", [&](float v) { return ampcore_reverb_set_mix(reverb, v); }, 0.7f},
        {tone, "bass", [&](float v) { return ampcore_tone_stack_set_bass(tone, v); }, 1.0f},
        {tone, "mid", [&](float v) { return ampcore_tone_stack_set_mid(tone, v); }, 2.0f},
        {tone, "treble", [&](float v) { return ampcore_tone_stack_set_treble(tone, v); }, 3.0f},
        {cab, "mix", [&](float v) { return ampcore_cabinet_set_mix(cab, v); }, 0.25f},
    };
    for (const Case& c : cases)
    {
        INFO(c.parameter << " = " << c.value);
        int count = ampcore_node_get_parameter_count(c.node);
        std::vector<float> want;
        bool found = false;
        for (int i = 0; i < count; ++i)
        {
            AmpcoreParameterInfo info;
            REQUIRE(ampcore_node_get_parameter_info(c.node, i, &info) == AMPCORE_OK);
            bool mine = std::string(info.name) == c.parameter;
            found = found || mine;
            want.push_back(mine ? c.value : ampcore_node_get_parameter_value(c.node, i));
        }
        REQUIRE(found);
        REQUIRE(c.set(c.value) == AMPCORE_OK);
        for (int i = 0; i < count; ++i) REQUIRE(ampcore_node_get_parameter_value(c.node, i) == want[i]);
    }

    // the generic setter clamps
    REQUIRE(ampcore_node_set_parameter_value(fuzz, 0, 1e9f) == AMPCORE_OK);
    REQUIRE(ampcore_node_get_parameter_value(fuzz, 0) == 100.0f);
    REQUIRE(ampcore_node_set_parameter_value(fuzz, 0, std::nanf("")) == AMPCORE_ERROR_INVALID_ARG);

    for (AmpcoreNode n : {fuzz, delay, gain, biquad, gate, comp, reverb, tone, cab}) ampcore_node_destroy(n);
    ampcore_graph_destroy(g);
}

TEST_CASE("c api renders offline", "[capi]")
{
    AmpcoreNode graph = nullptr, file = nullptr, gain = nullptr;
    REQUIRE(ampcore_graph_create(2, &graph) == AMPCORE_OK);
    std::vector<float> out(2 * 64, 9.0f);
    REQUIRE(ampcore_graph_read(graph, out.data(), 64) == AMPCORE_OK);
    REQUIRE(out == std::vector<float>(2 * 64, 0.0f)); // nothing connected
    REQUIRE(ampcore_graph_read(graph, nullptr, 64) == AMPCORE_ERROR_NULL_ARG);

    auto path = writeWav("dc.wav", std::vector<int16_t>(100, 8192));
    REQUIRE(ampcore_file_input_create(graph, path.c_str(), 2, 44100, &file) == AMPCORE_OK);
    REQUIRE(ampcore_gain_create(graph, 2, 2.0f, &gain) == AMPCORE_OK);
    REQUIRE(ampcore_graph_post_connect(graph, file, gain) == AMPCORE_OK);
    REQUIRE(ampcore_graph_post_connect_to_output(graph, gain) == AMPCORE_OK);
    REQUIRE(ampcore_graph_read(graph, out.data(), 64) == AMPCORE_OK);
    REQUIRE(out == std::vector<float>(2 * 64, 0.5f));

    ampcore_node_destroy(file);
    ampcore_node_destroy(gain);
    ampcore_graph_destroy(graph);
}
