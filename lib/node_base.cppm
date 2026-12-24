module;
#include "miniaudio.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

export module node_base;

export class NodeBase;

export struct NodeWrapper
{
    ma_node_base base;
    NodeBase* owner;
};

export struct ParameterInfo {
    const char* name;
    float min_value;
    float max_value;
    float default_value;
    const char* unit;
};

// miniaudio keeps channel counts in 8 bits and only asserts on more, which would
// let a 258-channel node pass for a stereo one.
export inline void requireValidChannels(ma_uint32 channels)
{
    if (channels == 0 || channels > MA_MAX_CHANNELS)
        throw std::invalid_argument("channel count must be 1 to 254");
}

export inline void requireValidSampleRate(ma_uint32 sampleRate)
{
    if (sampleRate == 0)
        throw std::invalid_argument("sample rate must not be 0");
}

// a parameter value for use in process(): inside its range, never NaN
export inline float inRange(float value, float min, float max)
{
    return value >= min ? std::min(value, max) : min;
}

// level of a frame across its channels; a bad sample counts as silence, so it
// can't get stuck in an envelope
export inline float framePeak(const float* frame, ma_uint32 channels)
{
    float peak = 0.0f;
    for (ma_uint32 ch = 0; ch < channels; ++ch)
        peak = std::max(peak, std::fabs(frame[ch])); // false for NaN
    return std::isfinite(peak) ? peak : 0.0f;
}

export class NodeBase
{
public:
    using DestroyHook = void (*)(void* ctx, NodeBase* node);

    NodeBase(ma_node_graph* graph) { (void)graph; }
    virtual ~NodeBase()
    {
        if (destroyHook_) destroyHook_(destroyCtx_, this);
    }

    // non-copyable
    NodeBase(const NodeBase&) = delete;
    NodeBase& operator=(const NodeBase&) = delete;

    // non-movable
    NodeBase(NodeBase&&) = delete;
    NodeBase& operator=(NodeBase&&) = delete;

    ma_node_base* getNode()
    {
        return &wrapper_.base;
    }

    virtual void process(float* pOutput,
                         const float* pInput,
                         ma_uint32 frameCount) = 0;

    virtual int getParameterCount() const { return 0; }
    virtual ParameterInfo getParameterInfo(int index) const { (void)index; return {"", 0, 0, 0, ""}; }
    virtual float getParameterValue(int index) const { (void)index; return 0.0f; }
    virtual void setParameterValue(int index, float value) { (void)index; (void)value; }

    void setDestroyHook(DestroyHook hook, void* ctx)
    {
        destroyHook_ = hook;
        destroyCtx_ = ctx;
    }

protected:
    NodeWrapper wrapper_;

private:
    DestroyHook destroyHook_ = nullptr;
    void* destroyCtx_ = nullptr;
};
