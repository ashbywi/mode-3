#pragma once

#include <JuceHeader.h>
#include "Dsp/LoopEngine.h"
#include "OfflineRender.h"
#include "AudioCapture.h"
#include <atomic>
#include <memory>

class Mode3ARAParameterBridge;

class Mode3AudioProcessor final : public juce::AudioProcessor,
                                  public juce::AudioProcessorARAExtension,
                                  private juce::Timer
{
public:
    Mode3AudioProcessor();
    ~Mode3AudioProcessor() override;
    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported(const BusesLayout&) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    juce::AudioProcessorEditor* createEditor() override;
    juce::AudioProcessorARAExtension* getARAClientExtensions() override { return this; }
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;

    // These UI entry points never read or decode audio on the audio thread.
    void loadFile(const juce::File&);
    void loadDemo();
    // Unload the source and cancel pending audio without deleting saved files.
    void clearAudio();
    bool canClearAudio() const;
    // One shared, sample-aligned fragment in full-file normalised coordinates.
    // ARA regions retain their host-owned trims and cannot be edited here.
    juce::Range<double> getLoopSelection() const;
    void setLoopSelection(juce::Range<double> normalisedRange);
    // UI gestures must still refer to the source displayed when they started.
    void setLoopSelection(juce::Range<double> normalisedRange,
                          const std::shared_ptr<const mode3::Clip>& expectedSource);
    void resetLoopSelection();
    bool startCapture();
    void stopCapture();
    void cancelCapture();
    mode3::CaptureState getCaptureState() const;
    bool canCapture() const;
    juce::File getCaptureFolder() const;
    void setCaptureFolder(const juce::File&);
    mode3::RenderOptions getRenderOptions() const;
    void setRenderOptions(mode3::RenderOptions);
    juce::File getRenderFolder() const;
    void setRenderFolder(const juce::File&);
    mode3::RenderTiming getRenderTiming() const;
    bool startRender();
    void cancelRender();
    mode3::RenderState getRenderState() const;
    bool startRenderPreview();
    void stopRenderPreview();
    bool isRenderPreviewPlaying() const noexcept;
    void setPreviewPlaying(bool playing) noexcept;
    bool isPreviewPlaying() const noexcept { return previewPlaying.load(); }
    bool isARAActive() const noexcept { return araActive.load(); }
    bool isUsingHostTransport() const noexcept { return hostTransport.load(); }
    std::shared_ptr<const mode3::Clip> getDisplayClip() const;
    std::array<double, 3> getPlayheadPositions() const noexcept;
    juce::String getStatusText() const;
    juce::String getClipName() const;
    void setARAEditorOpen(bool);
    juce::AudioProcessorValueTreeState parameters;
    static juce::String voiceID(int index, const juce::String& suffix);

private:
    void didBindToARA() noexcept override;
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameters();
    mode3::VoiceSettings readVoiceSettings() const noexcept;
    struct ScrambleParameterPointers
    {
        std::atomic<float>* enabled{}, *mix{}, *slices{}, *evolve{}, *seed{};
        mode3::ScrambleSettings read() const noexcept;
    };
    void publishClip(std::shared_ptr<const mode3::Clip>, juce::String name,
                     juce::String filePath, uint64_t generation,
                     juce::Range<double> selection);
    void loadFileWithSelection(const juce::File&, juce::Range<double>);
    void loadDemoWithSelection(juce::Range<double>);
    void applyLoopSelection(juce::Range<double>, const mode3::Clip* expectedSource, bool checkSource);
    void timerCallback() override;
    void invalidateCapture();
    bool synchroniseCaptureCompletion();
    mode3::RenderTiming timingForOptions(const mode3::RenderOptions&) const;
    void setRenderMessage(juce::String);
    bool processRenderPreview(juce::AudioBuffer<float>&); // Called with clipMutex held.
    void setStatus(juce::String text);
    struct ParameterPointers
    {
        std::atomic<float>* pitch{};
        std::atomic<float>* semitone{};
        std::atomic<float>* reverse{};
        std::atomic<float>* gain{};
        std::atomic<float>* pan{};
        std::atomic<float>* mute{};
        ScrambleParameterPointers scramble;
        std::atomic<float>* filterOn{}, *filterTone{}, *filterResonance{}, *filterDrive{};
    };
    std::array<ParameterPointers, 3> voiceParams;
    ScrambleParameterPointers globalScrambleParams;
    std::atomic<float>* masterParam{};
    std::atomic<float>* fadeParam{};
    juce::AudioFormatManager formats;
    juce::ThreadPool loader{1};
    mutable juce::CriticalSection clipMutex;
    std::shared_ptr<const mode3::Clip> clip;
    juce::Range<double> loopSelection {0.0, 1.0}; // Protected by clipMutex.
    mode3::RenderOptions renderOptions;
    juce::File renderFolder;
    juce::String lastRenderPath, renderMessage;
    std::shared_ptr<const mode3::Clip> renderPreviewClip;
    juce::File renderPreviewFile;
    double renderPreviewCursor{}; // Output-frame cursor, protected by clipMutex; PCM stays owned off-thread.
    std::atomic<bool> renderPreviewActive{false}, renderPreviewLoading{false};
    std::atomic<uint64_t> renderPreviewGeneration{0};
    std::atomic<double> renderSampleRate{44100.0}, renderHostBpm{120.0};
    std::atomic<int> renderHostNumerator{4}, renderHostDenominator{4};
    std::atomic<bool> renderHostTimingValid{false};
    std::atomic<uint64_t> renderTimingVersion{0};
    mode3::OfflineRenderer offlineRenderer;
    mode3::AudioCapture audioCapture;
    juce::File captureFolder;
    std::atomic<bool> capturePendingPublication{false}, captureStatusVisible{false}, captureDiscarded{false};
    std::atomic<double> capturePreparedRate{0.0};
    std::atomic<int> capturePreparedChannels{0};
    uint64_t captureSourceGeneration{}; // Protected by clipMutex.
    juce::String clipName, sourcePath, statusText{"Load audio, drop a file, or use an ARA host."};
    mode3::LoopEngine engine;
    const mode3::Clip* activeClip{}; // Protected by clipMutex; never owns/deletes samples.
    std::array<std::atomic<double>, 3> playheadPositions{};
    std::atomic<bool> previewPlaying{false}, resetPreview{false};
    std::atomic<bool> araActive{false}, hostTransport{false}, shuttingDown{false};
    std::atomic<uint64_t> loadGeneration{0};
    std::atomic<int> pendingLoads{0};
    juce::WaitableEvent loadFinished;
    double sampleRateHz{44100.0}, expectedHostSample{-1.0};
    bool wasPlaying{false};
    std::unique_ptr<Mode3ARAParameterBridge> araParameters;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Mode3AudioProcessor)
};
