#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

// a directory of this process, removed when it exits
inline std::string tempFile(const std::string& name)
{
    struct Dir
    {
        std::filesystem::path path = std::filesystem::temp_directory_path() /
            ("ampcore_tests_" + std::to_string(std::random_device{}()));
        Dir() { std::filesystem::create_directories(path); }
        ~Dir() { std::error_code ignored; std::filesystem::remove_all(path, ignored); }
    };
    static Dir dir;
    return (dir.path / name).string();
}

// mono 16-bit PCM
inline std::string writeWav(const std::string& name, const std::vector<int16_t>& samples,
                            uint32_t sampleRate = 44100)
{
    auto path = tempFile(name);
    std::ofstream f(path, std::ios::binary);

    auto u32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };

    uint32_t dataBytes = static_cast<uint32_t>(samples.size() * sizeof(int16_t));
    f.write("RIFF", 4); u32(36 + dataBytes); f.write("WAVE", 4);
    f.write("fmt ", 4); u32(16); u16(1); u16(1); u32(sampleRate); u32(sampleRate * 2); u16(2); u16(16);
    f.write("data", 4); u32(dataBytes);
    f.write(reinterpret_cast<const char*>(samples.data()), dataBytes);
    f.close();
    if (!f) throw std::runtime_error("could not write " + path);
    return path;
}
