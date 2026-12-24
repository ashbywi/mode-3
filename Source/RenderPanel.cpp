#include "RenderPanel.h"
#include <cmath>

namespace
{
const juce::Colour accent{0xff7ce7cf}, foreground{0xffe8eeef}, secondary{0xff98a5ad};

void labelStyle(juce::Label& label)
{
    label.setFont(juce::Font(juce::FontOptions(11.0f)));
    label.setColour(juce::Label::textColourId, secondary);
    label.setBorderSize(juce::BorderSize<int>(0));
}
}

Mode3RenderedFileTile::Mode3RenderedFileTile()
{
    setComponentID("render.drag");
    setName("Drag rendered audio");
    setTooltip("Drag the finished WAV onto an audio track in your DAW. The saved original stays in your render folder.");
}

void Mode3RenderedFileTile::setFile(const juce::File& newFile)
{
    if (file == newFile)
        return;
    file = newFile;
    setMouseCursor(file == juce::File{} ? juce::MouseCursor::NormalCursor : juce::MouseCursor::DraggingHandCursor);
    repaint();
}

juce::StringArray Mode3RenderedFileTile::getDragFiles() const
{
    return file.existsAsFile() ? juce::StringArray{file.getFullPathName()} : juce::StringArray{};
}

void Mode3RenderedFileTile::mouseDown(const juce::MouseEvent& event)
{
    dragStarted = false;
    dragFile = event.mods.isLeftButtonDown() ? file : juce::File{};
}

void Mode3RenderedFileTile::mouseDrag(const juce::MouseEvent& event)
{
    if (dragStarted || event.getDistanceFromDragStart() < 6 || dragFile == juce::File{})
        return;
    dragStarted = true;
    if (!dragFile.existsAsFile())
    {
        if (onDragError)
            onDragError("The rendered WAV has moved or is missing. Render again to create a new file.");
        return;
    }
    // Copy-only export: the DAW must not move away the permanent original.
    if (!juce::DragAndDropContainer::performExternalDragDropOfFiles({dragFile.getFullPathName()}, false, this)
        && onDragError)
        onDragError("Could not start the drag. Choose Show file and drag the WAV from its folder.");
}

void Mode3RenderedFileTile::paint(juce::Graphics& g)
{
    const auto ready = file != juce::File{};
    const auto bounds = getLocalBounds().toFloat().reduced(0.5f);
    g.setColour(ready ? accent.withAlpha(isMouseOver() ? 0.13f : 0.07f) : juce::Colour{0xff141d22});
    g.fillRoundedRectangle(bounds, 6.0f);
    g.setColour(ready ? accent.withAlpha(0.55f) : secondary.withAlpha(0.2f));
    g.drawRoundedRectangle(bounds, 6.0f, 1.0f);
    for (int row = 0; row < 3; ++row)
        for (int column = 0; column < 2; ++column)
            g.fillEllipse(14.0f + 6.0f * column, 15.0f + 7.0f * row, 2.5f, 2.5f);
    g.setColour(ready ? foreground : secondary);
    g.setFont(juce::Font(juce::FontOptions(13.0f, juce::Font::bold)));
    g.drawText(ready ? "Drag rendered audio" : "Your rendered audio will appear here",
               juce::Rectangle<int>{36, 7, getWidth() - 48, 20}, juce::Justification::centredLeft);
    g.setColour(secondary);
    g.setFont(juce::Font(juce::FontOptions(10.0f)));
    g.drawText(ready ? file.getFileName() : "A stereo WAV ready to drop onto a DAW track",
               juce::Rectangle<int>{36, 28, getWidth() - 48, 16}, juce::Justification::centredLeft, true);
}

Mode3RenderPanel::Mode3RenderPanel(Mode3AudioProcessor& p) : processor(p)
{
    setComponentID("render.panel");
    for (auto* component : std::initializer_list<juce::Component*>{
        &length, &tempo, &numerator, &crossfadeMs, &unit, &denominator, &crossfade,
        &lengthLabel, &tempoLabel, &timingLabel, &crossfadeLabel, &folderLabel, &statusLabel,
        &folderButton, &renderButton, &cancelButton, &previewButton, &revealButton, &dragTile})
        addAndMakeVisible(component);
    setupNumber(length, "render.length", 0.1, 300.0, 0.1);
    setupNumber(tempo, "render.tempo", 20.0, 400.0, 0.1);
    setupNumber(numerator, "render.numerator", 1.0, 32.0, 1.0);
    length.setTooltip("Output length. Bars use the tempo and time signature shown here, captured when you render.");
    tempo.setTooltip("Tempo for rendering bars. Uses the DAW tempo when supplied; otherwise enter it here.");
    numerator.setTooltip("Beats per bar for manual timing. DAW time signature is used when available.");
    unit.setComponentID("render.unit");
    unit.setName("Render length unit");
    unit.addItem("Seconds", 1);
    unit.addItem("Bars", 2);
    denominator.setComponentID("render.denominator");
    denominator.setName("Time signature beat unit");
    for (const auto value : {1, 2, 4, 8, 16, 32})
        denominator.addItem("/ " + juce::String(value), value);
    denominator.setTooltip("Beat unit of the time signature. DAW timing is used when available.");
    crossfade.setComponentID("render.crossfade");
    crossfade.setName("Render loop boundary crossfade");
    crossfade.setColour(juce::ToggleButton::tickColourId, accent);
    crossfade.setTooltip("Blend a short continuation of the ending into the start. "
                         "Keeps the exact output length and softens the join when the rendered file loops.");
    crossfadeMs.setComponentID("render.crossfadeMs");
    crossfadeMs.setName("Render boundary crossfade duration");
    crossfadeMs.setSliderStyle(juce::Slider::LinearHorizontal);
    crossfadeMs.setTextBoxStyle(juce::Slider::TextBoxRight, false, 62, 28);
    crossfadeMs.setRange(1.0, 200.0, 1.0);
    crossfadeMs.setTextValueSuffix(" ms");
    crossfadeMs.setColour(juce::Slider::thumbColourId, accent);
    crossfadeMs.setColour(juce::Slider::textBoxTextColourId, foreground);
    crossfadeMs.setColour(juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
    crossfadeMs.setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    crossfadeMs.setTooltip("Join crossfade duration, limited to half the rendered file for very short exports.");
    for (auto* label : {&lengthLabel, &tempoLabel, &timingLabel, &crossfadeLabel, &folderLabel, &statusLabel})
        labelStyle(*label);
    lengthLabel.setText("Length", juce::dontSendNotification);
    tempoLabel.setText("BPM", juce::dontSendNotification);
    crossfadeLabel.setText("Softens the file join; preserves the render length.", juce::dontSendNotification);
    folderLabel.setComponentID("render.folderPath");
    statusLabel.setComponentID("render.status");
    statusLabel.setMinimumHorizontalScale(0.85f);
    renderButton.setComponentID("render.start");
    cancelButton.setComponentID("render.cancel");
    folderButton.setComponentID("render.folder");
    previewButton.setComponentID("render.preview");
    revealButton.setComponentID("render.reveal");
    renderButton.setColour(juce::TextButton::buttonColourId, accent);
    renderButton.setColour(juce::TextButton::textColourOffId, juce::Colour{0xff171b20});
    renderButton.setTooltip("Render a fixed snapshot of the selected fragment and current voice/effect settings. "
                            "Playback starts at the fragment's beginning. Automation movements are not captured.");
    previewButton.setTooltip("Audition the last rendered WAV once through this track, replacing the live loop. "
                             "If your DAW is silent while stopped, start its transport. Changes to controls do not affect this snapshot.");
    revealButton.setTooltip("Show the permanent rendered WAV in its folder.");
    folderButton.setTooltip("Choose where completed renders are kept. Existing WAV files are never overwritten or deleted.");
    length.onValueChange = tempo.onValueChange = numerator.onValueChange = crossfadeMs.onValueChange
        = [this] { saveOptions(); };
    crossfade.onClick = [this] { saveOptions(); };
    denominator.onChange = [this] { saveOptions(); };
    unit.onChange = [this]
    {
        if (refreshing)
            return;
        auto options = processor.getRenderOptions();
        options.unit = unit.getSelectedId() == 2 ? mode3::RenderOptions::Unit::bars : mode3::RenderOptions::Unit::seconds;
        options.length = unit.getSelectedId() == 2 ? 4.0 : 10.0;
        processor.setRenderOptions(options);
        refresh();
    };
    renderButton.onClick = [this]
    {
        saveOptions();
        dragError.clear();
        processor.startRender();
        refresh();
    };
    cancelButton.onClick = [this] { processor.cancelRender(); refresh(); };
    folderButton.onClick = [this] { chooseFolder(); };
    previewButton.onClick = [this]
    {
        dragError.clear();
        if (processor.isRenderPreviewPlaying())
            processor.stopRenderPreview();
        else
            processor.startRenderPreview();
        refresh();
    };
    revealButton.onClick = [this]
    {
        const auto file = processor.getRenderState().file;
        if (file.existsAsFile())
            file.revealToUser();
        else
            dragError = "The rendered WAV has moved or is missing. Render again to create a new file.";
        refresh();
    };
    dragTile.onDragError = [this](juce::String error) { dragError = std::move(error); refresh(); };
    refresh();
}

void Mode3RenderPanel::setupNumber(juce::Slider& slider, const juce::String& id,
                                  double minimum, double maximum, double step)
{
    slider.setComponentID(id);
    slider.setName(id.fromFirstOccurrenceOf(".", false, false));
    slider.setSliderStyle(juce::Slider::IncDecButtons);
    slider.setTextBoxStyle(juce::Slider::TextBoxLeft, false, 66, 28);
    slider.setRange(minimum, maximum, step);
    slider.setColour(juce::Slider::textBoxTextColourId, foreground);
    slider.setColour(juce::Slider::textBoxBackgroundColourId, juce::Colour{0xff151d23});
    slider.setColour(juce::Slider::textBoxOutlineColourId, juce::Colour{0xff3b4750});
}

void Mode3RenderPanel::saveOptions()
{
    if (refreshing)
        return;
    auto options = processor.getRenderOptions();
    options.unit = unit.getSelectedId() == 2 ? mode3::RenderOptions::Unit::bars : mode3::RenderOptions::Unit::seconds;
    options.length = length.getValue();
    options.boundaryCrossfade = crossfade.getToggleState();
    options.crossfadeMs = crossfadeMs.getValue();
    if (!processor.getRenderTiming().fromHost)
    {
        options.manualBpm = tempo.getValue();
        options.manualNumerator = juce::roundToInt(numerator.getValue());
        options.manualDenominator = denominator.getSelectedId();
    }
    processor.setRenderOptions(options);
    dragError.clear();
    refresh();
}

void Mode3RenderPanel::refresh()
{
    const juce::ScopedValueSetter<bool> guard(refreshing, true);
    const auto options = processor.getRenderOptions();
    const auto timing = processor.getRenderTiming();
    renderState = processor.getRenderState();
    const auto bars = options.unit == mode3::RenderOptions::Unit::bars;
    unit.setSelectedId(bars ? 2 : 1, juce::dontSendNotification);
    if ((length.getMinimum() > 0.2) != bars)
        length.setRange(bars ? 0.25 : 0.1, bars ? 128.0 : 300.0, bars ? 0.25 : 0.1);
    length.setValue(options.length, juce::dontSendNotification);
    const auto minimumTempo = timing.fromHost ? std::min(20.0, timing.bpm) : 20.0;
    const auto maximumTempo = timing.fromHost ? std::max(400.0, timing.bpm) : 400.0;
    if (!juce::exactlyEqual(tempo.getMinimum(), minimumTempo) || !juce::exactlyEqual(tempo.getMaximum(), maximumTempo)
        || !juce::exactlyEqual(tempo.getInterval(), timing.fromHost ? 0.0 : 0.1))
        tempo.setRange(minimumTempo, maximumTempo, timing.fromHost ? 0.0 : 0.1);
    tempo.setNumDecimalPlacesToDisplay(timing.fromHost ? 2 : 1);
    const auto maximumNumerator = timing.fromHost ? std::max(32, timing.numerator) : 32;
    if (!juce::exactlyEqual(numerator.getMaximum(), static_cast<double>(maximumNumerator)))
        numerator.setRange(1.0, maximumNumerator, 1.0);
    if (timing.fromHost && denominator.indexOfItemId(timing.denominator) < 0)
        denominator.addItem("/ " + juce::String(timing.denominator), timing.denominator);
    else if (!timing.fromHost && denominator.getNumItems() > 6)
    {
        denominator.clear(juce::dontSendNotification);
        for (const auto value : {1, 2, 4, 8, 16, 32})
            denominator.addItem("/ " + juce::String(value), value);
    }
    tempo.setValue(timing.bpm, juce::dontSendNotification);
    numerator.setValue(timing.numerator, juce::dontSendNotification);
    denominator.setSelectedId(timing.denominator, juce::dontSendNotification);
    crossfade.setToggleState(options.boundaryCrossfade, juce::dontSendNotification);
    crossfadeMs.setValue(options.crossfadeMs, juce::dontSendNotification);
    timingLabel.setText(timing.fromHost ? "Host timing" : "Manual timing", juce::dontSendNotification);
    const auto source = processor.getDisplayClip();
    const auto capturing = processor.getCaptureState().isActive();
    const auto available = !processor.isARAActive() && !capturing && source != nullptr;
    const auto idle = !renderState.busy;
    for (auto* component : std::initializer_list<juce::Component*>{&length, &unit, &crossfade, &folderButton})
        component->setEnabled(available && idle);
    crossfadeMs.setEnabled(available && idle && options.boundaryCrossfade);
    tempo.setEnabled(available && idle && bars && !timing.fromHost);
    numerator.setEnabled(available && idle && bars && !timing.fromHost);
    denominator.setEnabled(available && idle && bars && !timing.fromHost);
    const auto duration = mode3::OfflineRenderer::durationSeconds(options, timing);
    renderButton.setEnabled(available && idle && std::isfinite(duration) && duration >= 0.1 && duration <= 300.0);
    renderButton.setButtonText(renderState.busy ? "Rendering..." : "Render");
    cancelButton.setEnabled(renderState.busy);
    const auto previewing = processor.isRenderPreviewPlaying();
    previewButton.setEnabled(!processor.isARAActive() && !capturing
        && (previewing || (idle && renderState.file != juce::File{})));
    previewButton.setButtonText(previewing ? "Stop preview" : "Preview");
    revealButton.setEnabled(renderState.file != juce::File{});
    dragTile.setFile(renderState.file);
    const auto folder = processor.getRenderFolder().getFullPathName();
    folderLabel.setText("Save to  " + folder, juce::dontSendNotification);
    folderLabel.setTooltip(folder);
    juce::String status;
    if (processor.isARAActive())
        status = "Load a file in regular AU, VST3, or standalone mode to render.";
    else if (capturing)
        status = "Finish the capture before rendering or previewing audio.";
    else if (dragError.isNotEmpty())
        status = dragError;
    else if (previewing)
        status = "Previewing the saved WAV through this track. Start DAW playback if silent.";
    else if (!renderState.busy && renderState.file == juce::File{} && !available)
        status = "Load audio and select a fragment before rendering.";
    else if (!std::isfinite(duration) || duration < 0.1 || duration > 300.0)
        status = "Choose a render length between 0.1 and 300 seconds.";
    else
        status = renderState.message;
    statusLabel.setText(status, juce::dontSendNotification);
    statusLabel.setTooltip(status);
    repaint();
}

void Mode3RenderPanel::chooseFolder()
{
    folderChooser = std::make_unique<juce::FileChooser>("Choose a permanent folder for Mode3 renders",
                                                       processor.getRenderFolder());
    const juce::Component::SafePointer<Mode3RenderPanel> safeThis(this);
    folderChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
        [safeThis](const juce::FileChooser& chooser)
        {
            if (safeThis != nullptr && chooser.getResult().isDirectory())
            {
                safeThis->processor.setRenderFolder(chooser.getResult());
                safeThis->refresh();
            }
        });
}

void Mode3RenderPanel::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat().reduced(0.5f);
    g.setGradientFill(juce::ColourGradient(juce::Colour{0xff293239}, 0, 0,
                                          juce::Colour{0xff1c232a}, 0, static_cast<float>(getHeight()), false));
    g.fillRoundedRectangle(bounds, 8.0f);
    g.setColour(secondary.withAlpha(0.18f));
    g.drawRoundedRectangle(bounds, 8.0f, 1.0f);
    g.setFont(juce::Font(juce::FontOptions(10.0f, juce::Font::bold)));
    g.setColour(accent);
    g.drawText("RENDER A SHARED LOOP", juce::Rectangle<int>{18, 9, 210, 20}, juce::Justification::centredLeft);
    const auto duration = mode3::OfflineRenderer::durationSeconds(processor.getRenderOptions(), processor.getRenderTiming());
    g.setColour(secondary);
    g.drawText((std::isfinite(duration) ? juce::String(duration, 3) + " s  /  " : juce::String{})
                  + "STEREO WAV  /  32-BIT FLOAT", juce::Rectangle<int>{250, 9, getWidth() - 268, 20},
                  juce::Justification::centredRight);
    if (renderState.busy)
    {
        g.setColour(accent.withAlpha(0.15f));
        g.fillRect(18.0f, 192.0f, static_cast<float>(getWidth() - 36), 2.0f);
        g.setColour(accent);
        g.fillRect(18.0f, 192.0f, static_cast<float>(getWidth() - 36)
            * static_cast<float>(juce::jlimit(0.0, 1.0, renderState.progress)), 2.0f);
    }
}

void Mode3RenderPanel::resized()
{
    auto row = juce::Rectangle<int>{18, 38, getWidth() - 36, 30};
    lengthLabel.setBounds(row.removeFromLeft(44));
    length.setBounds(row.removeFromLeft(104));
    row.removeFromLeft(8);
    unit.setBounds(row.removeFromLeft(106));
    row.removeFromLeft(24);
    tempoLabel.setBounds(row.removeFromLeft(32));
    tempo.setBounds(row.removeFromLeft(108));
    row.removeFromLeft(12);
    numerator.setBounds(row.removeFromLeft(100));
    row.removeFromLeft(6);
    denominator.setBounds(row.removeFromLeft(80));
    row.removeFromLeft(12);
    timingLabel.setBounds(row);
    row = {18, 79, getWidth() - 36, 30};
    crossfade.setBounds(row.removeFromLeft(178));
    crossfadeMs.setBounds(row.removeFromLeft(174));
    row.removeFromLeft(22);
    crossfadeLabel.setBounds(row);
    row = {18, 117, getWidth() - 36, 28};
    folderButton.setBounds(row.removeFromRight(118));
    row.removeFromRight(14);
    folderLabel.setBounds(row);
    row = {18, 156, getWidth() - 36, 30};
    renderButton.setBounds(row.removeFromLeft(110));
    row.removeFromLeft(8);
    cancelButton.setBounds(row.removeFromLeft(76));
    row.removeFromLeft(16);
    statusLabel.setBounds(row);
    row = {18, 203, getWidth() - 36, 52};
    revealButton.setBounds(row.removeFromRight(94).withHeight(32).translated(0, 10));
    row.removeFromRight(8);
    previewButton.setBounds(row.removeFromRight(110).withHeight(32).translated(0, 10));
    row.removeFromRight(14);
    dragTile.setBounds(row);
}
