module;
#include "miniaudio.h"
#include <cstring>

export module audio_input_node;

import processor_graph;
import source_node;

export class AudioInputNode : public SourceNode
{
public:
    AudioInputNode(ProcessorGraph& graph, ma_uint32 channels);

    void process(float* pOutput, const float* pInput,
                 ma_uint32 frameCount) override;

    void writeInput(const float* pInput, ma_uint32 frameCount);
    void clearInput();

    ma_uint32 getChannels() const { return channels_; }

private:
    const float* inputPtr_ = nullptr;
    ma_uint32 inputFrameCount_ = 0;
    ma_uint32 inputPos_ = 0; // frames of the block already handed out
    ma_uint32 channels_;
};

AudioInputNode::AudioInputNode(ProcessorGraph& graph, ma_uint32 channels)
    : SourceNode(graph, channels), channels_(channels)
{
}

void AudioInputNode::process(float* pOutput, const float* pInput, ma_uint32 frameCount)
{
    (void)pInput;

    if (inputPtr_ != nullptr)
    {
        // miniaudio pulls effects in chunks of at most 480 frames, so one
        // device block can arrive here as several calls
        ma_uint32 framesLeft = inputFrameCount_ - inputPos_;
        ma_uint32 framesToCopy = (frameCount < framesLeft) ? frameCount : framesLeft;
        std::memcpy(pOutput, inputPtr_ + inputPos_ * channels_, framesToCopy * channels_ * sizeof(float));
        inputPos_ += framesToCopy;

        if (framesToCopy < frameCount)
        {
            std::memset(pOutput + framesToCopy * channels_, 0,
                        (frameCount - framesToCopy) * channels_ * sizeof(float));
        }
    }
    else
    {
        std::memset(pOutput, 0, frameCount * channels_ * sizeof(float));
    }
}

void AudioInputNode::writeInput(const float* pInput, ma_uint32 frameCount)
{
    inputPtr_ = pInput;
    inputFrameCount_ = frameCount;
    inputPos_ = 0;
}

void AudioInputNode::clearInput()
{
    inputPtr_ = nullptr;
    inputFrameCount_ = 0;
    inputPos_ = 0;
}
