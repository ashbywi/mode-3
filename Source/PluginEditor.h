#pragma once

#include "PluginProcessor.h"

class Mode3RenderPanel;

class Mode3LookAndFeel final : public juce::LookAndFeel_V4
{
public:
    void drawButtonBackground(juce::Graphics&, juce::Button&, const juce::Colour&, bool, bool) override;
    void drawButtonText(juce::Graphics&, juce::TextButton&, bool, bool) override;
    void drawToggleButton(juce::Graphics&, juce::ToggleButton&, bool, bool) override;
    void drawComboBox(juce::Graphics&, int, int, bool, int, int, int, int, juce::ComboBox&) override;
    juce::Font getComboBoxFont(juce::ComboBox&) override;
    void positionComboBoxText(juce::ComboBox&, juce::Label&) override;
    void drawLinearSlider(juce::Graphics&, int, int, int, int, float, float, float,
                          juce::Slider::SliderStyle, juce::Slider&) override;
    void drawRotarySlider(juce::Graphics&, int, int, int, int, float, float, float,
                          juce::Slider&) override;
    juce::Slider::SliderLayout getSliderLayout(juce::Slider&) override;
    int getSliderThumbRadius(juce::Slider&) override { return 9; }
};

// The parameter always retains its continuous value. Snapping is limited to
// user edits; mode changes and host automation never rewrite the stored pitch.
class Mode3PitchSlider final : public juce::Slider
{
public:
    Mode3PitchSlider();
    void setSemitoneMode(bool enabled);
    bool isSemitoneMode() const noexcept { return semitoneMode; }
    double getEffectiveValue() const noexcept;
    void setParameterForGestures(juce::RangedAudioParameter* parameter) noexcept { gestureParameter = parameter; }
    double snapValue(double attemptedValue, DragMode) override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    bool keyPressed(const juce::KeyPress&) override;

private:
    bool semitoneMode{false}, fineDrag{false}, mouseDownInProgress{false};
    juce::RangedAudioParameter* gestureParameter{};
    juce::Time lastSteppedWheelEventTime;
};

class Mode3Waveform final : public juce::Component,
                            public juce::SettableTooltipClient
{
public:
    Mode3Waveform();
    void setClip(std::shared_ptr<const mode3::Clip> newClip);
    std::shared_ptr<const mode3::Clip> getClip() const noexcept { return clip; }
    void setPositions(std::array<double, 3> newPositions);
    void setSelection(juce::Range<double> range, bool editable);
    juce::Range<double> getSelection() const noexcept { return selection; }
    juce::Range<double> getViewRange() const noexcept { return viewRange; }
    juce::Rectangle<float> getPlotBounds() const noexcept;
    void zoomToSelection();
    void showFullSource();
    std::function<void(juce::Range<double>)> onSelectionChange;
    void paint(juce::Graphics&) override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseMove(const juce::MouseEvent&) override;
    void mouseExit(const juce::MouseEvent&) override;
    bool keyPressed(const juce::KeyPress&) override;

private:
    enum class Drag { none, create, start, end, move };
    struct Peak { float low{}, high{}; };
    void rebuildPeaks();
    double sourcePosition(float x) const noexcept;
    float plotPosition(double source) const noexcept;
    double minimumSelection() const noexcept;
    bool hasSelection() const noexcept;
    void updateCursor(const juce::MouseEvent&);
    std::shared_ptr<const mode3::Clip> clip;
    std::vector<Peak> peaks;
    std::array<double, 3> positions{};
    juce::Range<double> selection{0.0, 1.0}, viewRange{0.0, 1.0}, dragOriginal{0.0, 1.0};
    double dragAnchor{};
    Drag drag{Drag::none};
    bool selectionEditable{false}, dragMoved{false};
};

class Mode3BrandMark final : public juce::Component
{
public:
    Mode3BrandMark();
    void setAnimationTime(double elapsedSeconds);
    void paint(juce::Graphics&) override;

private:
    juce::Path outline;
    double animationTime{};
};

class Mode3AudioProcessorEditor final : public juce::AudioProcessorEditor,
                                        public juce::AudioProcessorEditorARAExtension,
                                        private juce::Timer,
                                        public juce::FileDragAndDropTarget
{
public:
    explicit Mode3AudioProcessorEditor(Mode3AudioProcessor&);
    ~Mode3AudioProcessorEditor() override;
    void paint(juce::Graphics&) override;
    void resized() override;
    juce::AudioProcessorEditorARAExtension* getARAClientExtensions() override { return this; }
    bool isInterestedInFileDrag(const juce::StringArray&) override;
    void filesDropped(const juce::StringArray&, int, int) override;

private:
    using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;
    using ButtonAttachment = juce::AudioProcessorValueTreeState::ButtonAttachment;
    using ComboAttachment = juce::AudioProcessorValueTreeState::ComboBoxAttachment;
    struct VoiceControls
    {
        Mode3PitchSlider pitch;
        juce::TextButton semitone{"Semitone"};
        juce::ToggleButton reverse{"Reverse"};
        juce::TextButton mute{"Mute"};
        juce::Slider gain, pan;
        std::unique_ptr<SliderAttachment> pitchAttachment;
        std::unique_ptr<ButtonAttachment> semitoneAttachment, reverseAttachment, muteAttachment;
        std::unique_ptr<SliderAttachment> gainAttachment, panAttachment;
        juce::Rectangle<int> bounds;
    };
    struct ScramblerControls
    {
        juce::TextButton enabled{"Scrambler"}, evolve{"Pattern"}, shuffle{"Shuffle"};
        juce::Slider mix;
        juce::ComboBox slices;
        std::unique_ptr<ButtonAttachment> enabledAttachment, evolveAttachment;
        std::unique_ptr<SliderAttachment> mixAttachment;
        std::unique_ptr<ComboAttachment> slicesAttachment;
    };
    struct FilterControls
    {
        juce::TextButton enabled{"Filter"};
        juce::Slider tone, resonance, drive;
        std::unique_ptr<ButtonAttachment> enabledAttachment;
        std::unique_ptr<SliderAttachment> toneAttachment, resonanceAttachment, driveAttachment;
    };
    struct VoiceEffects
    {
        ScramblerControls scrambler;
        FilterControls filter;
        juce::Rectangle<int> bounds, scramblerBounds, filterBounds;
    };
    void timerCallback() override;
    void chooseAudio();
    void configureSlider(juce::Slider&, juce::Colour accent);
    void configureEffectButton(juce::TextButton&, const juce::String& id,
                               const juce::String& name, juce::Colour accent, bool toggles);
    void configureScrambler(ScramblerControls&, int voiceIndex, juce::Colour accent);
    void configureFilter(FilterControls&, int voiceIndex, juce::Colour accent);
    void setEffectsView(bool showEffects);
    void setView(bool showEffects, bool showRender);
    void updateEffectControlStates();
    void shufflePattern(const juce::String& parameterID);

    Mode3AudioProcessor& mode3Processor;
    Mode3LookAndFeel lookAndFeel;
    Mode3Waveform waveform;
    Mode3BrandMark brandMark;
    const double brandAnimationStart{juce::Time::getMillisecondCounterHiRes()};
    juce::TextButton loadButton{"Load audio"}, clearAudioButton{"Clear audio"}, playButton{"Play"};
    juce::TextButton captureButton{"Capture"}, cancelCaptureButton{"Cancel capture"};
    juce::TextButton voicesTab{"Voices"}, effectsTab{"Effects"}, renderTab{"Render"};
    std::unique_ptr<Mode3RenderPanel> renderPanel;
    juce::TextButton resetSelectionButton{"Reset selection"}, zoomSelectionButton{"Zoom"}, fullViewButton{"Full view"};
    juce::Label clipLabel, modeLabel, statusLabel, selectionLabel;
    std::array<VoiceControls, 3> voices;
    ScramblerControls linkedScrambler;
    std::array<VoiceEffects, 3> effects;
    juce::Slider master, fade;
    std::unique_ptr<SliderAttachment> masterAttachment, fadeAttachment;
    std::unique_ptr<juce::FileChooser> fileChooser;
    juce::TooltipWindow tooltips{this, 500};
    juce::Rectangle<int> columnHeader, footer, viewBar, linkedScramblerBounds;
    bool effectsView{false}, renderView{false};
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Mode3AudioProcessorEditor)
};
