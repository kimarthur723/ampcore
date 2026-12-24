module;
#include "miniaudio.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

export module primitives;

import node_base;
import ramp;
import processor_graph;
import effect_node;

// ── Gain ──────────────────────────────────────────────────────────────────────

export class Gain : public EffectNode
{
public:
    Gain(ProcessorGraph& graph, ma_uint32 channels, float gain = 1.0f)
        : EffectNode(graph, channels), channels_(channels), gain_(gain)
    {}

    void setGain(float gain) { gain_.store(gain, std::memory_order_relaxed); }

    void process(float* pOutput, const float* pInput, ma_uint32 frameCount) override
    {
        ramp_.begin(gain_.load(std::memory_order_relaxed), frameCount);
        for (ma_uint32 f = 0; f < frameCount; ++f)
        {
            float g = ramp_.next();
            for (ma_uint32 ch = 0; ch < channels_; ++ch)
                pOutput[f * channels_ + ch] = pInput[f * channels_ + ch] * g;
        }
    }

    int getParameterCount() const override { return 1; }
    ParameterInfo getParameterInfo(int index) const override
    {
        switch (index) {
            case 0: return {"gain", 0.0f, 10.0f, 1.0f, "x"};
            default: return {"", 0, 0, 0, ""};
        }
    }
    float getParameterValue(int index) const override
    {
        switch (index) {
            case 0: return gain_.load(std::memory_order_relaxed);
            default: return 0.0f;
        }
    }
    void setParameterValue(int index, float value) override
    {
        switch (index) {
            case 0: gain_.store(value, std::memory_order_relaxed); break;
            default: break;
        }
    }

private:
    ma_uint32          channels_;
    std::atomic<float> gain_;
    Ramp               ramp_;
};

// ── Biquad ────────────────────────────────────────────────────────────────────
//
// Direct Form I two-pole two-zero filter.
// Coefficients derived from the RBJ Audio EQ Cookbook.
//
// Parameters are set from the GUI thread via atomics. The dirty_ flag signals
// the audio thread to recompute coefficients once at the top of the next
// process() call — no lock needed because only the audio thread writes the
// coefficient fields.

export class Biquad : public EffectNode
{
public:
    enum class Mode { LowPass, HighPass, BandPass, Notch, Peak, LowShelf, HighShelf };

    Biquad(ProcessorGraph& graph, ma_uint32 channels, ma_uint32 sampleRate,
           Mode mode = Mode::LowPass, float freq = 1000.0f,
           float q = 0.707f, float dbGain = 0.0f)
        : EffectNode(graph, channels)
        , channels_(channels)
        , sampleRate_(sampleRate)
        , mode_(static_cast<int>(mode))
        , freq_(freq), q_(q), dbGain_(dbGain)
        , dirty_(true)
        , state_(static_cast<std::size_t>(channels) * 4, 0.0)
    {
        requireValidSampleRate(sampleRate);
    }

    void setFreq(float freq) {
        freq_.store(freq, std::memory_order_relaxed);
        dirty_.store(true, std::memory_order_release);
    }
    void setQ(float q) {
        q_.store(q, std::memory_order_relaxed);
        dirty_.store(true, std::memory_order_release);
    }
    void setDbGain(float db) {
        dbGain_.store(db, std::memory_order_relaxed);
        dirty_.store(true, std::memory_order_release);
    }
    void setMode(Mode mode) {
        mode_.store(static_cast<int>(mode), std::memory_order_relaxed);
        dirty_.store(true, std::memory_order_release);
    }

    void process(float* pOutput, const float* pInput, ma_uint32 frameCount) override;

    int getParameterCount() const override { return 4; }
    ParameterInfo getParameterInfo(int index) const override
    {
        switch (index) {
            case 0: return {"freq", 20.0f, 20000.0f, 1000.0f, "Hz"};
            case 1: return {"q", 0.1f, 20.0f, 0.707f, ""};
            case 2: return {"dbGain", -24.0f, 24.0f, 0.0f, "dB"};
            case 3: return {"mode", 0.0f, 6.0f, 0.0f, ""};
            default: return {"", 0, 0, 0, ""};
        }
    }
    float getParameterValue(int index) const override
    {
        switch (index) {
            case 0: return freq_.load(std::memory_order_relaxed);
            case 1: return q_.load(std::memory_order_relaxed);
            case 2: return dbGain_.load(std::memory_order_relaxed);
            case 3: return static_cast<float>(mode_.load(std::memory_order_relaxed));
            default: return 0.0f;
        }
    }
    void setParameterValue(int index, float value) override
    {
        switch (index) {
            case 0: setFreq(value); break;
            case 1: setQ(value); break;
            case 2: setDbGain(value); break;
            case 3: setMode(static_cast<Mode>(value >= 0.0f ? static_cast<int>(std::min(value, 6.0f)) : 0)); break;
            default: break;
        }
    }

private:
    void recalcCoeffs();

    ma_uint32 channels_;
    ma_uint32 sampleRate_;

    std::atomic<int>   mode_;
    std::atomic<float> freq_;
    std::atomic<float> q_;
    std::atomic<float> dbGain_;
    std::atomic<bool>  dirty_;

    // double: at 96 kHz the poles of a low corner sit so close to 1 that float
    // coefficients put the filter in the wrong place
    std::vector<double> state_; // [x1, x2, y1, y2] per channel

    // Written only by audio thread after dirty_ check — no sync needed.
    double b0_ = 1.0, b1_ = 0.0, b2_ = 0.0, a1_ = 0.0, a2_ = 0.0;
};

void Biquad::recalcCoeffs()
{
    constexpr double pi = 3.14159265358979323846;

    float freq   = freq_.load(std::memory_order_relaxed);
    float q      = q_.load(std::memory_order_relaxed);
    float dbGain = dbGain_.load(std::memory_order_relaxed);
    int   mode   = std::clamp(mode_.load(std::memory_order_relaxed), 0, 6);

    // The filter is only stable below Nyquist and for q > 0. Clamp what is used,
    // not what is stored, so parameters and presets keep the value that was set.
    if (!std::isfinite(freq))   freq = 1000.0f;
    if (!std::isfinite(q))      q = 0.707f;
    if (!std::isfinite(dbGain)) dbGain = 0.0f;
    freq   = std::clamp(freq, 10.0f, std::max(10.0f, 0.49f * static_cast<float>(sampleRate_)));
    q      = std::max(q, 0.01f);
    dbGain = std::clamp(dbGain, -120.0f, 120.0f);

    // the shelves use q as a slope, which is only defined up to 1
    float slope = std::min(q, 1.0f);

    double w0    = 2.0 * pi * freq / sampleRate_;
    double cosw0 = std::cos(w0);
    double sinw0 = std::sin(w0);
    double alpha = sinw0 / (2.0 * q);

    double A   = std::pow(10.0, dbGain / 40.0);
    double sqA = std::sqrt(A);

    double b0, b1, b2, a0, a1, a2;

    switch (static_cast<Mode>(mode)) {
        case Mode::LowPass:
            b0 = (1.0 - cosw0) * 0.5;
            b1 =  1.0 - cosw0;
            b2 = (1.0 - cosw0) * 0.5;
            a0 =  1.0 + alpha;
            a1 = -2.0 * cosw0;
            a2 =  1.0 - alpha;
            break;
        case Mode::HighPass:
            b0 =  (1.0 + cosw0) * 0.5;
            b1 = -(1.0 + cosw0);
            b2 =  (1.0 + cosw0) * 0.5;
            a0 =   1.0 + alpha;
            a1 =  -2.0 * cosw0;
            a2 =   1.0 - alpha;
            break;
        case Mode::BandPass:
            b0 =  sinw0 * 0.5;
            b1 =  0.0;
            b2 = -sinw0 * 0.5;
            a0 =  1.0 + alpha;
            a1 = -2.0 * cosw0;
            a2 =  1.0 - alpha;
            break;
        case Mode::Notch:
            b0 =  1.0;
            b1 = -2.0 * cosw0;
            b2 =  1.0;
            a0 =  1.0 + alpha;
            a1 = -2.0 * cosw0;
            a2 =  1.0 - alpha;
            break;
        case Mode::Peak:
            b0 =  1.0 + alpha * A;
            b1 = -2.0 * cosw0;
            b2 =  1.0 - alpha * A;
            a0 =  1.0 + alpha / A;
            a1 = -2.0 * cosw0;
            a2 =  1.0 - alpha / A;
            break;
        case Mode::LowShelf: {
            double alphaS = sinw0 * 0.5 * std::sqrt((A + 1.0 / A) * (1.0 / slope - 1.0) + 2.0);
            b0 =    A * ((A+1) - (A-1)*cosw0 + 2*sqA*alphaS);
            b1 = 2*A * ((A-1) - (A+1)*cosw0);
            b2 =    A * ((A+1) - (A-1)*cosw0 - 2*sqA*alphaS);
            a0 =        ((A+1) + (A-1)*cosw0 + 2*sqA*alphaS);
            a1 =   -2 * ((A-1) + (A+1)*cosw0);
            a2 =        ((A+1) + (A-1)*cosw0 - 2*sqA*alphaS);
            break;
        }
        case Mode::HighShelf: {
            double alphaS = sinw0 * 0.5 * std::sqrt((A + 1.0 / A) * (1.0 / slope - 1.0) + 2.0);
            b0 =    A * ((A+1) + (A-1)*cosw0 + 2*sqA*alphaS);
            b1 = -2*A * ((A-1) + (A+1)*cosw0);
            b2 =    A * ((A+1) + (A-1)*cosw0 - 2*sqA*alphaS);
            a0 =        ((A+1) - (A-1)*cosw0 + 2*sqA*alphaS);
            a1 =    2 * ((A-1) - (A+1)*cosw0);
            a2 =        ((A+1) - (A-1)*cosw0 - 2*sqA*alphaS);
            break;
        }
    }

    b0_ = b0 / a0;
    b1_ = b1 / a0;
    b2_ = b2 / a0;
    a1_ = a1 / a0;
    a2_ = a2 / a0;
}

void Biquad::process(float* pOutput, const float* pInput, ma_uint32 frameCount)
{
    // clear the flag before reading the parameters: a change that lands during
    // the recalculation then triggers another one instead of being lost
    if (dirty_.exchange(false, std::memory_order_acquire))
        recalcCoeffs();

    for (ma_uint32 ch = 0; ch < channels_; ++ch) {
        double x1 = state_[ch * 4 + 0];
        double x2 = state_[ch * 4 + 1];
        double y1 = state_[ch * 4 + 2];
        double y2 = state_[ch * 4 + 3];

        for (ma_uint32 f = 0; f < frameCount; ++f) {
            ma_uint32 i = f * channels_ + ch;
            double x = pInput[i];
            double y = b0_ * x + b1_ * x1 + b2_ * x2 - a1_ * y1 - a2_ * y2;
            pOutput[i] = static_cast<float>(y);
            x2 = x1; x1 = x;
            y2 = y1; y1 = y;
        }

        // a bad input sample must not stick in the feedback path for good
        if (!std::isfinite(static_cast<float>(x1 + x2 + y1 + y2))) x1 = x2 = y1 = y2 = 0.0;

        state_[ch * 4 + 0] = x1;
        state_[ch * 4 + 1] = x2;
        state_[ch * 4 + 2] = y1;
        state_[ch * 4 + 3] = y2;
    }
}
