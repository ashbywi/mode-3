#pragma once

#include <JuceHeader.h>
#include "Dsp/LoopEngine.h"
#include <atomic>
#include <memory>
#include <vector>

class Mode3AudioProcessor;
struct Mode3ARAParameterState;

// The visible AU can be a different instance from the one rendering audio.
// Only control-thread code touches the ARA model. Audio-thread parameter
// callbacks mark atomic values dirty and never call the ARA host.
class Mode3ARAParameterBridge final : private juce::AudioProcessorValueTreeState::Listener,
                                      private juce::ARAEditorView::Listener,
                                      private juce::Timer
{
public:
    explicit Mode3ARAParameterBridge(Mode3AudioProcessor&);
    ~Mode3ARAParameterBridge() override;
    void setEditorOpen(bool);
    void synchronise();
    std::shared_ptr<const mode3::Clip> getDisplayClip() const;
    ARA::PlugIn::DocumentController* getDocumentController() const noexcept;

private:
    struct Binding
    {
        juce::String id;
        std::atomic<float>* value = nullptr;
        std::atomic<bool> dirty { false };
    };
    void parameterChanged(const juce::String&, float) override;
    void onNewSelection(const juce::ARAViewSelection&) override { synchronise(); }
    void onHideRegionSequences(const std::vector<juce::ARARegionSequence*>&) override { synchronise(); }
    void timerCallback() override { synchronise(); }
    std::vector<juce::ARAAudioModification*> getTargets() const;
    juce::ValueTree currentParameterState() const;
    void adopt(const std::shared_ptr<const Mode3ARAParameterState>&);
    void applyChanges(const std::vector<std::pair<juce::String, float>>&,
                      const std::vector<juce::ARAAudioModification*>&);

    Mode3AudioProcessor& processor;
    std::vector<std::unique_ptr<Binding>> bindings;
    std::shared_ptr<const Mode3ARAParameterState> observedState;
    std::shared_ptr<const Mode3ARAParameterState> initialState;
    std::atomic<bool> applyingState { false };
    bool editorOpen = false;
    bool initialNeedsPublishing = false;
    bool synchronising = false;
};

// ARA archives may be requested before the next control-thread timer tick.
void flushMode3ARAParameterChanges(ARA::PlugIn::DocumentController*);
