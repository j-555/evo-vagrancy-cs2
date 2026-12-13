#pragma once
#include <filesystem>
#include <memory>
#include <string>
#include <cstddef>

namespace Music {
// decoders produce interleaved float stereo at 48 kHz on the playback worker.
constexpr unsigned SampleRate = 48000;
class Decoder {
public:
    virtual ~Decoder() = default;
    virtual std::size_t Read(float* stereo, std::size_t frames) = 0;
    virtual bool Seek(double seconds) = 0;
    virtual double Duration() const = 0;
    virtual bool Failed() const = 0;
};
std::unique_ptr<Decoder> OpenAudio(const std::filesystem::path&);
class Output {
public:
    Output();
    ~Output();
    bool Start();
    void Active(bool);
    void Flush(double position = 0);
    void Volume(float);
    std::size_t Free() const;
    std::size_t Buffered() const;
    double Position() const;
    void Write(const float*, std::size_t frames);
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}
