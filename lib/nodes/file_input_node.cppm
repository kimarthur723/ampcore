module;
#include "miniaudio.h"
#include <stdexcept>
#include <string>
#include <cstring>
#include <atomic>
#include <cstdio>
#include <vector>

export module file_input_node;

import processor_graph;
import source_node;

export class FileInputNode : public SourceNode
{
public:
    FileInputNode(ProcessorGraph& graph, const char* filePath,
                  ma_uint32 channels, ma_uint32 sampleRate);
    ~FileInputNode();

    void process(float* pOutput, const float* pInput,
                 ma_uint32 frameCount) override;

    // when true, seeks back to the start on EOF instead of going silent
    void setLooping(bool loop);
    bool isLooping() const { return looping_.load(std::memory_order_relaxed); }

private:
    std::vector<char> file_; // decoder_ reads from this; the audio thread does no file I/O
    ma_decoder decoder_;
    bool decoderInitialized_;
    std::atomic<bool> looping_{false};
};

FileInputNode::FileInputNode(ProcessorGraph& graph, const char* filePath,
                             ma_uint32 channels, ma_uint32 sampleRate)
    : SourceNode(graph, channels), decoderInitialized_(false)
{
    std::FILE* f = std::fopen(filePath, "rb");
    if (!f) throw std::runtime_error("Failed to open audio file");
    char chunk[65536];
    while (std::size_t n = std::fread(chunk, 1, sizeof(chunk), f))
        file_.insert(file_.end(), chunk, chunk + n);
    bool readOk = std::ferror(f) == 0;
    std::fclose(f);
    if (!readOk) throw std::runtime_error("Failed to read audio file");

    ma_decoder_config decoderConfig = ma_decoder_config_init(ma_format_f32, channels, sampleRate);

    ma_result result = ma_decoder_init_memory(file_.data(), file_.size(), &decoderConfig, &decoder_);

    if (result != MA_SUCCESS)
    {
        throw std::runtime_error(
            std::string("Failed to open audio file: ") +
            ma_result_description(result)
        );
    }

    decoderInitialized_ = true;
}

FileInputNode::~FileInputNode()
{
    if (decoderInitialized_)
    {
        ma_decoder_uninit(&decoder_);
    }
}

// The file loops underneath the decoder's resampler. Seeking the decoder itself
// would reset the resampler and click at every wrap.
void FileInputNode::setLooping(bool loop)
{
    looping_.store(loop, std::memory_order_relaxed);
    ma_data_source_set_looping(decoder_.pBackend, loop ? MA_TRUE : MA_FALSE);
}

void FileInputNode::process(float* pOutput, const float* pInput, ma_uint32 frameCount)
{
    (void)pInput;

    ma_uint32 channels = decoder_.outputChannels;
    ma_uint64 framesRead = 0;

    // one read gives up after two wraps, which a very short file needs more of
    while (framesRead < frameCount)
    {
        ma_uint64 n = 0;
        ma_decoder_read_pcm_frames(&decoder_, pOutput + framesRead * channels, frameCount - framesRead, &n);
        if (n == 0) break; // the end, or an empty file
        framesRead += n;
    }

    std::memset(pOutput + framesRead * channels, 0,
                (frameCount - framesRead) * channels * sizeof(float));
}
