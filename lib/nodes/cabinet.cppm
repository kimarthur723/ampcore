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

// Twiddles for every stage of an N-point fft, each stage contiguous: the ones for
// length 2h are at [h, 2h). Computed directly; a running product drifts.
inline std::vector<cpx> twiddles(std::size_t N)
{
    std::vector<cpx> tw(N);
    for (std::size_t half = 1; half < N; half *= 2)
        for (std::size_t j = 0; j < half; ++j)
        {
            double angle = -M_PI * static_cast<double>(j) / static_cast<double>(half);
            tw[half + j] = {static_cast<float>(std::cos(angle)), static_cast<float>(std::sin(angle))};
        }
    return tw;
}

// radix-2 Cooley-Tukey, in place
template<bool Inverse>
void fft(std::vector<cpx>& x, const std::vector<cpx>& tw)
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
    for (std::size_t half = 1; half < N; half *= 2)
    {
        const cpx* w = &tw[half];
        for (std::size_t i = 0; i < N; i += 2 * half)
        {
            cpx* a = &x[i];
            cpx* b = &x[i + half];
            for (std::size_t j = 0; j < half; ++j)
            {
                cpx u = a[j];
                cpx v = b[j] * cpx{w[j].re, Inverse ? -w[j].im : w[j].im};
                a[j] = u + v;
                b[j] = u - v;
            }
        }
    }

    if (Inverse)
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
    // maxBlockSize sets the fft size; longer blocks are split
    CabinetNode(ProcessorGraph& graph, ma_uint32 channels, ma_uint32 maxBlockSize = 1024);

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
    void convolve(float* pOutput, const float* pInput, std::size_t n, float mix, float mixStep);
    void overlapAdd(float* pOutput, const float* pInput, std::size_t n, float mix, float mixStep,
                    ma_uint32 ch, float detail::cpx::* part);

    ma_uint32 channels_;
    std::atomic<float> mix_{1.0f};
    float lastMix_ = -1.0f; // audio thread only

    std::mutex irMutex_;

    // set by loadIR under the mutex, read by process
    bool irLoaded_{false};
    std::size_t fftSize_{0};
    std::size_t irLen_{0};
    ma_uint32 maxBlockSize_;
    std::vector<detail::cpx> twiddles_;
    std::vector<detail::cpx> irSpectrum_;
    std::vector<detail::cpx> freqBuf_;
    std::vector<std::vector<float>> overlapBuf_;
};

CabinetNode::CabinetNode(ProcessorGraph& graph, ma_uint32 channels, ma_uint32 maxBlockSize)
    : EffectNode(graph, channels)
    , channels_(channels)
    , maxBlockSize_(maxBlockSize > 0 ? maxBlockSize : 1)
{
}

bool CabinetNode::loadIR(const char* wavPath, ma_uint32 sampleRate)
{
    if (sampleRate == 0) return false;

    ma_decoder_config decoderConfig = ma_decoder_config_init(
        ma_format_f32, 1, sampleRate);

    ma_decoder decoder;
    ma_result result = ma_decoder_init_file(wavPath, &decoderConfig, &decoder);
    if (result != MA_SUCCESS)
        return false;

    // the rate of the file, before the decoder converts it
    ma_uint32 fileRate = 0;
    ma_data_source_get_data_format(decoder.pBackend, nullptr, nullptr, &fileRate, nullptr, 0);

    // IRs are capped at 10 s. That is a sanity limit, not a promise: the whole ir
    // is one fft, so the cost of a block grows with its length.
    constexpr ma_uint64 maxFrames = 480000;
    std::vector<float> irData(maxFrames);

    ma_uint64 framesRead = 0;
    result = ma_decoder_read_pcm_frames(&decoder, irData.data(), maxFrames, &framesRead);
    ma_decoder_uninit(&decoder);

    if (framesRead == 0)
        return false;

    irData.resize(static_cast<std::size_t>(framesRead));

    // Resampled to twice the rate, an ir has twice as many taps to add up. Undo
    // that, so a cabinet is as loud at any engine rate.
    if (fileRate != 0)
        for (float& tap : irData)
            tap *= static_cast<float>(fileRate) / static_cast<float>(sampleRate);

    std::size_t irLen = irData.size();
    std::size_t fftSize = detail::nextPow2(maxBlockSize_ + irLen);

    std::vector<detail::cpx> irSpectrum(fftSize, {0.0f, 0.0f});
    for (std::size_t i = 0; i < irLen; ++i)
        irSpectrum[i] = {irData[i], 0.0f};
    std::vector<detail::cpx> twiddles = detail::twiddles(fftSize);
    detail::fft<false>(irSpectrum, twiddles);

    std::vector<detail::cpx> freqBuf(fftSize);

    std::vector<std::vector<float>> overlapBuf(channels_);
    for (auto& buf : overlapBuf)
        buf.assign(fftSize, 0.0f);

    {
        std::lock_guard<std::mutex> lock(irMutex_);
        irLen_ = irLen;
        fftSize_ = fftSize;
        twiddles_ = std::move(twiddles);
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
    // never block or allocate on the audio thread: pass through instead
    std::unique_lock<std::mutex> lock(irMutex_, std::try_to_lock);
    if (!lock.owns_lock() || !irLoaded_)
    {
        for (ma_uint32 i = 0; i < frameCount * channels_; ++i)
            pOutput[i] = pInput[i];
        return;
    }

    float from = lastMix_;
    float to = inRange(mix_.load(std::memory_order_relaxed), 0.0f, 1.0f);
    if (from < 0.0f) from = to; // first block
    lastMix_ = to;
    float step = (to - from) / static_cast<float>(frameCount > 0 ? frameCount : 1);
    while (frameCount > 0)
    {
        ma_uint32 n = frameCount < maxBlockSize_ ? frameCount : maxBlockSize_;
        convolve(pOutput, pInput, n, from, step);
        from += step * static_cast<float>(n);
        pOutput += n * channels_;
        pInput += n * channels_;
        frameCount -= n;
    }
}

// Overlap-add. The ir is real, so one complex fft carries two channels, one in
// the real part and one in the imaginary part.
void CabinetNode::convolve(float* pOutput, const float* pInput, std::size_t n, float mix, float mixStep)
{
    for (ma_uint32 ch = 0; ch < channels_; ch += 2)
    {
        bool pair = ch + 1 < channels_;

        for (std::size_t i = 0; i < n; ++i)
            freqBuf_[i] = {pInput[i * channels_ + ch], pair ? pInput[i * channels_ + ch + 1] : 0.0f};
        for (std::size_t i = n; i < fftSize_; ++i)
            freqBuf_[i] = {0.0f, 0.0f};

        detail::fft<false>(freqBuf_, twiddles_);
        for (std::size_t i = 0; i < fftSize_; ++i)
            freqBuf_[i] *= irSpectrum_[i];
        detail::fft<true>(freqBuf_, twiddles_);

        overlapAdd(pOutput, pInput, n, mix, mixStep, ch, &detail::cpx::re);
        if (pair) overlapAdd(pOutput, pInput, n, mix, mixStep, ch + 1, &detail::cpx::im);
    }
}

void CabinetNode::overlapAdd(float* pOutput, const float* pInput, std::size_t n, float mix, float mixStep,
                             ma_uint32 ch, float detail::cpx::* part)
{
    auto& ov = overlapBuf_[ch];

    for (std::size_t i = 0; i < n; ++i)
    {
        mix += mixStep;
        float wet = freqBuf_[i].*part + ov[i];
        float dry = pInput[i * channels_ + ch];
        pOutput[i * channels_ + ch] = dry * (1.0f - mix) + wet * mix;
    }

    for (std::size_t i = 0; i + n < fftSize_; ++i)
        ov[i] = ov[i + n] + freqBuf_[i + n].*part;
    for (std::size_t i = fftSize_ - n; i < fftSize_; ++i)
        ov[i] = 0.0f;
}
