#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

import node_base;
import processor_graph;
import source_node;
import effect_node;
import delay;
import meter_node;
import primitives;
import tone_stack;

namespace {

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

class Constant : public SourceNode
{
public:
    Constant(ProcessorGraph& graph, unsigned channels, float value)
        : SourceNode(graph, channels), channels_(channels), value_(value) {}

    void process(float* out, const float*, unsigned frames) override
    {
        std::fill(out, out + frames * channels_, value_);
    }

private:
    unsigned channels_;
    float value_;
};

class CallCounter : public EffectNode
{
public:
    CallCounter(ProcessorGraph& graph) : EffectNode(graph, 1) {}

    void process(float* out, const float* in, unsigned frames) override
    {
        ++calls;
        std::copy(in, in + frames, out);
    }

    int calls = 0;
};

std::vector<float> impulseResponse(NodeBase& node, int frames)
{
    std::vector<float> in(frames, 0.0f), out(frames);
    in[0] = 1.0f;
    node.process(out.data(), in.data(), frames);
    return out;
}

bool allFinite(const std::vector<float>& v)
{
    return std::all_of(v.begin(), v.end(), [](float x) { return std::isfinite(x); });
}

float peak(const std::vector<float>& v, std::size_t from)
{
    float p = 0.0f;
    for (std::size_t i = from; i < v.size(); ++i) p = std::max(p, std::fabs(v[i]));
    return p;
}

} // namespace

// ── graph ───────────────────────────────────────────────────────────────────

TEST_CASE("a 512-frame block runs each effect once", "[graph]")
{
    ProcessorGraph graph(1);
    Constant src(graph, 1, 1.0f);
    CallCounter fx(graph);
    graph.connect(&src, &fx);
    graph.connectToOutput(&fx);

    std::vector<float> out(512);
    graph.read(out.data(), 512);
    REQUIRE(fx.calls == 1);
}

#if defined(__SSE2__) || defined(__aarch64__)
TEST_CASE("read flushes denormals and restores the caller's mode", "[graph]")
{
    ProcessorGraph graph(1);
    Constant src(graph, 1, 1e-20f);
    Gain gain(graph, 1, 1e-20f);
    graph.connect(&src, &gain);
    graph.connectToOutput(&gain);

    std::vector<float> out(64, 1.0f);
    graph.read(out.data(), 64);
    REQUIRE(peak(out, 0) == 0.0f);

    volatile float tiny = 1e-20f;
    volatile float product = tiny * tiny;
    REQUIRE(product != 0.0f);
}
#endif

// ── delay ───────────────────────────────────────────────────────────────────

TEST_CASE("Delay echoes after its delay time, per channel", "[delay]")
{
    ProcessorGraph graph(2);
    Delay delay(graph, 2, 1000, 0.01f, 0.0f, 1.0f);

    std::vector<float> in(40, 0.0f), out(40);
    in[0] = 1.0f;
    in[1] = 2.0f;
    delay.process(out.data(), in.data(), 20);
    for (int i = 0; i < 40; ++i)
        REQUIRE(out[i] == (i == 20 ? 1.0f : i == 21 ? 2.0f : 0.0f));
}

TEST_CASE("Delay time can be changed and is kept in range", "[delay]")
{
    ProcessorGraph graph(1);
    Delay delay(graph, 1, 1000, 0.01f, 0.0f, 1.0f);

    delay.setTime(0.005f);
    REQUIRE(impulseResponse(delay, 20)[5] == 1.0f);

    for (float bad : {0.0f, -1.0f, kNaN})
    {
        delay.setTime(bad);
        REQUIRE(impulseResponse(delay, 3000)[1] == 1.0f);
    }
    delay.setTime(1e9f);
    REQUIRE(impulseResponse(delay, 2001)[2000] == 1.0f); // the 2 s maximum
}

TEST_CASE("Delay accepts zero and rejects unusable times", "[delay]")
{
    ProcessorGraph graph(1);
    Delay zero(graph, 1, 44100, 0.0f, 0.0f, 1.0f);
    REQUIRE(impulseResponse(zero, 4)[1] == 1.0f);

    REQUIRE_THROWS(Delay(graph, 1, 44100, -0.5f));
    REQUIRE_THROWS(Delay(graph, 1, 44100, kNaN));
    REQUIRE_THROWS(Delay(graph, 1, 44100, 1e9f));
    REQUIRE_THROWS(Delay(graph, 1, 0, 0.5f));
}

// ── meter and tails ─────────────────────────────────────────────────────────

TEST_CASE("Meter covers the whole window and any channel count", "[meter]")
{
    ProcessorGraph graph(16);
    MeterNode meter(graph, 16);

    std::vector<float> loud(480 * 16, 0.0f), quiet(1024 * 16, 0.0f), out(1024 * 16);
    for (int ch = 0; ch < 16; ++ch) loud[ch] = static_cast<float>(ch + 1);
    meter.process(out.data(), loud.data(), 480);
    meter.process(out.data(), quiet.data(), 1024);
    for (int ch = 0; ch < 16; ++ch) REQUIRE(meter.getPeak(ch) == static_cast<float>(ch + 1));
    REQUIRE(meter.getPeak(16) == 0.0f);

    meter.process(out.data(), quiet.data(), 1024);
    REQUIRE(meter.getPeak(15) == 0.0f);
}

TEST_CASE("Meter RMS of a constant is that constant", "[meter]")
{
    ProcessorGraph graph(1);
    MeterNode meter(graph, 1);
    std::vector<float> in(2048, 0.5f), out(2048);
    meter.process(out.data(), in.data(), 2048);
    REQUIRE(meter.getRMS(0) == Catch::Approx(0.5f));
}

TEST_CASE("effects keep running when their input is disconnected", "[graph]")
{
    ProcessorGraph graph(1);
    Constant src(graph, 1, 1.0f);
    Delay delay(graph, 1, 1000, 0.1f, 0.0f, 1.0f);
    MeterNode meter(graph, 1);
    graph.connect(&src, &delay);
    graph.connect(&delay, &meter);
    graph.connectToOutput(&meter);

    std::vector<float> out(2048);
    graph.read(out.data(), 2048);
    REQUIRE(meter.getPeak(0) == 1.0f);

    REQUIRE(graph.postDisconnect(&src));
    graph.read(out.data(), 2048);
    REQUIRE(out[99] == 1.0f); // the tail
    REQUIRE(out[100] == 0.0f);
    graph.read(out.data(), 2048);
    REQUIRE(meter.getPeak(0) == 0.0f);
}

// ── filters ─────────────────────────────────────────────────────────────────

TEST_CASE("Biquad stays finite for any parameter value and recovers", "[biquad]")
{
    ProcessorGraph graph(1);
    constexpr float inf = std::numeric_limits<float>::infinity();

    for (int mode = 0; mode < 7; ++mode)
        for (float freq : {-5.0f, 0.0f, 20000.0f, 1e9f, inf, kNaN})
            for (float q : {-1.0f, 0.0f, 0.707f, inf, kNaN})
                for (float db : {-1000.0f, 0.0f, 1000.0f, kNaN})
                {
                    Biquad bq(graph, 1, 32000, static_cast<Biquad::Mode>(mode), freq, q, db);
                    REQUIRE(allFinite(impulseResponse(bq, 2048)));
                }

    Biquad bq(graph, 1, 32000, Biquad::Mode::LowPass, 20000.0f);
    REQUIRE(peak(impulseResponse(bq, 4096), 0) < 10.0f);
    bq.setParameterValue(3, 99.0f);
    REQUIRE(allFinite(impulseResponse(bq, 64)));
}

TEST_CASE("a NaN sample does not stick in a filter", "[biquad]")
{
    ProcessorGraph graph(1);
    Biquad bq(graph, 1, 44100);
    ToneStack tone(graph, 1, 44100);
    for (NodeBase* node : {static_cast<NodeBase*>(&bq), static_cast<NodeBase*>(&tone)})
    {
        float in[4] = {0.0f, kNaN, 0.0f, 0.0f}, out[4];
        node->process(out, in, 4);
        REQUIRE(allFinite(impulseResponse(*node, 64)));
    }
}

TEST_CASE("shelf filters decay for every q in range", "[biquad]")
{
    ProcessorGraph graph(1);
    for (auto mode : {Biquad::Mode::LowShelf, Biquad::Mode::HighShelf})
        for (float q : {0.5f, 1.0f, 4.0f, 10.0f, 20.0f})
            for (float db : {-24.0f, -12.0f, 12.0f, 24.0f})
            {
                Biquad bq(graph, 1, 48000, mode, 1000.0f, q, db);
                REQUIRE(peak(impulseResponse(bq, 48000), 47000) < 1e-4f);
            }
}
