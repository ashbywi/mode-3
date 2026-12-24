#pragma once

#include <JuceHeader.h>
#include "Dsp/LoopEngine.h"
#include <array>
#include <atomic>
#include <memory>

#if JucePlugin_Enable_ARA

class Mode3DocumentController;

// ARA hosts may use different AU instances for editing and playback. The audio
// modification therefore owns the rendering state; the APVTS remains the UI
// and automation interface. Snapshots are immutable once published.
struct Mode3ARAParameterState
{
    juce::ValueTree parameters;
    mode3::VoiceSettings voices;
    mode3::ScrambleSettings globalScramble;
    float master = 0.8f, fadeMs = 5.0f;

    static std::shared_ptr<const Mode3ARAParameterState> fromValueTree(const juce::ValueTree&);
};

// ARA control-thread helpers. They synchronise with rendering through the
// document lock. Regions sharing a modification intentionally share its edits.
std::shared_ptr<const Mode3ARAParameterState> getMode3ARAParameters(juce::ARAAudioModification&);
void setMode3ARAParameters(juce::ARAAudioModification&,
                          std::shared_ptr<const Mode3ARAParameterState>, bool notifyHost = true);
std::shared_ptr<const mode3::Clip> getMode3ARADisplayClip(juce::ARAAudioModification&);

// One instance per ARA playback role. Model changes and cache retirement take
// the document's write lock; realtime rendering only attempts a read lock.
class Mode3PlaybackRenderer final : public juce::ARAPlaybackRenderer
{
public:
    Mode3PlaybackRenderer(ARA::PlugIn::DocumentController*, Mode3DocumentController&);
    ~Mode3PlaybackRenderer() override;

    void prepareToPlay(double, int, int, juce::AudioProcessor::ProcessingPrecision,
                       AlwaysNonRealtime = AlwaysNonRealtime::no) override;
    void releaseResources() override;
    void reset() override;
    bool processBlock(juce::AudioBuffer<float>&, juce::AudioProcessor::Realtime,
                      const juce::AudioPlayHead::PositionInfo&) noexcept override;
    using juce::ARAPlaybackRenderer::processBlock;

    // Called by the processor on its render thread, before processBlockForARA.
    void setParameters(const mode3::VoiceSettings&, float masterGain,
                       float edgeFadeMs, const mode3::ScrambleSettings& globalScramble = {}) noexcept;
    // UI/control thread only. The returned owner keeps the waveform alive.
    std::shared_ptr<const mode3::Clip> getDisplayClip() const;
    juce::String getStatusText() const;
    std::array<double, 3> getNormalisedPositions() const noexcept;

private:
    void didAddPlaybackRegion(ARA::PlugIn::PlaybackRegion*) noexcept override;
    void willRemovePlaybackRegion(ARA::PlugIn::PlaybackRegion*) noexcept override;
    struct RegionState;
    Mode3DocumentController& document;
    std::vector<std::unique_ptr<RegionState>> regions;
    mode3::VoiceSettings parameters;
    mode3::ScrambleSettings globalScramble;
    float master = 0.8f, fadeMs = 5.0f;
    double sampleRate = 44100.0;
    std::array<std::atomic<double>, 3> positions {};
    std::atomic<juce::ARAAudioSource*> displaySource { nullptr };
};

#endif
