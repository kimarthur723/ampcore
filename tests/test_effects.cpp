// Does each effect do what its name says? Measured against the textbook result.
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <algorithm>
#include <cmath>
#include <complex>
#include <limits>
#include <memory>
#include <vector>

import node_base;
import processor_graph;
import compressor;
import delay;
import noise_gate;
import primitives;
import reverb;
import tone_stack;

namespace {

constexpr double kPi = 3.14159265358979323846;

// in blocks of 512, like the engine
std::vector<float> run(NodeBase& node, const std::vector<float>& in, unsigned channels = 1)
{
    std::vector<float> out(in.size());
    std::size_t frames = in.size() / channels;
    for (std::size_t pos = 0; pos < frames; pos += 512)
        node.process(&out[pos * channels], &in[pos * channels],
                     static_cast<unsigned>(std::min<std::size_t>(512, frames - pos)));
    return out;
}

std::vector<float> sine(double freq, double rate, std::size_t frames, float level = 1.0f)
{
    std::vector<float> v(frames);
    for (std::size_t i = 0; i < frames; ++i)
        v[i] = level * static_cast<float>(std::sin(2.0 * kPi * freq * i / rate));
    return v;
}

double rms(const std::vector<float>& v, std::size_t from, std::size_t to)
{
    double sum = 0.0;
    for (std::size_t i = from; i < to; ++i) sum += static_cast<double>(v[i]) * v[i];
    return std::sqrt(sum / static_cast<double>(to - from));
}

double db(double ratio) { return 20.0 * std::log10(std::max(ratio, 1e-12)); }

// steady-state gain in dB for a sine, over the last quarter
double gainAt(NodeBase& node, double freq, double rate, float level = 1.0f)
{
    auto in = sine(freq, rate, static_cast<std::size_t>(rate * 2), level);
    auto out = run(node, in);
    std::size_t from = in.size() * 3 / 4;
    return db(rms(out, from, in.size()) / rms(in, from, in.size()));
}

} // namespace

// ── compressor ──────────────────────────────────────────────────────────────

TEST_CASE("Compressor follows its static curve", "[compressor]")
{
    for (double rate : {44100.0, 48000.0, 96000.0})
        for (double freq : {110.0, 1000.0})
            for (auto [attack, release] : {std::pair{0.01f, 0.1f}, {0.1f, 0.05f}, {0.0001f, 0.1f}})
            {
                ProcessorGraph graph(1);
                Compressor comp(graph, 1, static_cast<unsigned>(rate), -20.0f, 4.0f, attack, release);
                INFO("rate " << rate << " freq " << freq << " attack " << attack);
                REQUIRE(gainAt(comp, freq, rate) == Catch::Approx(-15.0).margin(0.6));
            }

    ProcessorGraph graph(1);
    Compressor comp(graph, 1, 48000, -20.0f, 4.0f, 0.01f, 0.1f, 6.0f);
    REQUIRE(gainAt(comp, 1000.0, 48000.0, 0.05f) == Catch::Approx(6.0).margin(0.05)); // below threshold
}

TEST_CASE("Compressor attacks as fast after silence as after a quiet passage", "[compressor]")
{
    auto reachedAfter = [](float before) {
        ProcessorGraph graph(1);
        Compressor comp(graph, 1, 48000, -20.0f, 4.0f, 0.01f, 0.1f);
        std::vector<float> in(48000, before);
        std::fill(in.begin() + 24000, in.end(), 1.0f);
        auto out = run(comp, in);
        for (std::size_t i = 24000; i < out.size(); ++i)
            if (db(out[i]) < -15.0 * 0.632) return (i - 24000) / 48.0;
        return 1e9;
    };
    REQUIRE(reachedAfter(0.0f) == Catch::Approx(10.0).margin(1.0)); // ms, one time constant
    REQUIRE(reachedAfter(0.01f) == Catch::Approx(10.0).margin(1.0));
}

TEST_CASE("Compressor releases in its release time, whatever the attack", "[compressor]")
{
    for (float attack : {0.001f, 0.1f, 0.3f})
        for (float release : {0.05f, 0.2f})
        {
            ProcessorGraph graph(1);
            Compressor comp(graph, 1, 48000, -20.0f, 4.0f, attack, release);
            std::vector<float> in(48000 * 4, 0.01f);
            std::fill(in.begin(), in.begin() + 96000, 1.0f);
            auto out = run(comp, in);
            double start = -db(out[95999]), ms = 0.0;
            for (std::size_t i = 96000; i < out.size() && -db(out[i] / 0.01) > start * 0.368; ++i) ms += 1 / 48.0;
            INFO("attack " << attack << " release " << release);
            REQUIRE(ms == Catch::Approx(release * 1000.0).margin(8.0)); // up to 6 ms of hold
        }
}

TEST_CASE("Compressor hardly reacts to a click shorter than its attack", "[compressor]")
{
    ProcessorGraph graph(1);
    Compressor comp(graph, 1, 48000, -20.0f, 4.0f, 0.05f, 0.1f);
    std::vector<float> in(9600, 0.01f);
    in[4800] = 1.0f;
    auto out = run(comp, in);
    double worst = 0.0;
    for (std::size_t i = 4801; i < out.size(); ++i) worst = std::min(worst, db(out[i] / 0.01));
    REQUIRE(worst > -2.0);
}

// ── gate ────────────────────────────────────────────────────────────────────

TEST_CASE("NoiseGate mutes below its threshold and passes above", "[noise_gate]")
{
    ProcessorGraph graph(1);
    NoiseGate quiet(graph, 1, 48000, -40.0f), loud(graph, 1, 48000, -40.0f);
    REQUIRE(gainAt(quiet, 1000.0, 48000.0, 0.003f) < -60.0); // -50 dB
    REQUIRE(gainAt(loud, 1000.0, 48000.0, 0.03f) == Catch::Approx(0.0).margin(0.1)); // -30 dB
}

TEST_CASE("dynamics keep the stereo balance", "[compressor][noise_gate]")
{
    ProcessorGraph graph(2);
    Compressor comp(graph, 2, 48000);
    NoiseGate gate(graph, 2, 48000, -40.0f);

    auto tone = sine(1000.0, 48000.0, 48000);
    for (auto [node, left, right] : {std::tuple<NodeBase*, float, float>{&comp, 1.0f, 0.1f},
                                     {&gate, 0.02f, 0.005f}}) // the right one alone is below -40 dB
    {
        std::vector<float> in(tone.size() * 2);
        for (std::size_t i = 0; i < tone.size(); ++i)
        {
            in[i * 2] = tone[i] * left;
            in[i * 2 + 1] = tone[i] * right;
        }
        auto out = run(*node, in, 2);
        for (std::size_t i = out.size() - 2000; i < out.size(); i += 2)
            REQUIRE(out[i + 1] == Catch::Approx(out[i] * right / left).margin(1e-6));
        REQUIRE(rms(out, out.size() - 2000, out.size()) > 0.001);
    }
}

// ── filters ─────────────────────────────────────────────────────────────────

TEST_CASE("Biquad matches the cookbook response, also far down at 96 kHz", "[biquad]")
{
    const double rate = 96000.0, f0 = 40.0, q = 0.707;
    auto lowPass = [&](double f) {
        double w = 2 * kPi * f0 / rate, alpha = std::sin(w) / (2 * q), c = std::cos(w);
        std::complex<double> z = std::polar(1.0, -2 * kPi * f / rate);
        return std::pair{(1 - c) / 2 * (1.0 + z) * (1.0 + z) / (1 + alpha - 2 * c * z + (1 - alpha) * z * z),
                         (1 + c) / 2 * (1.0 - z) * (1.0 - z) / (1 + alpha - 2 * c * z + (1 - alpha) * z * z)};
    };
    for (double f : {10.0, 40.0, 200.0})
    {
        ProcessorGraph graph(1);
        Biquad low(graph, 1, 96000, Biquad::Mode::LowPass, 40.0f, 0.707f);
        Biquad high(graph, 1, 96000, Biquad::Mode::HighPass, 40.0f, 0.707f);
        auto [wantLow, wantHigh] = lowPass(f);
        INFO("at " << f << " Hz");
        REQUIRE(gainAt(low, f, rate) == Catch::Approx(db(std::abs(wantLow))).margin(0.1));
        REQUIRE(gainAt(high, f, rate) == Catch::Approx(db(std::abs(wantHigh))).margin(0.1));
    }
}

TEST_CASE("ToneStack knobs move their own band", "[tone_stack]")
{
    auto response = [](float bass, float mid, float treble) {
        std::vector<double> r;
        for (double f : {40.0, 800.0, 15000.0})
        {
            ProcessorGraph graph(1);
            ToneStack tone(graph, 1, 48000, bass, mid, treble);
            r.push_back(gainAt(tone, f, 48000.0, 0.1f));
        }
        return r;
    };
    for (double g : response(5, 5, 5)) REQUIRE(g == Catch::Approx(0.0).margin(0.01));
    REQUIRE(response(8, 5, 5)[0] == Catch::Approx(9.0).margin(0.5));
    REQUIRE(response(5, 8, 5)[1] == Catch::Approx(9.0).margin(0.5));
    REQUIRE(response(5, 5, 8)[2] == Catch::Approx(9.0).margin(0.5));
    REQUIRE(std::fabs(response(8, 5, 5)[2]) < 0.5);
    REQUIRE(std::fabs(response(5, 5, 8)[0]) < 0.5);
}

// ── reverb ──────────────────────────────────────────────────────────────────

namespace {

// level of the tail 0.5 s after an impulse, relative to 0.1 s after it
double tailDrop(unsigned rate, float room, float damping)
{
    ProcessorGraph graph(1);
    Reverb reverb(graph, 1, rate, room, damping, 1.0f);
    std::vector<float> in(rate, 0.0f);
    in[0] = 1.0f;
    auto out = run(reverb, in);
    std::size_t tenth = rate / 10;
    return db(rms(out, 5 * tenth, 6 * tenth) / rms(out, tenth, 2 * tenth));
}

} // namespace

TEST_CASE("Reverb decays, longer in a bigger room, at any damping", "[reverb]")
{
    for (float damping : {0.0f, 0.5f, 1.0f})
    {
        double small = tailDrop(44100, 0.0f, damping), big = tailDrop(44100, 1.0f, damping);
        INFO("damping " << damping << ": " << small << " / " << big);
        REQUIRE(big < 0.0);
        REQUIRE(small < big - 10.0);
    }
    REQUIRE(tailDrop(44100, 0.5f, 1.0f) < tailDrop(44100, 0.5f, 0.0f));
}

TEST_CASE("Reverb sounds alike at any sample rate", "[reverb]")
{
    double want = tailDrop(44100, 0.5f, 0.5f);
    REQUIRE(tailDrop(48000, 0.5f, 0.5f) == Catch::Approx(want).margin(2.0));
    REQUIRE(tailDrop(96000, 0.5f, 0.5f) == Catch::Approx(want).margin(2.0));
}

TEST_CASE("Reverb is about as loud wet as dry", "[reverb]")
{
    ProcessorGraph graph(1);
    Reverb reverb(graph, 1, 44100, 0.5f, 0.5f, 1.0f);
    std::vector<float> in(44100 * 3);
    unsigned seed = 1;
    for (float& v : in) v = 0.2f * (static_cast<float>((seed = seed * 1103515245u + 12345u) >> 16 & 0x7fff) / 16384.0f - 1.0f);
    auto out = run(reverb, in);
    REQUIRE(db(rms(out, 88200, in.size()) / rms(in, 88200, in.size())) == Catch::Approx(0.0).margin(4.0));
}

// ── all of them ─────────────────────────────────────────────────────────────

TEST_CASE("one bad sample does not break an effect for good", "[nodes]")
{
    for (float bad : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()})
    {
        ProcessorGraph graph(1);
        std::vector<std::unique_ptr<NodeBase>> hit, clean;
        for (auto* list : {&hit, &clean})
        {
            list->push_back(std::make_unique<Compressor>(graph, 1, 48000));
            list->push_back(std::make_unique<NoiseGate>(graph, 1, 48000));
            list->push_back(std::make_unique<Reverb>(graph, 1, 48000));
            list->push_back(std::make_unique<Delay>(graph, 1, 48000, 0.01f));
            list->push_back(std::make_unique<Biquad>(graph, 1, 48000));
            list->push_back(std::make_unique<ToneStack>(graph, 1, 48000, 7.0f));
        }
        auto good = sine(440.0, 48000.0, 96000, 0.5f), broken = good;
        broken[100] = bad;
        for (std::size_t n = 0; n < hit.size(); ++n)
        {
            auto a = run(*hit[n], broken), b = run(*clean[n], good);
            INFO("effect " << n);
            REQUIRE(rms(a, 91200, 96000) == Catch::Approx(rms(b, 91200, 96000)).epsilon(0.02));
        }
    }
}

TEST_CASE("Delay and Reverb stay bounded for any parameter value", "[nodes]")
{
    std::vector<float> in(44100 * 5, 0.1f);
    for (float v : {-1.0f, 1.0f, 2.0f, 1e9f, std::numeric_limits<float>::quiet_NaN()})
    {
        ProcessorGraph graph(1);
        Delay delay(graph, 1, 44100, 0.01f, v, 0.5f);
        Reverb reverb(graph, 1, 44100, v, v, 0.5f);
        for (NodeBase* node : {static_cast<NodeBase*>(&delay), static_cast<NodeBase*>(&reverb)})
            for (float y : run(*node, in))
                if (!(std::fabs(y) < 20.0f)) FAIL("value " << v << " gives " << y);
    }
}

TEST_CASE("moving a slider makes no steps in the sound", "[nodes]")
{
    ProcessorGraph graph(1);
    Gain gain(graph, 1, 1.0f);
    Delay delay(graph, 1, 48000, 0.1f, 0.0f, 1.0f);

    auto in = sine(100.0, 48000.0, 512 * 60, 0.5f);
    float inputStep = 0.0f;
    for (std::size_t i = 1; i < in.size(); ++i) inputStep = std::max(inputStep, std::fabs(in[i] - in[i - 1]));

    for (NodeBase* node : {static_cast<NodeBase*>(&gain), static_cast<NodeBase*>(&delay)})
    {
        std::vector<float> out(in.size());
        for (int block = 0; block < 60; ++block)
        {
            if (block >= 30 && block < 50)
            {
                gain.setGain(1.0f + 0.05f * static_cast<float>(block - 29));
                delay.setTime(0.1f + 0.0005f * static_cast<float>(block - 29));
            }
            node->process(&out[block * 512], &in[block * 512], 512);
        }
        float step = 0.0f;
        for (std::size_t i = 512 * 25; i < out.size(); ++i) step = std::max(step, std::fabs(out[i] - out[i - 1]));
        REQUIRE(step < inputStep * 2.5f); // the gain ends at 2
    }
}

TEST_CASE("a value set before playback applies from the first sample", "[nodes]")
{
    ProcessorGraph graph(1);
    Gain gain(graph, 1, 1.0f);
    gain.setGain(3.0f);
    REQUIRE(run(gain, {1.0f, 1.0f}) == std::vector<float>{3.0f, 3.0f});
}

TEST_CASE("nodes reject impossible channel counts and sample rates", "[nodes]")
{
    ProcessorGraph graph(1);
    REQUIRE_THROWS(ProcessorGraph(0));
    REQUIRE_THROWS(ProcessorGraph(257));
    for (unsigned channels : {0u, 255u, 257u}) REQUIRE_THROWS(Gain(graph, channels));
    REQUIRE_THROWS(Biquad(graph, 1, 0));
    REQUIRE_THROWS(ToneStack(graph, 1, 0));
    REQUIRE_THROWS(Compressor(graph, 1, 0));
    REQUIRE_THROWS(NoiseGate(graph, 1, 0));
    REQUIRE_THROWS(Reverb(graph, 1, 0));
}
