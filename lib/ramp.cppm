module;
#include <cstdint>

export module ramp;

// Moves a parameter to a new value over one block, one step per frame, so that a
// slider doesn't put a stair in the waveform at every block boundary. The first
// block starts at its target: a value set before playback applies at once.
export class Ramp
{
public:
    void begin(float target, std::uint32_t frames)
    {
        if (!primed_ || frames == 0) value_ = target;
        primed_ = true;
        target_ = target;
        framesLeft_ = frames;
        step_ = frames > 0 ? (target - value_) / static_cast<float>(frames) : 0.0f;
    }

    float next()
    {
        if (framesLeft_ <= 1) value_ = target_; // land exactly
        else { value_ += step_; --framesLeft_; }
        return value_;
    }

private:
    float value_ = 0.0f;
    float target_ = 0.0f;
    float step_ = 0.0f;
    std::uint32_t framesLeft_ = 0;
    bool primed_ = false;
};
