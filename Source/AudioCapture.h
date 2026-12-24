#pragma once

#include <JuceHeader.h>
#include "Dsp/LoopEngine.h"
#include <memory>

namespace mode3
{
struct CaptureState
{
    enum class Phase { idle, preparing, armed, recording, finalising };
    Phase phase{Phase::idle};
    double durationSeconds{}, maximumSeconds{300.0};
    juce::String message;
    juce::File file;
    bool isActive() const noexcept { return phase != Phase::idle; }
};

// Records incoming AU samples into a preallocated buffer, then publishes a
// permanent WAV off the audio thread. processInput only copies PCM and touches
// atomics; all allocation, file I/O, and source retirement happen elsewhere.
class AudioCapture
{
public:
    struct Limits
    {
        double maximumSeconds{300.0};
        std::size_t maximumBytes{256 * 1024 * 1024};
    };
    struct Result
    {
        CaptureState state;
        std::shared_ptr<const Clip> audio;
    };
    AudioCapture();
    explicit AudioCapture(Limits);
    ~AudioCapture();
    bool start(double sampleRate, int channels, const juce::File& folder);
    void stop();
    void cancel();
    bool isActive() const noexcept;
    CaptureState getState() const;
    Result getResult() const;
    // True means capture owns this block: keep the original input dry.
    bool processInput(const float* const* input, int channels, int samples,
                      double sampleRate, bool playing, bool realtime,
                      bool timelineKnown, double timelineSample) noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AudioCapture)
};
}
