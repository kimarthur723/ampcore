module;
#include "miniaudio.h"
#include <atomic>
#include <cmath>
#include <mutex>
#include <vector>

export module cabinet;

import node_base;
import processor_graph;
import effect_node;

namespace detail {

struct cpx {
    float re, im;
    cpx operator+(cpx o) const { return {re + o.re, im + o.im}; }
    cpx operator-(cpx o) const { return {re - o.re, im - o.im}; }
    cpx operator*(cpx o) const { return {re * o.re - im * o.im, re * o.im + im * o.re}; }
    cpx& operator*=(cpx o) { return *this = *this * o; }
    cpx& operator*=(float s) { re *= s; im *= s; return *this; }
};

// radix-2 Cooley-Tukey, in place
inline void fft(std::vector<cpx>& x, bool inverse)
{
    std::size_t N = x.size();
    if (N <= 1) return;

    // Bit-reversal permutation
    for (std::size_t i = 1, j = 0; i < N; ++i)
    {
        std::size_t bit = N >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;

        if (i < j)
            std::swap(x[i], x[j]);
    }

    // Butterfly stages
    for (std::size_t len = 2; len <= N; len <<= 1)
    {
        float angle = (inverse ? 2.0f : -2.0f) *
                      static_cast<float>(M_PI) / static_cast<float>(len);
        cpx wlen{std::cos(angle), std::sin(angle)};

        for (std::size_t i = 0; i < N; i += len)
        {
            cpx w{1.0f, 0.0f};
            for (std::size_t j = 0; j < len / 2; ++j)
            {
                cpx u = x[i + j];
                cpx v = x[i + j + len / 2] * w;
                x[i + j] = u + v;
                x[i + j + len / 2] = u - v;
                w *= wlen;
            }
        }
    }

    if (inverse)
    {
        float invN = 1.0f / static_cast<float>(N);
        for (auto& val : x)
            val *= invN;
    }
}

// Round up to next power of two
inline std::size_t nextPow2(std::size_t v)
{
    std::size_t p = 1;
    while (p < v) p <<= 1;
    return p;
}

} // namespace detail

export class CabinetNode : public EffectNode
{
public:
    CabinetNode(ProcessorGraph& graph, ma_uint32 channels, ma_uint32 maxBlockSize = 4096);

    bool loadIR(const char* wavPath, ma_uint32 sampleRate);

    void setMix(float mix) { mix_.store(mix, std::memory_order_relaxed); }

    void process(float* pOutput, const float* pInput,
                 ma_uint32 frameCount) override;

    int getParameterCount() const override { return 1; }
    ParameterInfo getParameterInfo(int index) const override
    {
        switch (index) {
            case 0: return {"mix", 0.0f, 1.0f, 1.0f, ""};
            default: return {"", 0, 0, 0, ""};
        }
    }
    float getParameterValue(int index) const override
    {
        switch (index) {
            case 0: return mix_.load(std::memory_order_relaxed);
            default: return 0.0f;
        }
    }
    void setParameterValue(int index, float value) override
    {
        switch (index) {
            case 0: mix_.store(value, std::memory_order_relaxed); break;
            default: break;
        }
    }

private:
    ma_uint32 channels_;
    std::atomic<float> mix_{1.0f};

    std::mutex irMutex_;

    // set by loadIR under the mutex, read by process
    bool irLoaded_{false};
    std::size_t fftSize_{0};
    std::size_t irLen_{0};
    std::size_t maxBlockSize_;
    std::vector<detail::cpx> irSpectrum_;
    std::vector<detail::cpx> freqBuf_;
    std::vector<std::vector<float>> overlapBuf_;
};

CabinetNode::CabinetNode(ProcessorGraph& graph, ma_uint32 channels, ma_uint32 maxBlockSize)
    : EffectNode(graph, channels)
    , channels_(channels)
    , maxBlockSize_(maxBlockSize)
{
}

bool CabinetNode::loadIR(const char* wavPath, ma_uint32 sampleRate)
{
    ma_decoder_config decoderConfig = ma_decoder_config_init(
        ma_format_f32, 1, sampleRate);

    ma_decoder decoder;
    ma_result result = ma_decoder_init_file(wavPath, &decoderConfig, &decoder);
    if (result != MA_SUCCESS)
        return false;

    // IRs are capped at 10 s
    constexpr ma_uint64 maxFrames = 480000;
    std::vector<float> irData(maxFrames);

    ma_uint64 framesRead = 0;
    result = ma_decoder_read_pcm_frames(&decoder, irData.data(), maxFrames, &framesRead);
    ma_decoder_uninit(&decoder);

    if (framesRead == 0)
        return false;

    irData.resize(static_cast<std::size_t>(framesRead));

    std::size_t irLen = irData.size();
    std::size_t fftSize = detail::nextPow2(maxBlockSize_ + irLen);

    std::vector<detail::cpx> irSpectrum(fftSize, {0.0f, 0.0f});
    for (std::size_t i = 0; i < irLen; ++i)
        irSpectrum[i] = {irData[i], 0.0f};
    detail::fft(irSpectrum, false);

    std::vector<detail::cpx> freqBuf(fftSize);

    std::vector<std::vector<float>> overlapBuf(channels_);
    for (auto& buf : overlapBuf)
        buf.assign(fftSize, 0.0f);

    {
        std::lock_guard<std::mutex> lock(irMutex_);
        irLen_ = irLen;
        fftSize_ = fftSize;
        irSpectrum_ = std::move(irSpectrum);
        freqBuf_ = std::move(freqBuf);
        overlapBuf_ = std::move(overlapBuf);
        irLoaded_ = true;
    }

    return true;
}

void CabinetNode::process(float* pOutput, const float* pInput,
                           ma_uint32 frameCount)
{
    float mix = mix_.load(std::memory_order_relaxed);

    // never block or allocate on the audio thread: pass through instead
    std::unique_lock<std::mutex> lock(irMutex_, std::try_to_lock);
    if (!lock.owns_lock() || !irLoaded_ || frameCount > maxBlockSize_)
    {
        for (ma_uint32 i = 0; i < frameCount * channels_; ++i)
            pOutput[i] = pInput[i];
        return;
    }

    std::size_t n = frameCount;
    for (ma_uint32 ch = 0; ch < channels_; ++ch)
    {
        auto& ov = overlapBuf_[ch];

        for (std::size_t i = 0; i < fftSize_; ++i)
            freqBuf_[i] = {i < n ? pInput[i * channels_ + ch] : 0.0f, 0.0f};

        detail::fft(freqBuf_, false);
        for (std::size_t i = 0; i < fftSize_; ++i)
            freqBuf_[i] *= irSpectrum_[i];
        detail::fft(freqBuf_, true);

        for (std::size_t i = 0; i < n; ++i)
        {
            float wet = freqBuf_[i].re + ov[i];
            float dry = pInput[i * channels_ + ch];
            pOutput[i * channels_ + ch] = dry * (1.0f - mix) + wet * mix;
        }

        for (std::size_t i = 0; i + n < fftSize_; ++i)
            ov[i] = ov[i + n] + freqBuf_[i + n].re;
        for (std::size_t i = fftSize_ - n; i < fftSize_; ++i)
            ov[i] = 0.0f;
    }
}
