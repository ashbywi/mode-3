#pragma once

#include <JuceHeader.h>
#include "Dsp/LoopEngine.h"
#include <atomic>
#include <memory>

namespace mode3
{
struct RenderOptions
{
    enum class Unit { seconds, bars };
    Unit unit{Unit::seconds};
    double length{10.0};
    bool boundaryCrossfade{false};
    double crossfadeMs{10.0};
    double manualBpm{120.0};
    int manualNumerator{4}, manualDenominator{4};
};

struct RenderTiming
{
    double bpm{120.0};
    int numerator{4}, denominator{4};
    bool fromHost{false};
};

// Immutable source/settings snapshot. Rendering always starts at the fragment's
// beginning, independent of the DAW playhead, using fixed parameter values.
struct RenderSnapshot
{
    std::shared_ptr<const Clip> source;
    double sourceStartSeconds{}, sourceDurationSeconds{};
    VoiceSettings voices;
    ScrambleSettings scramble;
    float masterGain{1.0f}, edgeFadeMs{5.0f};
    double sampleRate{48000.0};
    RenderTiming timing;
    juce::String sourceName;
};

struct RenderState
{
    bool busy{false};
    double progress{};
    juce::String message{"Choose a length, then render your shared loop."};
    juce::File file;
    std::shared_ptr<const Clip> audio;
    double durationSeconds{};
    bool crossfaded{false};
};

// Background render/writer. Completed files are permanent and never removed by
// this class. Only incomplete files belonging to a failed/cancelled job are removed.
class OfflineRenderer
{
public:
    OfflineRenderer();
    ~OfflineRenderer();
    bool start(RenderSnapshot, RenderOptions, const juce::File& folder);
    void cancel();
    RenderState getState() const;
    void restoreFile(const juce::File&);
    static double durationSeconds(const RenderOptions&, const RenderTiming&) noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OfflineRenderer)
};
}
