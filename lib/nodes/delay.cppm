module;
#include "miniaudio.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <vector>

export module delay;

import node_base;
import ramp;
import processor_graph;
import effect_node;

// The buffer holds this much unless the node is created with a longer delay.
inline constexpr float kMaxDelaySeconds = 2.0f;

// At 1 the echoes never decay, and new input piles up on top of them.
inline constexpr float kMaxFeedback = 0.95f;

export class Delay : public EffectNode
{
public:
    // throws std::invalid_argument on a zero sample rate or an unusable delay
    Delay(ProcessorGraph& graph, ma_uint32 channels, ma_uint32 sampleRate,
          float delaySeconds = 0.5f, float feedback = 0.4f, float mix = 0.5f);

    void setFeedback(float feedback) { feedback_.store(feedback, std::memory_order_relaxed); }
    void setMix(float mix) { mix_.store(mix, std::memory_order_relaxed); }
    void setTime(float seconds) { time_.store(seconds, std::memory_order_relaxed); }

    void process(float* pOutput, const float* pInput,
                 ma_uint32 frameCount) override;

    int getParameterCount() const override { return 3; }
    ParameterInfo getParameterInfo(int index) const override
    {
        switch (index) {
            case 0: return {"feedback", 0.0f, kMaxFeedback, 0.4f, ""};
            case 1: return {"mix", 0.0f, 1.0f, 0.5f, ""};
            case 2: return {"time", 0.001f, maxSeconds_, 0.5f, "s"};
            default: return {"", 0, 0, 0, ""};
        }
    }
    float getParameterValue(int index) const override
    {
        switch (index) {
            case 0: return feedback_.load(std::memory_order_relaxed);
            case 1: return mix_.load(std::memory_order_relaxed);
            case 2: return time_.load(std::memory_order_relaxed);
            default: return 0.0f;
        }
    }
    void setParameterValue(int index, float value) override
    {
        switch (index) {
            case 0: feedback_.store(value, std::memory_order_relaxed); break;
            case 1: mix_.store(value, std::memory_order_relaxed); break;
            case 2: time_.store(value, std::memory_order_relaxed); break;
            default: break;
        }
    }

private:
    static ma_uint32 capacityFrames(float maxSeconds, ma_uint32 sampleRate, ma_uint32 channels);
    ma_uint32 delayFrames() const;

    ma_uint32 channels_;
    ma_uint32 sampleRate_;
    float maxSeconds_;
    ma_uint32 capacityFrames_;
    std::vector<float> buffer_; // ring of capacityFrames_ interleaved frames
    ma_uint32 writePos_ = 0;
    std::atomic<float> time_;
    std::atomic<float> feedback_;
    std::atomic<float> mix_;

    ma_uint32 lastDelay_ = 0; // frames, 0 before the first block
    Ramp feedbackRamp_;
    Ramp mixRamp_;
};

ma_uint32 Delay::capacityFrames(float maxSeconds, ma_uint32 sampleRate, ma_uint32 channels)
{
    double frames = std::ceil(static_cast<double>(maxSeconds) * sampleRate);
    // half the range, so positions in the ring can be added without wrapping
    double limit = std::numeric_limits<ma_uint32>::max() / 2;
    if (sampleRate == 0 || !(frames >= 1.0) || !(frames * channels <= limit))
        throw std::invalid_argument("Delay: unusable delay time or sample rate");
    return static_cast<ma_uint32>(frames);
}

Delay::Delay(ProcessorGraph& graph, ma_uint32 channels, ma_uint32 sampleRate,
             float delaySeconds, float feedback, float mix)
    : EffectNode(graph, channels)
    , channels_(channels)
    , sampleRate_(sampleRate)
    , maxSeconds_(std::max(kMaxDelaySeconds, delaySeconds))
    , capacityFrames_(capacityFrames(maxSeconds_, sampleRate, channels))
    , buffer_(static_cast<std::size_t>(capacityFrames_) * channels, 0.0f)
    , time_(delaySeconds)
    , feedback_(feedback)
    , mix_(mix)
{
    if (!(delaySeconds >= 0.0f))
        throw std::invalid_argument("Delay: delay time must not be negative");
}

// at least one frame; NaN and negative times end up there too
ma_uint32 Delay::delayFrames() const
{
    double frames = static_cast<double>(time_.load(std::memory_order_relaxed)) * sampleRate_ + 0.5;
    if (!(frames >= 1.0)) return 1;
    return static_cast<ma_uint32>(std::min(frames, static_cast<double>(capacityFrames_)));
}

void Delay::process(float* pOutput, const float* pInput, ma_uint32 frameCount)
{
    ma_uint32 bufferSize = static_cast<ma_uint32>(buffer_.size());
    auto readPosition = [&](ma_uint32 delay) {
        ma_uint32 pos = writePos_ + bufferSize - delay * channels_;
        return pos >= bufferSize ? pos - bufferSize : pos;
    };

    // a new delay time fades from the old echo to the new one over the block
    ma_uint32 delay = delayFrames();
    if (lastDelay_ == 0) lastDelay_ = delay;
    ma_uint32 newPos = readPosition(delay);
    ma_uint32 oldPos = readPosition(lastDelay_);
    float fade = delay == lastDelay_ ? 1.0f : 0.0f;
    float fadeStep = delay == lastDelay_ ? 0.0f : 1.0f / static_cast<float>(frameCount);
    lastDelay_ = delay;

    feedbackRamp_.begin(inRange(feedback_.load(std::memory_order_relaxed), 0.0f, kMaxFeedback), frameCount);
    mixRamp_.begin(inRange(mix_.load(std::memory_order_relaxed), 0.0f, 1.0f), frameCount);

    for (ma_uint32 f = 0; f < frameCount; ++f)
    {
        float feedback = feedbackRamp_.next();
        float mix = mixRamp_.next();
        fade += fadeStep;

        for (ma_uint32 ch = 0; ch < channels_; ++ch)
        {
            ma_uint32 i = f * channels_ + ch;
            // read before write: at full length both positions are the same
            float delayed = buffer_[newPos] * fade + buffer_[oldPos] * (1.0f - fade);
            float next = pInput[i] + delayed * feedback;
            buffer_[writePos_] = std::isfinite(next) ? next : 0.0f; // or it repeats forever
            pOutput[i] = pInput[i] * (1.0f - mix) + delayed * mix;

            if (++newPos == bufferSize) newPos = 0;
            if (++oldPos == bufferSize) oldPos = 0;
            if (++writePos_ == bufferSize) writePos_ = 0;
        }
    }
}
