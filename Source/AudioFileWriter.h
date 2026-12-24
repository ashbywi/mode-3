#pragma once

#include <JuceHeader.h>
#include <cstddef>
#include <cstdint>

namespace mode3
{
// Worker-thread file I/O for capture and rendering. Exclusive creation means
// cleanup only owns files this handle created. Keep it alive after the WAV
// writer so final header, flush, and close failures can prevent publication.
class AudioFileHandle
{
public:
    explicit AudioFileHandle(const juce::File&);
    ~AudioFileHandle();

    bool opened() const noexcept;
    bool good() const noexcept { return error == 0; }
    juce::String errorText() const;
    bool write(const void*, std::size_t bytes);
    juce::int64 position();
    bool seek(juce::int64 offset);
    void flush();
    void close();

private:
#if JUCE_WINDOWS
    void* handle{};
    std::uint32_t error{};
#else
    int descriptor{-1}, error{};
#endif
    JUCE_DECLARE_NON_COPYABLE(AudioFileHandle)
};

class AudioFileOutputStream final : public juce::OutputStream
{
public:
    explicit AudioFileOutputStream(AudioFileHandle& handleIn) : handle(handleIn) {}
    bool write(const void* data, std::size_t bytes) override { return handle.write(data, bytes); }
    juce::int64 getPosition() override { return handle.position(); }
    bool setPosition(juce::int64 offset) override { return handle.seek(offset); }
    void flush() override { handle.flush(); }

private:
    AudioFileHandle& handle;
};

// Rename a closed partial file to its final path without replacing anything.
// Callers keep both paths in the same folder; cross-volume copy is forbidden.
juce::Result publishAudioFile(const juce::File& partial, const juce::File& completed);
}
