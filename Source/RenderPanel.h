#pragma once

#include "PluginProcessor.h"

class Mode3RenderedFileTile final : public juce::Component,
                                  public juce::SettableTooltipClient
{
public:
    Mode3RenderedFileTile();
    void setFile(const juce::File&);
    juce::StringArray getDragFiles() const;
    std::function<void(juce::String)> onDragError;
    void paint(juce::Graphics&) override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseEnter(const juce::MouseEvent&) override { repaint(); }
    void mouseExit(const juce::MouseEvent&) override { repaint(); }

private:
    juce::File file, dragFile;
    bool dragStarted{false};
};

class Mode3RenderPanel final : public juce::Component
{
public:
    explicit Mode3RenderPanel(Mode3AudioProcessor&);
    void refresh();
    void paint(juce::Graphics&) override;
    void resized() override;

private:
    void saveOptions();
    void chooseFolder();
    void setupNumber(juce::Slider&, const juce::String& id, double minimum, double maximum, double step);
    Mode3AudioProcessor& processor;
    juce::Slider length, tempo, numerator, crossfadeMs;
    juce::ComboBox unit, denominator;
    juce::ToggleButton crossfade{"Boundary crossfade"};
    juce::Label lengthLabel, tempoLabel, timingLabel, crossfadeLabel, folderLabel, statusLabel;
    juce::TextButton folderButton{"Save folder..."}, renderButton{"Render"}, cancelButton{"Cancel"};
    juce::TextButton previewButton{"Preview"}, revealButton{"Show file"};
    Mode3RenderedFileTile dragTile;
    std::unique_ptr<juce::FileChooser> folderChooser;
    mode3::RenderState renderState;
    juce::String dragError;
    bool refreshing{false};
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Mode3RenderPanel)
};
