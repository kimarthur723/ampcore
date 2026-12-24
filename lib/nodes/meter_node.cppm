module;
#include "miniaudio.h"
#include <atomic>
#include <cmath>
#include <cstring>
#include <vector>

export module meter_node;

import processor_graph;
import effect_node;

// Readings cover at least this many frames. Low notes need it for a steady RMS,
// and a poll would otherwise only ever see the last chunk of a block.
inline constexpr ma_uint32 kMeterWindow = 1024;

export class MeterNode : public EffectNode
{
public:
    MeterNode(ProcessorGraph& graph, ma_uint32 channels);

    float getRMS(ma_uint32 channel) const {
        if (channel >= channels_) return 0.0f;
        return rms_[channel].load(std::memory_order_relaxed);
    }
    float getPeak(ma_uint32 channel) const {
        if (channel >= channels_) return 0.0f;
        return peak_[channel].load(std::memory_order_relaxed);
    }

    void process(float* pOutput, const float* pInput,
                 ma_uint32 frameCount) override;

private:
    ma_uint32 channels_;
    std::vector<std::atomic<float>> rms_;
    std::vector<std::atomic<float>> peak_;

    // current window, audio thread only
    ma_uint32 windowFrames_ = 0;
    std::vector<float> sumSquares_;
    std::vector<float> maxAbs_;
};

MeterNode::MeterNode(ProcessorGraph& graph, ma_uint32 channels)
    : EffectNode(graph, channels)
    , channels_(channels)
    , rms_(channels)
    , peak_(channels)
    , sumSquares_(channels, 0.0f)
    , maxAbs_(channels, 0.0f)
{
}

void MeterNode::process(float* pOutput, const float* pInput, ma_uint32 frameCount)
{
    ma_uint32 totalSamples = frameCount * channels_;

    std::memcpy(pOutput, pInput, totalSamples * sizeof(float));

    if (frameCount == 0) return;

    for (ma_uint32 ch = 0; ch < channels_; ++ch)
    {
        float sumSquares = sumSquares_[ch];
        float maxAbs = maxAbs_[ch];

        for (ma_uint32 f = 0; f < frameCount; ++f)
        {
            float s = pInput[f * channels_ + ch];
            sumSquares += s * s;
            float a = std::fabs(s);
            if (a > maxAbs)
                maxAbs = a;
        }

        sumSquares_[ch] = sumSquares;
        maxAbs_[ch] = maxAbs;
    }

    windowFrames_ += frameCount;
    if (windowFrames_ < kMeterWindow) return;

    for (ma_uint32 ch = 0; ch < channels_; ++ch)
    {
        rms_[ch].store(std::sqrt(sumSquares_[ch] / static_cast<float>(windowFrames_)),
                       std::memory_order_relaxed);
        peak_[ch].store(maxAbs_[ch], std::memory_order_relaxed);
        sumSquares_[ch] = 0.0f;
        maxAbs_[ch] = 0.0f;
    }
    windowFrames_ = 0;
}
