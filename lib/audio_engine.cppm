module;
#define MINIAUDIO_IMPLEMENTATION
// Largest chunk the graph hands to a node. The default of 480 would split our
// 512-frame period into 480 + 32 and run every effect twice.
#define MA_DEFAULT_NODE_CACHE_CAP_IN_FRAMES_PER_BUS 1024
#include "miniaudio.h"
#include <atomic>
#include <stdexcept>
#include <string>

export module audio_engine;

import processor_graph;
import audio_input_node;

export class AudioEngine
{
public:
    // captureChannels 0 = same as graph
    // Falls back to playback only if there is no capture device, and throws if
    // there is no output either. JACK is used only if nothing else can play.
    AudioEngine(ProcessorGraph& graph,
                ma_uint32 sampleRate = 44100,
                ma_uint32 captureChannels = 0,
                ma_uint32 framesPerBuffer = 512);

    ~AudioEngine();

    // non copyable, non movable
    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;
    AudioEngine(AudioEngine&&) = delete;
    AudioEngine& operator=(AudioEngine&&) = delete;

    ma_uint32 getSampleRate() const;
    ma_uint32 getCaptureChannels() const; // 0 if playback only
    void start();
    void stop();
    bool isStarted() const;
    // Throws on channel mismatch or playback only; nullptr clears it. Safe while
    // running, but stop the engine before destroying a node that was the input.
    void setInputNode(AudioInputNode* node);

private:
    ProcessorGraph& graph_;
    ma_device device_;
    std::atomic<AudioInputNode*> inputNode_{nullptr};

    static ma_result openDevice(const ma_device_config& config, ma_device* pDevice);
    static void audioCallback(ma_device* pDevice, void* pOutput, const void* pInput, ma_uint32 frameCount);
    void processAudio(float* pOutput, const float* pInput, ma_uint32 frameCount);
};

// Every real backend except JACK. Null is left out because it "succeeds" with no
// sound; JACK because a failed open can crash the process under pipewire-jack,
// so the constructor only tries it once everything else has failed.
ma_result AudioEngine::openDevice(const ma_device_config& config, ma_device* pDevice)
{
    ma_backend enabled[MA_BACKEND_COUNT];
    size_t enabledCount = 0;
    ma_get_enabled_backends(enabled, MA_BACKEND_COUNT, &enabledCount);

    ma_backend usable[MA_BACKEND_COUNT];
    ma_uint32 usableCount = 0;
    for (size_t i = 0; i < enabledCount; ++i)
        if (enabled[i] != ma_backend_null && enabled[i] != ma_backend_jack)
            usable[usableCount++] = enabled[i];

    return ma_device_init_ex(usable, usableCount, nullptr, &config, pDevice);
}

AudioEngine::AudioEngine(
    ProcessorGraph& graph,
    ma_uint32 sampleRate,
    ma_uint32 captureChannels,
    ma_uint32 framesPerBuffer)
    : graph_(graph)
{
    ma_device_config config = ma_device_config_init(ma_device_type_duplex);

    // capture settings
    config.capture.format = ma_format_f32;
    config.capture.channels = captureChannels != 0 ? captureChannels : graph.getChannels();

    // playback settings
    config.playback.format = ma_format_f32;
    config.playback.channels = graph.getChannels();

    // other settings
    config.sampleRate = sampleRate;
    config.periodSizeInFrames = framesPerBuffer;
    config.pUserData = this;
    config.dataCallback = audioCallback;

    ma_result result = openDevice(config, &device_);

    if (result != MA_SUCCESS)
    {
        // no usable capture device
        config.deviceType = ma_device_type_playback;
        result = openDevice(config, &device_);
    }

    if (result != MA_SUCCESS)
    {
        const ma_backend jack = ma_backend_jack;
        config.deviceType = ma_device_type_duplex;
        result = ma_device_init_ex(&jack, 1, nullptr, &config, &device_);

        if (result != MA_SUCCESS)
        {
            config.deviceType = ma_device_type_playback;
            result = ma_device_init_ex(&jack, 1, nullptr, &config, &device_);
        }
    }

    if (result != MA_SUCCESS)
    {
        throw std::runtime_error(
            std::string("Failed to initialize audio device: ") +
            ma_result_description(result)
        );
    }
}

AudioEngine::~AudioEngine()
{
    ma_device_uninit(&device_);
}

ma_uint32 AudioEngine::getSampleRate() const
{
    return device_.sampleRate;
}

ma_uint32 AudioEngine::getCaptureChannels() const
{
    return device_.type == ma_device_type_duplex ? device_.capture.channels : 0;
}

void AudioEngine::setInputNode(AudioInputNode* node)
{
    if (node && getCaptureChannels() == 0)
        throw std::runtime_error("No capture device: the engine is running playback only");

    if (node && node->getChannels() != getCaptureChannels())
    {
        throw std::invalid_argument(
            "AudioInputNode has " + std::to_string(node->getChannels()) +
            " channels but the capture stream has " + std::to_string(getCaptureChannels()));
    }
    inputNode_.store(node, std::memory_order_release);
}

void AudioEngine::start()
{
    ma_result result = ma_device_start(&device_);

    if (result != MA_SUCCESS)
    {
        throw std::runtime_error(
            std::string("Failed to start audio device: ") +
            ma_result_description(result)
        );
    }
}

void AudioEngine::stop()
{
    ma_device_stop(&device_);
}

bool AudioEngine::isStarted() const
{
    return ma_device_is_started(&device_) == MA_TRUE;
}

void AudioEngine::audioCallback(
    ma_device* pDevice,
    void* pOutput,
    const void* pInput,
    ma_uint32 frameCount)
{
    AudioEngine* engine = static_cast<AudioEngine*>(pDevice->pUserData);

    float* output = static_cast<float*>(pOutput);
    const float* input = static_cast<const float*>(pInput);

    engine->processAudio(output, input, frameCount);
}

void AudioEngine::processAudio(
    float* pOutput,
    const float* pInput,
    ma_uint32 frameCount)
{
    AudioInputNode* input = inputNode_.load(std::memory_order_acquire);

    if (input)
    {
        input->writeInput(pInput, frameCount);
    }

    graph_.read(pOutput, frameCount);

    if (input)
    {
        input->clearInput();
    }
}
