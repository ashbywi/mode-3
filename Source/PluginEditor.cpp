#include "PluginEditor.h"
#include "RenderPanel.h"
#include <algorithm>
#include <cmath>

namespace
{
const juce::Colour background{0xff171b20};
const juce::Colour panel{0xff262b31};
const juce::Colour text{0xffe8eeef};
const juce::Colour muted{0xff98a5ad};
const std::array<juce::Colour, 3> voiceColours{
    juce::Colour{0xff7ce7cf}, juce::Colour{0xfff5b786}, juce::Colour{0xffbaa7ef}};
constexpr std::array<double, 9> pitchDetents{-24.0, -19.0, -12.0, -7.0, 0.0, 7.0, 12.0, 19.0, 24.0};

juce::String scramblerID(int voiceIndex, const juce::String& part)
{
    return voiceIndex < 0
        ? "scramble." + (part == "On" ? juce::String{"link"} : part.substring(0, 1).toLowerCase() + part.substring(1))
        : Mode3AudioProcessor::voiceID(voiceIndex, "scramble" + part);
}

void formatPercent(juce::Slider& slider)
{
    slider.textFromValueFunction = [](double value) { return juce::String(juce::roundToInt(value * 100.0)) + "%"; };
    slider.valueFromTextFunction = [](const juce::String& value) { return value.getDoubleValue() / 100.0; };
    slider.updateText();
}

void drawText(juce::Graphics& g, const juce::String& value, juce::Rectangle<int> bounds,
              float size, juce::Colour colour, bool bold = false)
{
    g.setColour(colour);
    g.setFont(juce::Font(juce::FontOptions(size, bold ? juce::Font::bold : juce::Font::plain)));
    g.drawText(value, bounds, juce::Justification::centredLeft, true);
}

void drawRaisedSurface(juce::Graphics& g, juce::Rectangle<float> bounds,
                       juce::Colour top, juce::Colour bottom, float radius)
{
    g.setColour(juce::Colours::black.withAlpha(0.25f));
    g.fillRoundedRectangle(bounds.translated(0.0f, 2.0f), radius);
    g.setGradientFill(juce::ColourGradient(top, bounds.getX(), bounds.getY(),
                                          bottom, bounds.getX(), bounds.getBottom(), false));
    g.fillRoundedRectangle(bounds, radius);
    g.setColour(juce::Colours::black.withAlpha(0.6f));
    g.drawRoundedRectangle(bounds.reduced(0.5f), radius, 1.0f);
    g.setColour(juce::Colours::white.withAlpha(0.08f));
    g.drawRoundedRectangle(bounds.reduced(1.5f), radius - 1.0f, 1.0f);
    g.setColour(juce::Colours::white.withAlpha(0.08f));
    g.drawHorizontalLine(juce::roundToInt(bounds.getY() + 1.5f),
                         bounds.getX() + radius, bounds.getRight() - radius);
}

void drawRecess(juce::Graphics& g, juce::Rectangle<float> bounds, float radius)
{
    g.setColour(juce::Colours::white.withAlpha(0.055f));
    g.fillRoundedRectangle(bounds.translated(0.0f, 1.0f), radius);
    g.setGradientFill(juce::ColourGradient(juce::Colour{0xff080d11}, bounds.getX(), bounds.getY(),
                                          juce::Colour{0xff141b20}, bounds.getX(), bounds.getBottom(), false));
    g.fillRoundedRectangle(bounds, radius);
    g.setColour(juce::Colour{0xff070a0d});
    g.drawRoundedRectangle(bounds.reduced(0.5f), radius, 1.0f);
    g.setColour(juce::Colours::black.withAlpha(0.3f));
    g.drawRoundedRectangle(bounds.reduced(1.5f), radius - 1.0f, 2.0f);
}

void drawFocus(juce::Graphics& g, juce::Rectangle<float> bounds)
{
    g.setColour(voiceColours[0].withAlpha(0.8f));
    g.drawRoundedRectangle(bounds.reduced(0.5f), 6.0f, 1.0f);
}

juce::String positionText(double seconds)
{
    const auto tenths = static_cast<int64_t>(std::llround(seconds * 10.0));
    const auto minutes = tenths / 600;
    const auto remainder = juce::String(static_cast<double>(tenths % 600) / 10.0, 1).paddedLeft('0', 4);
    return juce::String(minutes) + ":" + remainder;
}
}

Mode3PitchSlider::Mode3PitchSlider()
{
    setSliderStyle(juce::Slider::RotaryVerticalDrag);
    setTextBoxStyle(juce::Slider::TextBoxRight, false, 86, 24);
    setRange(-24.0, 24.0, 0.0);
    setRotaryParameters(juce::MathConstants<float>::pi * 1.25f,
                        juce::MathConstants<float>::pi * 2.75f, true);
    setMouseDragSensitivity(360);
    // JUCE's velocity drag preserves position when switching modifiers. Shift
    // offers fine motion without the pitch jumping as a drag changes modes.
    setVelocityBasedMode(false);
    setVelocityModeParameters(0.18, 1, 0.0, true, juce::ModifierKeys::shiftModifier);
    setWantsKeyboardFocus(true);
    setScrollWheelEnabled(true);
}

void Mode3PitchSlider::setSemitoneMode(bool enabled)
{
    if (semitoneMode == enabled)
        return;
    semitoneMode = enabled;
    updateText();
    repaint();
}

double Mode3PitchSlider::getEffectiveValue() const noexcept
{
    return mode3::effectivePitchSemitones(getValue(), semitoneMode);
}

double Mode3PitchSlider::snapValue(double attemptedValue, DragMode dragMode)
{
    // A click alone should not discard a fine value retained beneath Semitone
    // mode; only an actual edit should replace it.
    if (mouseDownInProgress)
        return attemptedValue;
    if (semitoneMode)
        return mode3::effectivePitchSemitones(attemptedValue, true);
    if (dragMode != notDragging && !fineDrag)
        for (const auto detent : pitchDetents)
            if (std::abs(attemptedValue - detent) <= 0.15)
                return detent;
    return attemptedValue;
}

void Mode3PitchSlider::mouseDown(const juce::MouseEvent& event)
{
    fineDrag = event.mods.isShiftDown();
    const juce::ScopedValueSetter<bool> guard(mouseDownInProgress, true);
    juce::Slider::mouseDown(event);
}

void Mode3PitchSlider::mouseDrag(const juce::MouseEvent& event)
{
    fineDrag = event.mods.isShiftDown();
    juce::Slider::mouseDrag(event);
}

void Mode3PitchSlider::mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel)
{
    if (semitoneMode)
    {
        if (!isEnabled() || !isScrollWheelEnabled() || event.mods.isAnyMouseButtonDown()
            || event.eventTime == lastSteppedWheelEventTime)
            return;
        lastSteppedWheelEventTime = event.eventTime;
        const auto amount = (std::abs(wheel.deltaX) > std::abs(wheel.deltaY) ? -wheel.deltaX : wheel.deltaY)
            * (wheel.isReversed ? -1.0f : 1.0f);
        if (std::abs(amount) < 0.000001f)
            return;
        hideTextBox(false);
        // Step from the audible integer, not a retained fractional raw value.
        // This also prevents crossing +/-0.5 from skipping the zero step.
        const auto next = juce::jlimit(getMinimum(), getMaximum(),
                                      getEffectiveValue() + (amount > 0.0f ? 1.0 : -1.0));
        if (gestureParameter != nullptr)
            gestureParameter->beginChangeGesture();
        setValue(next, juce::sendNotificationSync);
        if (gestureParameter != nullptr)
            gestureParameter->endChangeGesture();
        return;
    }
    auto scaledWheel = wheel;
    const auto scale = event.mods.isShiftDown() ? 0.025f : 0.25f;
    scaledWheel.deltaX *= scale;
    scaledWheel.deltaY *= scale;
    juce::Slider::mouseWheelMove(event, scaledWheel);
}

bool Mode3PitchSlider::keyPressed(const juce::KeyPress& key)
{
    const auto keyCode = key.getKeyCode();
    const auto up = keyCode == juce::KeyPress::upKey || keyCode == juce::KeyPress::rightKey;
    const auto down = keyCode == juce::KeyPress::downKey || keyCode == juce::KeyPress::leftKey;
    if (!isEnabled() || (!up && !down)
        || key.getModifiers().isCtrlDown() || key.getModifiers().isAltDown()
        || key.getModifiers().isCommandDown())
        return juce::Slider::keyPressed(key);
    const auto step = semitoneMode ? 1.0 : key.getModifiers().isShiftDown() ? 0.01 : 0.1;
    const auto next = juce::jlimit(getMinimum(), getMaximum(), getEffectiveValue() + (up ? step : -step));
    if (gestureParameter != nullptr)
        gestureParameter->beginChangeGesture();
    setValue(next, juce::sendNotificationSync);
    if (gestureParameter != nullptr)
        gestureParameter->endChangeGesture();
    return true;
}

void Mode3LookAndFeel::drawButtonBackground(juce::Graphics& g, juce::Button& button,
                                           const juce::Colour& colour, bool hover, bool down)
{
    const auto bounds = button.getLocalBounds().toFloat().reduced(1.0f, 2.0f);
    const auto active = button.getToggleState();
    auto base = active ? button.findColour(juce::TextButton::buttonOnColourId) : colour;
    if (!button.isEnabled())
        base = base.interpolatedWith(background, 0.7f);
    if (hover && button.isEnabled())
        base = base.brighter(0.12f);
    drawRaisedSurface(g, bounds.translated(0.0f, down ? 1.0f : 0.0f),
                       down ? base.darker(0.12f) : base.brighter(0.12f), base.darker(0.2f), 6.0f);
    if (button.hasKeyboardFocus(true))
        drawFocus(g, button.getLocalBounds().toFloat());
}

void Mode3LookAndFeel::drawButtonText(juce::Graphics& g, juce::TextButton& button, bool, bool down)
{
    g.setFont(juce::Font(juce::FontOptions(13.0f, juce::Font::bold)));
    g.setColour(button.isEnabled()
        ? button.findColour(button.getToggleState() ? juce::TextButton::textColourOnId
                                                    : juce::TextButton::textColourOffId)
        : muted.withAlpha(0.8f));
    const auto padding = button.getWidth() <= 30 ? 1 : 6;
    g.drawText(button.getButtonText(), button.getLocalBounds().reduced(padding, 0).translated(0, down ? 1 : 0),
               juce::Justification::centred);
}

void Mode3LookAndFeel::drawToggleButton(juce::Graphics& g, juce::ToggleButton& button, bool hover, bool down)
{
    const auto active = button.getToggleState();
    const auto accent = button.findColour(juce::ToggleButton::tickColourId);
    const auto alpha = button.isEnabled() ? 1.0f : 0.4f;
    const auto y = static_cast<float>(button.getHeight()) * 0.5f;
    const juce::Rectangle<float> well{2.0f, y - 10.0f, 33.0f, 20.0f};
    drawRecess(g, well, 5.0f);
    if (active)
    {
        g.setColour(accent.withAlpha(0.15f * alpha));
        g.fillRoundedRectangle(well.reduced(2.0f), 3.0f);
        g.setColour(accent.withAlpha(0.8f * alpha));
        g.fillRoundedRectangle(6.0f, y - 3.0f, 3.0f, 6.0f, 1.0f);
    }
    auto rocker = juce::Rectangle<float>{active ? 18.0f : 5.0f, y - 7.0f, 13.0f, 14.0f};
    const auto capColour = (active ? accent.darker(0.2f) : juce::Colour{0xff636d76})
        .withMultipliedAlpha(alpha);
    drawRaisedSurface(g, rocker.translated(0.0f, down ? 1.0f : 0.0f),
                       hover ? capColour.brighter(0.15f) : capColour, capColour.darker(0.45f), 3.0f);
    drawText(g, button.getButtonText(), {43, 0, button.getWidth() - 43, button.getHeight()},
              12.0f, (active ? text : muted).withMultipliedAlpha(alpha));
    if (button.hasKeyboardFocus(true))
        drawFocus(g, button.getLocalBounds().toFloat());
}

void Mode3LookAndFeel::drawComboBox(juce::Graphics& g, int width, int height, bool,
                                   int, int, int, int, juce::ComboBox& box)
{
    drawRecess(g, juce::Rectangle<float>{1.0f, 2.0f, static_cast<float>(width - 2),
                                        static_cast<float>(height - 4)}, 5.0f);
    g.setColour(muted.withMultipliedAlpha(box.isEnabled() ? 1.0f : 0.4f));
    juce::Path chevron;
    const auto cx = static_cast<float>(width - 17);
    const auto cy = static_cast<float>(height) * 0.5f;
    chevron.startNewSubPath(cx - 4.0f, cy - 2.0f);
    chevron.lineTo(cx, cy + 2.0f);
    chevron.lineTo(cx + 4.0f, cy - 2.0f);
    g.strokePath(chevron, juce::PathStrokeType(1.5f));
    if (box.hasKeyboardFocus(true))
        drawFocus(g, box.getLocalBounds().toFloat());
}

juce::Font Mode3LookAndFeel::getComboBoxFont(juce::ComboBox&)
{
    return juce::Font(juce::FontOptions(14.0f));
}

void Mode3LookAndFeel::positionComboBoxText(juce::ComboBox& box, juce::Label& label)
{
    label.setBounds(12, 1, box.getWidth() - 40, box.getHeight() - 2);
    label.setFont(getComboBoxFont(box));
}

void Mode3LookAndFeel::drawLinearSlider(juce::Graphics& g, int x, int y, int width, int height,
                                       float sliderPos, float, float, juce::Slider::SliderStyle,
                                       juce::Slider& slider)
{
    const auto centreY = static_cast<float>(y) + static_cast<float>(height) * 0.5f;
    const auto left = static_cast<float>(x);
    const auto right = static_cast<float>(x + width);
    const auto accent = slider.findColour(juce::Slider::thumbColourId)
        .withMultipliedAlpha(slider.isEnabled() ? 1.0f : 0.4f);
    drawRecess(g, {left, centreY - 4.0f, static_cast<float>(width), 8.0f}, 3.0f);
    const auto origin = slider.getMinimum() < 0.0 && slider.getMaximum() == 1.0
        ? left + static_cast<float>(width) * 0.5f : left;
    g.setColour(accent.withAlpha(0.5f));
    g.fillRoundedRectangle(std::min(origin, sliderPos), centreY - 1.5f,
                           std::max(0.0f, std::abs(sliderPos - origin)), 3.0f, 1.5f);
    g.setColour(juce::Colour{0xff56616b});
    for (int tick = 0; tick <= 4; ++tick)
    {
        const auto tx = left + (right - left) * static_cast<float>(tick) / 4.0f;
        g.drawVerticalLine(juce::roundToInt(tx), centreY + 9.0f, centreY + 11.0f);
    }
    const juce::Rectangle<float> cap{sliderPos - 6.0f, centreY - 10.0f, 12.0f, 20.0f};
    drawRaisedSurface(g, cap, juce::Colour{0xff727f88}, juce::Colour{0xff303a43}, 3.0f);
    g.setColour(accent.withAlpha(0.15f));
    g.fillRoundedRectangle(cap.reduced(2.0f), 2.0f);
    g.setColour(accent);
    g.fillRoundedRectangle(sliderPos - 3.5f, centreY - 1.0f, 7.0f, 2.0f, 1.0f);
    if (slider.hasKeyboardFocus(false))
        drawFocus(g, slider.getLocalBounds().toFloat());
}

juce::Slider::SliderLayout Mode3LookAndFeel::getSliderLayout(juce::Slider& slider)
{
    if (dynamic_cast<Mode3PitchSlider*>(&slider) == nullptr)
        return juce::LookAndFeel_V4::getSliderLayout(slider);
    juce::Slider::SliderLayout layout;
    const auto diameter = std::min(64, slider.getHeight());
    layout.sliderBounds = {0, (slider.getHeight() - diameter) / 2, diameter, diameter};
    layout.textBoxBounds = {diameter + 6, 6, std::max(0, slider.getWidth() - diameter - 6), 25};
    return layout;
}

void Mode3LookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                                      float sliderPos, float startAngle, float endAngle,
                                      juce::Slider& slider)
{
    const auto* pitch = dynamic_cast<Mode3PitchSlider*>(&slider);
    if (pitch == nullptr)
    {
        juce::LookAndFeel_V4::drawRotarySlider(g, x, y, width, height, sliderPos, startAngle, endAngle, slider);
        return;
    }
    const auto centre = juce::Point<float>{static_cast<float>(x) + static_cast<float>(width) * 0.5f,
                                          static_cast<float>(y) + static_cast<float>(height) * 0.5f};
    const auto outerRadius = static_cast<float>(std::min(width, height)) * 0.5f - 3.0f;
    const auto capRadius = outerRadius - 9.0f;
    const auto alpha = slider.isEnabled() ? 1.0f : 0.4f;
    const auto accent = slider.findColour(juce::Slider::thumbColourId).withMultipliedAlpha(alpha);
    const auto value = pitch->getEffectiveValue();
    const auto angleFor = [startAngle, endAngle](double semitones)
    {
        return startAngle + static_cast<float>((semitones + 24.0) / 48.0) * (endAngle - startAngle);
    };
    const auto pointAt = [centre](float radius, float angle)
    {
        return centre + juce::Point<float>{std::sin(angle) * radius, -std::cos(angle) * radius};
    };
    for (const auto semitones : pitchDetents)
    {
        const auto angle = angleFor(semitones);
        const auto highlighted = std::abs(value - semitones) < 0.16;
        const auto isZero = std::abs(semitones) < 0.001;
        g.setColour(highlighted ? accent : muted.withAlpha(isZero ? 0.9f : 0.55f));
        const auto length = isZero ? 6.0f : 4.0f;
        g.drawLine(juce::Line<float>{pointAt(outerRadius - length, angle), pointAt(outerRadius, angle)},
                   highlighted ? 1.8f : 1.0f);
    }
    const auto angle = angleFor(value);
    juce::Path arc;
    const auto zeroAngle = angleFor(0.0);
    arc.addCentredArc(centre.x, centre.y, capRadius + 3.0f, capRadius + 3.0f,
                     0.0f, std::min(zeroAngle, angle), std::max(zeroAngle, angle), true);
    g.setColour(accent.withAlpha(0.5f));
    g.strokePath(arc, juce::PathStrokeType(1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    const auto cap = juce::Rectangle<float>{capRadius * 2.0f, capRadius * 2.0f}.withCentre(centre);
    g.setColour(juce::Colours::black.withAlpha(0.5f));
    g.fillEllipse(cap.expanded(2.0f).translated(0.0f, 2.0f));
    g.setGradientFill(juce::ColourGradient(juce::Colour{0xff69737d}, centre.x, cap.getY(),
                                          juce::Colour{0xff141b21}, centre.x, cap.getBottom(), false));
    g.fillEllipse(cap);
    g.setColour(juce::Colours::black.withAlpha(0.85f));
    g.drawEllipse(cap, 1.0f);
    g.setColour(juce::Colours::white.withAlpha(0.14f));
    g.drawEllipse(cap.reduced(1.6f), 1.0f);
    const auto inner = cap.reduced(4.0f);
    g.setGradientFill(juce::ColourGradient(juce::Colour{0xff414c56}, centre.x, inner.getY(),
                                          juce::Colour{0xff242d35}, centre.x, inner.getBottom(), false));
    g.fillEllipse(inner);
    g.setColour(accent);
    g.drawLine(juce::Line<float>{pointAt(capRadius * 0.38f, angle), pointAt(capRadius - 4.0f, angle)}, 2.3f);
    if (slider.hasKeyboardFocus(false))
    {
        g.setColour(accent.withAlpha(0.8f));
        g.drawEllipse(cap.expanded(2.5f), 1.0f);
    }
}

Mode3Waveform::Mode3Waveform()
{
    setComponentID("waveform");
    setName("Shared loop waveform");
    setWantsKeyboardFocus(true);
    setTooltip("Drag to select a loop for all three voices. Drag an edge to resize, or inside to move. "
               "Shift-drag makes a new selection. Release to apply; Escape cancels.");
}

juce::Rectangle<float> Mode3Waveform::getPlotBounds() const noexcept
{
    return {23.0f, 42.0f, static_cast<float>(std::max(1, getWidth() - 46)),
            static_cast<float>(std::max(1, getHeight() - 80))};
}

double Mode3Waveform::sourcePosition(float x) const noexcept
{
    const auto plot = getPlotBounds();
    return viewRange.getStart() + viewRange.getLength()
        * juce::jlimit(0.0, 1.0, static_cast<double>((x - plot.getX()) / plot.getWidth()));
}

float Mode3Waveform::plotPosition(double source) const noexcept
{
    const auto plot = getPlotBounds();
    return plot.getX() + plot.getWidth()
        * static_cast<float>((source - viewRange.getStart()) / viewRange.getLength());
}

double Mode3Waveform::minimumSelection() const noexcept
{
    return clip != nullptr && !clip->channels.empty() && !clip->channels.front().empty()
        ? 1.0 / static_cast<double>(clip->channels.front().size()) : 1.0;
}

bool Mode3Waveform::hasSelection() const noexcept
{
    return selection.getStart() > 0.0 || selection.getEnd() < 1.0;
}

void Mode3Waveform::setClip(std::shared_ptr<const mode3::Clip> newClip)
{
    if (clip == newClip)
        return;
    clip = std::move(newClip);
    drag = Drag::none;
    selection = viewRange = {0.0, 1.0};
    rebuildPeaks();
}

void Mode3Waveform::rebuildPeaks()
{
    peaks.clear();
    if (clip != nullptr && !clip->channels.empty() && !clip->channels.front().empty())
    {
        const auto sampleCount = clip->channels.front().size();
        const auto firstFrame = std::min(sampleCount - 1,
            static_cast<size_t>(std::floor(viewRange.getStart() * static_cast<double>(sampleCount))));
        const auto endFrame = std::min(sampleCount,
            static_cast<size_t>(std::ceil(viewRange.getEnd() * static_cast<double>(sampleCount))));
        const auto visibleFrames = std::max<size_t>(1, endFrame - firstFrame);
        const auto binCount = std::min<size_t>(2048, visibleFrames);
        peaks.resize(binCount);
        for (size_t bin = 0; bin < binCount; ++bin)
        {
            const auto first = firstFrame + bin * visibleFrames / binCount;
            const auto end = firstFrame + (bin + 1) * visibleFrames / binCount;
            auto& peak = peaks[bin];
            for (const auto& channel : clip->channels)
                for (auto sample = first; sample < std::min(end, channel.size()); ++sample)
                {
                    const auto value = std::isfinite(channel[sample]) ? channel[sample] : 0.0f;
                    peak.low = std::min(peak.low, value);
                    peak.high = std::max(peak.high, value);
                }
        }
    }
    repaint();
}

void Mode3Waveform::setSelection(juce::Range<double> range, bool editable)
{
    selectionEditable = editable && clip != nullptr && !peaks.empty();
    if (!selectionEditable)
        drag = Drag::none;
    if (drag != Drag::none)
        return; // The timer must not replace the user's uncommitted drag preview.
    if (!std::isfinite(range.getStart()) || !std::isfinite(range.getEnd()) || range.isEmpty())
        range = {0.0, 1.0};
    range = {juce::jlimit(0.0, 1.0, range.getStart()), juce::jlimit(0.0, 1.0, range.getEnd())};
    if (range.isEmpty())
        range = {0.0, 1.0};
    if (selection != range)
    {
        selection = range;
        repaint();
    }
    if (!selectionEditable)
        setMouseCursor(juce::MouseCursor::NormalCursor);
}

void Mode3Waveform::zoomToSelection()
{
    if (!selectionEditable || drag != Drag::none)
        return;
    const auto width = std::min(1.0, std::max(selection.getLength() * 1.15, minimumSelection() * 32.0));
    const auto centre = (selection.getStart() + selection.getEnd()) * 0.5;
    const auto start = juce::jlimit(0.0, 1.0 - width, centre - width * 0.5);
    viewRange = {start, start + width};
    rebuildPeaks();
}

void Mode3Waveform::showFullSource()
{
    if (drag != Drag::none)
        return;
    viewRange = {0.0, 1.0};
    rebuildPeaks();
}

void Mode3Waveform::mouseDown(const juce::MouseEvent& event)
{
    if (!selectionEditable || !event.mods.isLeftButtonDown() || !getPlotBounds().contains(event.position))
        return;
    if (isShowing())
        grabKeyboardFocus();
    dragAnchor = sourcePosition(event.position.x);
    dragOriginal = selection;
    dragMoved = false;
    const auto startDistance = std::abs(event.position.x - plotPosition(selection.getStart()));
    const auto endDistance = std::abs(event.position.x - plotPosition(selection.getEnd()));
    if (!hasSelection() || event.mods.isShiftDown())
        drag = Drag::create;
    else if (std::min(startDistance, endDistance) <= 7.0f)
        drag = startDistance <= endDistance ? Drag::start : Drag::end;
    else if (selection.contains(dragAnchor))
        drag = Drag::move;
    else
        drag = Drag::create;
}

void Mode3Waveform::mouseDrag(const juce::MouseEvent& event)
{
    if (drag == Drag::none || !selectionEditable)
        return;
    if (!dragMoved && std::abs(event.position.x - plotPosition(dragAnchor)) < 3.0f)
        return;
    dragMoved = true;
    const auto position = sourcePosition(event.position.x);
    const auto minimum = minimumSelection();
    switch (drag)
    {
        case Drag::create:
        {
            const auto start = std::min(1.0 - minimum, std::min(dragAnchor, position));
            selection = {start, std::max(start + minimum, std::max(dragAnchor, position))};
            break;
        }
        case Drag::start:
            selection = {juce::jlimit(0.0, dragOriginal.getEnd() - minimum, position), dragOriginal.getEnd()};
            break;
        case Drag::end:
            selection = {dragOriginal.getStart(), juce::jlimit(dragOriginal.getStart() + minimum, 1.0, position)};
            break;
        case Drag::move:
        {
            const auto start = juce::jlimit(0.0, 1.0 - dragOriginal.getLength(),
                                           dragOriginal.getStart() + position - dragAnchor);
            selection = {start, start + dragOriginal.getLength()};
            break;
        }
        case Drag::none: break;
    }
    repaint();
}

void Mode3Waveform::mouseUp(const juce::MouseEvent& event)
{
    if (drag == Drag::none)
        return;
    mouseDrag(event);
    drag = Drag::none;
    if (dragMoved && selection != dragOriginal && onSelectionChange)
        onSelectionChange(selection);
    updateCursor(event);
}

void Mode3Waveform::updateCursor(const juce::MouseEvent& event)
{
    auto cursor = juce::MouseCursor::NormalCursor;
    if (selectionEditable && getPlotBounds().contains(event.position))
    {
        cursor = juce::MouseCursor::CrosshairCursor;
        if (hasSelection() && !event.mods.isShiftDown())
        {
            if (std::min(std::abs(event.position.x - plotPosition(selection.getStart())),
                         std::abs(event.position.x - plotPosition(selection.getEnd()))) <= 7.0f)
                cursor = juce::MouseCursor::LeftRightResizeCursor;
            else if (selection.contains(sourcePosition(event.position.x)))
                cursor = juce::MouseCursor::DraggingHandCursor;
        }
    }
    setMouseCursor(cursor);
}

void Mode3Waveform::mouseMove(const juce::MouseEvent& event) { updateCursor(event); }
void Mode3Waveform::mouseExit(const juce::MouseEvent&) { setMouseCursor(juce::MouseCursor::NormalCursor); }

bool Mode3Waveform::keyPressed(const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey && drag != Drag::none)
    {
        selection = dragOriginal;
        drag = Drag::none;
        repaint();
        return true;
    }
    return false;
}

void Mode3Waveform::setPositions(std::array<double, 3> newPositions)
{
    positions = newPositions;
    repaint();
}

void Mode3Waveform::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat().reduced(1.0f);
    drawRecess(g, bounds, 10.0f);
    const auto glass = bounds.reduced(5.0f);
    g.setGradientFill(juce::ColourGradient(juce::Colour{0xff132329}, glass.getCentreX(), glass.getY(),
                                          juce::Colour{0xff090f13}, glass.getCentreX(), glass.getBottom(), false));
    g.fillRoundedRectangle(glass, 6.0f);
    const auto plot = getPlotBounds();
    for (int division = 0; division <= 32; ++division)
    {
        const auto x = plot.getX() + plot.getWidth() * static_cast<float>(division) / 32.0f;
        g.setColour(juce::Colours::white.withAlpha(division % 4 == 0 ? 0.075f : 0.025f));
        g.drawVerticalLine(juce::roundToInt(x), plot.getY(), plot.getBottom());
    }
    g.setColour(juce::Colour{0xff294047});
    g.drawHorizontalLine(juce::roundToInt(plot.getCentreY()), plot.getX(), plot.getRight());
    for (const auto fraction : {0.25f, 0.75f})
    {
        g.setColour(juce::Colours::white.withAlpha(0.025f));
        g.drawHorizontalLine(juce::roundToInt(plot.getY() + plot.getHeight() * fraction), plot.getX(), plot.getRight());
    }
    if (peaks.empty())
    {
        g.setColour(text);
        g.setFont(juce::Font(juce::FontOptions(18.0f)));
        g.drawText("Give the voices something to play.", plot.toNearestInt().translated(0, -13),
                   juce::Justification::centred);
        g.setColour(muted);
        g.setFont(juce::Font(juce::FontOptions(12.0f)));
        g.drawText("Drop an audio file here or choose Load audio.",
                   plot.toNearestInt().translated(0, 15), juce::Justification::centred);
        return;
    }

    juce::ColourGradient waveGradient(juce::Colour{0xff9cdbc9}, 0.0f, plot.getY(),
                                      juce::Colour{0xff4a807d}, 0.0f, plot.getBottom(), false);
    waveGradient.addColour(0.5, juce::Colour{0xff80bcb0});
    g.setGradientFill(waveGradient);
    const auto width = std::max(1, juce::roundToInt(plot.getWidth()));
    const auto halfHeight = plot.getHeight() * 0.47f;
    for (int pixel = 0; pixel < width; ++pixel)
    {
        const auto begin = static_cast<size_t>(pixel) * peaks.size() / static_cast<size_t>(width);
        const auto end = std::max(begin + 1,
            static_cast<size_t>(pixel + 1) * peaks.size() / static_cast<size_t>(width));
        float low = 0.0f, high = 0.0f;
        for (auto bin = begin; bin < std::min(end, peaks.size()); ++bin)
        {
            low = std::min(low, peaks[bin].low);
            high = std::max(high, peaks[bin].high);
        }
        g.drawVerticalLine(juce::roundToInt(plot.getX()) + pixel,
            plot.getCentreY() - juce::jlimit(-1.0f, 1.0f, high) * halfHeight,
            plot.getCentreY() - juce::jlimit(-1.0f, 1.0f, low) * halfHeight);
    }

    if (selectionEditable && hasSelection())
    {
        const auto left = juce::jlimit(plot.getX(), plot.getRight(), plotPosition(selection.getStart()));
        const auto right = juce::jlimit(plot.getX(), plot.getRight(), plotPosition(selection.getEnd()));
        g.setColour(juce::Colour{0xff090f13}.withAlpha(0.72f));
        g.fillRect(plot.withRight(left));
        g.fillRect(plot.withX(right).withRight(plot.getRight()));
        const juce::Rectangle<float> selected{left, plot.getY(), right - left, plot.getHeight()};
        const juce::Colour selectionColour{0xffd3e7ee};
        g.setColour(selectionColour.withAlpha(0.09f));
        g.fillRect(selected);
        g.setColour(selectionColour.withAlpha(0.65f));
        g.drawHorizontalLine(juce::roundToInt(plot.getY()), left, right);
        g.drawHorizontalLine(juce::roundToInt(plot.getBottom()), left, right);
        for (const auto boundary : {selection.getStart(), selection.getEnd()})
        {
            if (boundary < viewRange.getStart() || boundary > viewRange.getEnd())
                continue;
            const auto x = plotPosition(boundary);
            g.setColour(selectionColour.withAlpha(0.85f));
            g.fillRect(x - 0.75f, plot.getY(), 1.5f, plot.getHeight());
            g.setColour(selectionColour);
            g.fillRoundedRectangle(x - 3.5f, plot.getCentreY() - 12.0f, 7.0f, 24.0f, 2.5f);
            g.setColour(background.withAlpha(0.75f));
            g.drawVerticalLine(juce::roundToInt(x), plot.getCentreY() - 6.0f, plot.getCentreY() + 6.0f);
        }
    }

    // Keep tags readable when heads coincide, while their beams remain sample-accurate.
    std::array<float, 3> headX{}, tagX{};
    std::array<size_t, 3> order{0, 1, 2};
    for (size_t voice = 0; voice < positions.size(); ++voice)
        headX[voice] = tagX[voice] = juce::jlimit(plot.getX(), plot.getRight(), plotPosition(positions[voice]));
    std::stable_sort(order.begin(), order.end(), [&headX](size_t a, size_t b) { return headX[a] < headX[b]; });
    tagX[order[0]] = std::max(plot.getX(), tagX[order[0]]);
    for (size_t i = 1; i < order.size(); ++i)
        tagX[order[i]] = std::max(tagX[order[i]], tagX[order[i - 1]] + 26.0f);
    tagX[order.back()] = std::min(plot.getRight(), tagX[order.back()]);
    for (size_t i = order.size() - 1; i > 0; --i)
        tagX[order[i - 1]] = std::min(tagX[order[i - 1]], tagX[order[i]] - 26.0f);
    for (size_t voice = 0; voice < positions.size(); ++voice)
    {
        if (positions[voice] < viewRange.getStart() || positions[voice] > viewRange.getEnd())
            continue;
        const auto x = headX[voice];
        const auto accent = voiceColours[voice];
        g.setColour(accent.withAlpha(0.04f));
        g.fillRect(x - 8.0f, plot.getY(), 16.0f, plot.getHeight());
        g.setColour(accent.withAlpha(0.10f));
        g.fillRect(x - 3.0f, plot.getY(), 6.0f, plot.getHeight());
        g.setColour(accent);
        g.fillRect(x - 0.7f, plot.getY(), 1.4f, plot.getHeight());
        g.setColour(accent.withAlpha(0.6f));
        g.drawLine(tagX[voice], 31.0f, x, plot.getY(), 1.0f);
        drawRaisedSurface(g, {tagX[voice] - 10.0f, 11.0f, 20.0f, 20.0f},
                           accent.brighter(0.08f), accent.darker(0.22f), 4.0f);
        g.setColour(background);
        g.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
        g.drawText(juce::String(static_cast<int>(voice + 1)),
                   juce::Rectangle<float>{tagX[voice] - 10.0f, 11.0f, 20.0f, 20.0f},
                   juce::Justification::centred);
    }
    const auto duration = static_cast<double>(clip->channels.front().size()) / clip->sampleRate;
    drawText(g, positionText(viewRange.getStart() * duration), {23, getHeight() - 28, 70, 16}, 10.0f, muted);
    for (size_t voice = 0; voice < positions.size(); ++voice)
    {
        const auto x = getWidth() / 2 - 147 + static_cast<int>(voice) * 106;
        g.setColour(voiceColours[voice]);
        g.fillRoundedRectangle(static_cast<float>(x), static_cast<float>(getHeight() - 22), 4.0f, 4.0f, 2.0f);
        drawText(g, "0" + juce::String(static_cast<int>(voice + 1)), {x + 10, getHeight() - 28, 20, 16},
                  10.0f, voiceColours[voice], true);
        drawText(g, positionText(juce::jlimit(0.0, 1.0, positions[voice]) * duration),
                  {x + 31, getHeight() - 28, 65, 16}, 10.0f, muted);
    }
    g.setColour(muted);
    g.setFont(juce::Font(juce::FontOptions(10.0f)));
    g.drawText(juce::String(viewRange.getEnd() * duration, 2) + " s",
               juce::Rectangle<int>{getWidth() - 105, getHeight() - 28, 82, 16},
               juce::Justification::centredRight);
}

Mode3BrandMark::Mode3BrandMark()
{
    setInterceptsMouseClicks(false, false);
    setAccessible(false);
    juce::GlyphArrangement glyphs;
    glyphs.addFittedText(juce::Font(juce::FontOptions(32.0f, juce::Font::bold)),
                         "3", 6.0f, 6.0f, 34.0f, 39.0f, juce::Justification::centredLeft, 1);
    juce::Path numeral;
    glyphs.createPath(numeral);
    // Cache the outline; each frame only translates this path.
    juce::PathStrokeType(0.9f, juce::PathStrokeType::curved).createStrokedPath(outline, numeral);
}

void Mode3BrandMark::setAnimationTime(double elapsedSeconds)
{
    animationTime = elapsedSeconds;
    repaint();
}

void Mode3BrandMark::paint(juce::Graphics& g)
{
    // Independent, gentle orbits echo the three heads without implying playback
    // status. Opposite signs reverse direction as the outlines separate and align.
    constexpr std::array<double, 3> periods{7.0, -11.0, 15.0};
    constexpr std::array<float, 3> horizontalTravel{2.6f, 3.1f, 3.5f};
    constexpr std::array<float, 3> verticalTravel{2.0f, 2.5f, 2.2f};
    for (size_t voice = 0; voice < voiceColours.size(); ++voice)
    {
        const auto phase = juce::MathConstants<double>::twoPi
            * (animationTime / periods[voice] + static_cast<double>(voice) / 3.0);
        const auto x = horizontalTravel[voice] * static_cast<float>(std::cos(phase));
        const auto y = verticalTravel[voice] * static_cast<float>(std::sin(phase));
        g.setColour(voiceColours[voice].withAlpha(0.9f));
        g.fillPath(outline, juce::AffineTransform::translation(x, y));
    }
}

Mode3AudioProcessorEditor::Mode3AudioProcessorEditor(Mode3AudioProcessor& p)
    : AudioProcessorEditor(p), AudioProcessorEditorARAExtension(&p), mode3Processor(p)
{
    mode3Processor.setARAEditorOpen(true);
    lookAndFeel.setColour(juce::ResizableWindow::backgroundColourId, background);
    lookAndFeel.setColour(juce::ComboBox::backgroundColourId, juce::Colour{0xff141c21});
    lookAndFeel.setColour(juce::ComboBox::outlineColourId, juce::Colour{0xff3c484f});
    lookAndFeel.setColour(juce::ComboBox::textColourId, text);
    lookAndFeel.setColour(juce::PopupMenu::backgroundColourId, panel);
    lookAndFeel.setColour(juce::PopupMenu::textColourId, text);
    lookAndFeel.setColour(juce::PopupMenu::highlightedBackgroundColourId, juce::Colour{0xff36484b});
    lookAndFeel.setColour(juce::TextButton::buttonColourId, juce::Colour{0xff2a353b});
    lookAndFeel.setColour(juce::TextButton::textColourOffId, text);
    lookAndFeel.setColour(juce::ToggleButton::textColourId, text);
    lookAndFeel.setColour(juce::ToggleButton::tickDisabledColourId, muted);
    setLookAndFeel(&lookAndFeel);
    addAndMakeVisible(waveform);
    addAndMakeVisible(brandMark);
    for (auto* button : {&loadButton, &clearAudioButton, &captureButton, &cancelCaptureButton, &playButton,
                         &resetSelectionButton, &zoomSelectionButton, &fullViewButton})
        addAndMakeVisible(button);
    playButton.setColour(juce::TextButton::buttonColourId, voiceColours[0]);
    playButton.setColour(juce::TextButton::textColourOffId, background);
    loadButton.onClick = [this] { chooseAudio(); };
    loadButton.setComponentID("source.load");
    clearAudioButton.setComponentID("source.clear");
    clearAudioButton.onClick = [this] { mode3Processor.clearAudio(); timerCallback(); };
    clearAudioButton.setTooltip("Clear the loaded or captured audio and stop capture or preview. "
                                "Your sound settings and saved audio files are kept.");
    captureButton.setComponentID("capture.start");
    cancelCaptureButton.setComponentID("capture.cancel");
    captureButton.setTooltip("Capture audio from this track. Click Capture, play the passage in your DAW, "
                             "then stop playback or click Stop capture. Effects before Mode3 are included.");
    cancelCaptureButton.setTooltip("Discard this capture and keep the previous source audio.");
    captureButton.onClick = [this]
    {
        if (mode3Processor.getCaptureState().isActive())
            mode3Processor.stopCapture();
        else
            mode3Processor.startCapture();
        timerCallback();
    };
    cancelCaptureButton.onClick = [this] { mode3Processor.cancelCapture(); timerCallback(); };
    playButton.onClick = [this] { mode3Processor.setPreviewPlaying(!mode3Processor.isPreviewPlaying()); };
    loadButton.setTooltip("Load an audio file for standalone or regular plug-in playback. You can also drag a file here.");
    resetSelectionButton.setComponentID("selection.reset");
    zoomSelectionButton.setComponentID("selection.zoom");
    fullViewButton.setComponentID("selection.fullView");
    resetSelectionButton.setTooltip("Loop the entire source again, using all three voices.");
    zoomSelectionButton.setTooltip("Magnify the selected fragment to refine its edges.");
    fullViewButton.setTooltip("Show the entire source without changing the selected loop.");
    waveform.onSelectionChange = [this](juce::Range<double> range)
    {
        mode3Processor.setLoopSelection(range, waveform.getClip());
        timerCallback();
    };
    resetSelectionButton.onClick = [this]
    {
        mode3Processor.resetLoopSelection();
        waveform.showFullSource();
        timerCallback();
    };
    zoomSelectionButton.onClick = [this] { waveform.zoomToSelection(); timerCallback(); };
    fullViewButton.onClick = [this] { waveform.showFullSource(); timerCallback(); };
    for (auto* label : {&clipLabel, &modeLabel, &statusLabel, &selectionLabel})
    {
        addAndMakeVisible(label);
        label->setColour(juce::Label::textColourId, muted);
        label->setFont(juce::Font(juce::FontOptions(11.0f)));
        label->setBorderSize(juce::BorderSize<int>(0));
    }
    clipLabel.setColour(juce::Label::textColourId, text);
    clipLabel.setFont(juce::Font(juce::FontOptions(14.0f, juce::Font::bold)));
    modeLabel.setJustificationType(juce::Justification::centredRight);
    statusLabel.setMinimumHorizontalScale(0.75f);
    selectionLabel.setComponentID("selection.readout");
    selectionLabel.setMinimumHorizontalScale(0.8f);
    selectionLabel.setTooltip("One source fragment shared by all three voices. "
                              "Drag the waveform to select; Shift-drag replaces a selection. Times are in seconds.");

    for (size_t index = 0; index < voices.size(); ++index)
    {
        auto& voice = voices[index];
        const auto voiceIndex = static_cast<int>(index);
        const auto voiceName = "Voice " + juce::String(voiceIndex + 1);
        addAndMakeVisible(voice.pitch);
        voice.pitch.setName(voiceName + " Pitch");
        voice.pitch.setComponentID(Mode3AudioProcessor::voiceID(voiceIndex, "pitch"));
        voice.pitch.setColour(juce::Slider::thumbColourId, voiceColours[index]);
        voice.pitch.setColour(juce::Slider::textBoxBackgroundColourId, juce::Colour{0xff151d23});
        voice.pitch.setColour(juce::Slider::textBoxOutlineColourId, juce::Colour{0xff3b4750});
        voice.pitch.setColour(juce::Slider::textBoxTextColourId, voiceColours[index]);
        voice.pitch.setPopupDisplayEnabled(true, false, this);
        voice.pitch.setTooltip("Drag for continuous pitch; Shift-drag for fine tuning without detents. "
                               "Double-click for 0 st. Arrow keys: 0.1 st; Shift-arrows: 0.01 st. "
                               "Click the readout to type. Semitone mode uses whole steps.");
        addAndMakeVisible(voice.semitone);
        voice.semitone.setClickingTogglesState(true);
        voice.semitone.setName(voiceName + " Semitone");
        voice.semitone.setComponentID(Mode3AudioProcessor::voiceID(voiceIndex, "semitone"));
        voice.semitone.setColour(juce::TextButton::buttonColourId, juce::Colour{0xff252e36});
        voice.semitone.setColour(juce::TextButton::buttonOnColourId, voiceColours[index].darker(0.25f));
        voice.semitone.setColour(juce::TextButton::textColourOffId, muted);
        voice.semitone.setColour(juce::TextButton::textColourOnId, background);
        voice.semitone.setTooltip("On: whole semitone steps. Off: continuous tuning. "
                                 "Your fine value is retained until you adjust pitch.");
        auto* pitchSlider = &voice.pitch;
        auto* semitoneButton = &voice.semitone;
        voice.semitone.onStateChange = [pitchSlider, semitoneButton]
        {
            // The attachment also invokes this for host automation. Update only
            // presentation; no pitch parameter notification or gesture is sent.
            pitchSlider->setSemitoneMode(semitoneButton->getToggleState());
        };
        addAndMakeVisible(voice.reverse);
        voice.reverse.setColour(juce::ToggleButton::tickColourId, voiceColours[index]);
        voice.reverse.setTooltip("Play this voice backward.");
        addAndMakeVisible(voice.mute);
        voice.mute.setClickingTogglesState(true);
        voice.mute.setName("Voice " + juce::String(static_cast<int>(index + 1)) + " Mute");
        voice.mute.setComponentID(Mode3AudioProcessor::voiceID(voiceIndex, "mute"));
        voice.mute.setColour(juce::TextButton::buttonColourId, juce::Colour{0xff2a353b});
        voice.mute.setColour(juce::TextButton::buttonOnColourId, voiceColours[index]);
        voice.mute.setColour(juce::TextButton::textColourOffId, text);
        voice.mute.setColour(juce::TextButton::textColourOnId, background);
        voice.mute.setTooltip("Silence this voice while its playhead keeps running. Its level setting is preserved.");
        auto* muteButton = &voice.mute;
        voice.mute.onStateChange = [muteButton]
        {
            muteButton->setButtonText(muteButton->getToggleState() ? "Muted" : "Mute");
        };
        configureSlider(voice.gain, voiceColours[index]);
        configureSlider(voice.pan, voiceColours[index]);
        voice.gain.setName("Voice " + juce::String(static_cast<int>(index + 1)) + " Level");
        voice.pan.setName("Voice " + juce::String(static_cast<int>(index + 1)) + " Pan");
        voice.gain.setTextValueSuffix(" dB");
        voice.gain.setNumDecimalPlacesToDisplay(1);
        voice.gain.setTooltip("Voice output level.");
        voice.pan.setNumDecimalPlacesToDisplay(2);
        voice.pan.setTooltip("Left / right position. Stereo clips retain their channel image.");
        voice.pitchAttachment = std::make_unique<SliderAttachment>(mode3Processor.parameters,
            Mode3AudioProcessor::voiceID(voiceIndex, "pitch"), voice.pitch);
        voice.semitoneAttachment = std::make_unique<ButtonAttachment>(mode3Processor.parameters,
            Mode3AudioProcessor::voiceID(voiceIndex, "semitone"), voice.semitone);
        voice.pitch.setSemitoneMode(voice.semitone.getToggleState());
        voice.pitch.setParameterForGestures(mode3Processor.parameters.getParameter(
            Mode3AudioProcessor::voiceID(voiceIndex, "pitch")));
        // SliderAttachment installs parameter formatting/defaults. Override them
        // afterwards, retaining its continuous range and automation binding.
        voice.pitch.setDoubleClickReturnValue(true, 0.0);
        voice.pitch.textFromValueFunction = [pitchSlider](double value)
        {
            const auto effective = mode3::effectivePitchSemitones(value, pitchSlider->isSemitoneMode());
            const auto displayed = std::abs(effective) < 0.005 ? 0.0 : effective;
            return (displayed >= 0.0 ? "+" : "") + juce::String(displayed, 2) + " st";
        };
        voice.pitch.valueFromTextFunction = [](const juce::String& value)
        {
            return value.trim().getDoubleValue();
        };
        voice.pitch.updateText();
        voice.reverseAttachment = std::make_unique<ButtonAttachment>(mode3Processor.parameters,
            Mode3AudioProcessor::voiceID(voiceIndex, "reverse"), voice.reverse);
        voice.muteAttachment = std::make_unique<ButtonAttachment>(mode3Processor.parameters,
            Mode3AudioProcessor::voiceID(voiceIndex, "mute"), voice.mute);
        voice.mute.onStateChange();
        voice.gainAttachment = std::make_unique<SliderAttachment>(mode3Processor.parameters,
            Mode3AudioProcessor::voiceID(voiceIndex, "gain"), voice.gain);
        voice.panAttachment = std::make_unique<SliderAttachment>(mode3Processor.parameters,
            Mode3AudioProcessor::voiceID(voiceIndex, "pan"), voice.pan);
        voice.pan.textFromValueFunction = [](double value)
        {
            return juce::String(std::abs(value) < 0.005 ? 0.0 : value, 2);
        };
        voice.pan.updateText();
    }
    configureSlider(master, voiceColours[0]);
    master.setTextValueSuffix(" dB");
    master.setNumDecimalPlacesToDisplay(1);
    master.setTooltip("Overall output level. Leave room when adding voices.");
    configureSlider(fade, muted);
    fade.setTextValueSuffix(" ms");
    fade.setNumDecimalPlacesToDisplay(1);
    fade.setTooltip("Short fades at loop boundaries reduce clicks. Longer fades create a softer seam.");
    masterAttachment = std::make_unique<SliderAttachment>(mode3Processor.parameters, "master", master);
    fadeAttachment = std::make_unique<SliderAttachment>(mode3Processor.parameters, "fade", fade);
    configureEffectButton(voicesTab, "view.voices", "Show voice controls", voiceColours[0], false);
    configureEffectButton(effectsTab, "view.effects", "Show effects controls", voiceColours[0], false);
    configureEffectButton(renderTab, "view.render", "Render and export audio", voiceColours[0], false);
    renderPanel = std::make_unique<Mode3RenderPanel>(mode3Processor);
    addChildComponent(*renderPanel);
    voicesTab.onClick = [this] { setEffectsView(false); };
    effectsTab.onClick = [this] { setEffectsView(true); };
    renderTab.onClick = [this] { setView(false, true); };
    voicesTab.setTooltip("Pitch, direction, level, and pan for each voice.");
    effectsTab.setTooltip("Loop-division Scrambler and independent Filter controls for each voice.");
    renderTab.setTooltip("Render the shared fragment to a permanent WAV, preview it, and drag it into your DAW.");
    configureScrambler(linkedScrambler, -1, voiceColours[0]);
    linkedScrambler.enabled.setButtonText("Link all voices");
    linkedScrambler.enabled.setTooltip("Use one Scrambler pattern and settings for all three voices. "
                                       "Local Scrambler settings are preserved and return when Link is off. Filters stay independent.");
    for (size_t index = 0; index < effects.size(); ++index)
    {
        configureScrambler(effects[index].scrambler, static_cast<int>(index), voiceColours[index]);
        configureFilter(effects[index].filter, static_cast<int>(index), voiceColours[index]);
    }
    setEffectsView(false);
    setResizable(true, true);
    setResizeLimits(900, 760, 1500, 1200);
    setSize(1060, 840);
    timerCallback();
    startTimerHz(30);
}

Mode3AudioProcessorEditor::~Mode3AudioProcessorEditor()
{
    mode3Processor.stopRenderPreview();
    mode3Processor.setARAEditorOpen(false);
    stopTimer();
    fileChooser.reset();
    setLookAndFeel(nullptr);
}

void Mode3AudioProcessorEditor::configureSlider(juce::Slider& slider, juce::Colour accent)
{
    addAndMakeVisible(slider);
    slider.setSliderStyle(juce::Slider::LinearHorizontal);
    slider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 68, 24);
    slider.setColour(juce::Slider::thumbColourId, accent);
    slider.setColour(juce::Slider::trackColourId, accent.withAlpha(0.65f));
    slider.setColour(juce::Slider::backgroundColourId, juce::Colour{0xff11171b});
    slider.setColour(juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
    slider.setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    slider.setColour(juce::Slider::textBoxTextColourId, text);
}

void Mode3AudioProcessorEditor::configureEffectButton(juce::TextButton& button, const juce::String& id,
                                                      const juce::String& name, juce::Colour accent, bool toggles)
{
    addAndMakeVisible(button);
    button.setComponentID(id);
    button.setName(name);
    button.setClickingTogglesState(toggles);
    button.setColour(juce::TextButton::buttonColourId, juce::Colour{0xff29333c});
    button.setColour(juce::TextButton::buttonOnColourId, accent.darker(0.18f));
    button.setColour(juce::TextButton::textColourOffId, text);
    button.setColour(juce::TextButton::textColourOnId, background);
}

void Mode3AudioProcessorEditor::configureScrambler(ScramblerControls& controls, int voiceIndex,
                                                  juce::Colour accent)
{
    const auto name = voiceIndex < 0 ? juce::String{"Linked Scrambler"}
                                    : "Voice " + juce::String(voiceIndex + 1) + " Scrambler";
    configureEffectButton(controls.enabled, scramblerID(voiceIndex, "On"), name + " Enable", accent, true);
    configureEffectButton(controls.evolve, scramblerID(voiceIndex, "Evolve"), name + " Evolve", accent, true);
    configureEffectButton(controls.shuffle, scramblerID(voiceIndex, "Seed"), name + " New Pattern", accent, false);
    controls.enabled.setTooltip("Enable shuffled divisions of this voice's loop. Pitch and reverse remain independent.");
    controls.evolve.setTooltip("Pattern repeats the saved order each loop. Evolve changes it every loop, "
                               "while playback and offline bounces remain repeatable.");
    controls.shuffle.setTooltip("Choose the next saved pattern. The same pattern is recalled with your project.");
    const auto seedID = scramblerID(voiceIndex, "Seed");
    controls.shuffle.onClick = [this, seedID] { shufflePattern(seedID); };
    controls.evolve.onStateChange = [this] { updateEffectControlStates(); };
    controls.enabled.onStateChange = [this] { updateEffectControlStates(); };
    configureSlider(controls.mix, accent);
    controls.mix.setTextBoxStyle(juce::Slider::TextBoxRight, false, 46, 24);
    controls.mix.setComponentID(scramblerID(voiceIndex, "Mix"));
    controls.mix.setName(name + " Mix");
    controls.mix.setTooltip("Blend the original voice with its scrambled loop divisions.");
    addAndMakeVisible(controls.slices);
    controls.slices.setComponentID(scramblerID(voiceIndex, "Slices"));
    controls.slices.setName(name + " Loop Divisions");
    controls.slices.addItemList({"2 slices", "4 slices", "8 slices", "16 slices", "32 slices"}, 1);
    controls.slices.setTooltip("Divide one loop at its original 1x duration into this many slices. "
                               "This grid follows the loop, not the song tempo.");
    controls.enabledAttachment = std::make_unique<ButtonAttachment>(mode3Processor.parameters,
        scramblerID(voiceIndex, "On"), controls.enabled);
    controls.evolveAttachment = std::make_unique<ButtonAttachment>(mode3Processor.parameters,
        scramblerID(voiceIndex, "Evolve"), controls.evolve);
    controls.mixAttachment = std::make_unique<SliderAttachment>(mode3Processor.parameters,
        scramblerID(voiceIndex, "Mix"), controls.mix);
    controls.slicesAttachment = std::make_unique<ComboAttachment>(mode3Processor.parameters,
        scramblerID(voiceIndex, "Slices"), controls.slices);
    formatPercent(controls.mix);
}

void Mode3AudioProcessorEditor::configureFilter(FilterControls& controls, int voiceIndex, juce::Colour accent)
{
    const auto name = "Voice " + juce::String(voiceIndex + 1) + " Filter";
    const auto id = [voiceIndex](const juce::String& suffix)
    {
        return Mode3AudioProcessor::voiceID(voiceIndex, "filter" + suffix);
    };
    configureEffectButton(controls.enabled, id("On"), name + " Enable", accent, true);
    controls.enabled.setTooltip("Enable this voice's filter. Scrambler linking never links or changes filters.");
    controls.enabled.onStateChange = [this] { updateEffectControlStates(); };
    for (auto* slider : {&controls.tone, &controls.resonance, &controls.drive})
    {
        configureSlider(*slider, accent);
        slider->setTextBoxStyle(juce::Slider::TextBoxRight, false, 42, 24);
    }
    controls.tone.setTextBoxStyle(juce::Slider::TextBoxRight, false, 69, 24);
    controls.tone.setComponentID(id("Tone"));
    controls.resonance.setComponentID(id("Resonance"));
    controls.drive.setComponentID(id("Drive"));
    controls.tone.setName(name + " Tone");
    controls.resonance.setName(name + " Resonance");
    controls.drive.setName(name + " Drive");
    controls.tone.setTooltip("Left: low-pass (darker). Center: neutral. Right: high-pass (thinner). "
                             "Double-click to return to neutral.");
    controls.resonance.setTooltip("Emphasize the filter's cutoff frequency for this voice.");
    controls.drive.setTooltip("Add saturation to this voice's filter.");
    controls.enabledAttachment = std::make_unique<ButtonAttachment>(mode3Processor.parameters, id("On"), controls.enabled);
    controls.toneAttachment = std::make_unique<SliderAttachment>(mode3Processor.parameters, id("Tone"), controls.tone);
    controls.resonanceAttachment = std::make_unique<SliderAttachment>(mode3Processor.parameters, id("Resonance"), controls.resonance);
    controls.driveAttachment = std::make_unique<SliderAttachment>(mode3Processor.parameters, id("Drive"), controls.drive);
    controls.tone.textFromValueFunction = [](double value)
    {
        if (std::abs(value) < 0.005)
            return juce::String{"Neutral"};
        return juce::String(value < 0.0 ? "LP " : "HP ") + juce::String(juce::roundToInt(std::abs(value) * 100.0)) + "%";
    };
    controls.tone.valueFromTextFunction = [](const juce::String& value)
    {
        const auto cleaned = value.trim();
        if (cleaned.startsWithIgnoreCase("LP"))
            return -std::abs(cleaned.substring(2).getDoubleValue()) / 100.0;
        if (cleaned.startsWithIgnoreCase("HP"))
            return std::abs(cleaned.substring(2).getDoubleValue()) / 100.0;
        return cleaned.getDoubleValue() / 100.0;
    };
    controls.tone.setDoubleClickReturnValue(true, 0.0);
    controls.tone.updateText();
    formatPercent(controls.resonance);
    formatPercent(controls.drive);
}

void Mode3AudioProcessorEditor::setEffectsView(bool showEffects)
{
    setView(showEffects, false);
}

void Mode3AudioProcessorEditor::setView(bool showEffects, bool showRender)
{
    effectsView = showEffects;
    renderView = showRender;
    voicesTab.setToggleState(!showEffects && !showRender, juce::dontSendNotification);
    effectsTab.setToggleState(showEffects, juce::dontSendNotification);
    renderTab.setToggleState(showRender, juce::dontSendNotification);
    renderPanel->setVisible(showRender);
    for (auto& voice : voices)
    {
        voice.mute.setVisible(!showRender);
        for (auto* component : std::array<juce::Component*, 5>{&voice.pitch, &voice.semitone, &voice.reverse, &voice.gain, &voice.pan})
            component->setVisible(!showEffects && !showRender);
    }
    const auto setScramblerVisible = [showEffects](ScramblerControls& controls)
    {
        for (auto* component : std::array<juce::Component*, 5>{&controls.enabled, &controls.mix, &controls.slices,
                                                             &controls.evolve, &controls.shuffle})
            component->setVisible(showEffects);
    };
    setScramblerVisible(linkedScrambler);
    for (auto& effect : effects)
    {
        setScramblerVisible(effect.scrambler);
        for (auto* component : std::array<juce::Component*, 4>{&effect.filter.enabled, &effect.filter.tone,
                                                             &effect.filter.resonance, &effect.filter.drive})
            component->setVisible(showEffects);
    }
    updateEffectControlStates();
    if (getWidth() > 0)
        resized();
    repaint();
}

void Mode3AudioProcessorEditor::updateEffectControlStates()
{
    const auto linked = linkedScrambler.enabled.getToggleState();
    const auto refreshScrambler = [](ScramblerControls& controls, bool canEnable, bool canEdit)
    {
        controls.enabled.setEnabled(canEnable);
        controls.mix.setEnabled(canEdit);
        controls.slices.setEnabled(canEdit);
        controls.evolve.setEnabled(canEdit);
        controls.shuffle.setEnabled(canEdit);
        controls.evolve.setButtonText(controls.evolve.getToggleState() ? "Evolve" : "Pattern");
    };
    refreshScrambler(linkedScrambler, true, linked);
    for (auto& effect : effects)
    {
        refreshScrambler(effect.scrambler, !linked, !linked && effect.scrambler.enabled.getToggleState());
        effect.scrambler.enabled.setButtonText(linked ? "Linked" : "Scrambler");
        effect.scrambler.enabled.setTooltip(linked
            ? "This voice uses the linked Scrambler above. Turn Link off to restore its local settings."
            : "Enable shuffled divisions of this voice's loop. Pitch and reverse remain independent.");
        const auto filterEnabled = effect.filter.enabled.getToggleState();
        effect.filter.tone.setEnabled(filterEnabled);
        effect.filter.resonance.setEnabled(filterEnabled);
        effect.filter.drive.setEnabled(filterEnabled);
    }
    repaint();
}

void Mode3AudioProcessorEditor::shufflePattern(const juce::String& parameterID)
{
    if (auto* parameter = mode3Processor.parameters.getParameter(parameterID))
    {
        const auto current = juce::roundToInt(parameter->convertFrom0to1(parameter->getValue()));
        const auto next = (current + 1) % 65536;
        parameter->beginChangeGesture();
        parameter->setValueNotifyingHost(parameter->convertTo0to1(static_cast<float>(next)));
        parameter->endChangeGesture();
    }
}

void Mode3AudioProcessorEditor::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colour{0xff0c1014});
    const auto chassis = getLocalBounds().toFloat().reduced(2.0f);
    g.setGradientFill(juce::ColourGradient(juce::Colour{0xff292f36}, 0.0f, 0.0f,
                                          background, 0.0f, static_cast<float>(getHeight()) * 0.7f, false));
    g.fillRoundedRectangle(chassis, 9.0f);
    g.setColour(juce::Colours::white.withAlpha(0.09f));
    g.drawRoundedRectangle(chassis.reduced(0.5f), 9.0f, 1.0f);
    g.setColour(juce::Colours::black.withAlpha(0.55f));
    g.drawRoundedRectangle(chassis.reduced(2.0f), 7.0f, 1.0f);
    for (const auto x : {14.0f, static_cast<float>(getWidth() - 14)})
        for (const auto y : {14.0f, static_cast<float>(getHeight() - 14)})
        {
            g.setColour(juce::Colours::black.withAlpha(0.5f));
            g.fillEllipse(x - 3.5f, y - 3.0f, 7.0f, 7.0f);
            g.setGradientFill(juce::ColourGradient(juce::Colour{0xff505a63}, x, y - 3.0f,
                                                  juce::Colour{0xff20272e}, x, y + 3.0f, false));
            g.fillEllipse(x - 2.5f, y - 2.5f, 5.0f, 5.0f);
            g.setColour(juce::Colour{0xff0d1115});
            g.drawLine(x - 1.5f, y + 1.0f, x + 1.5f, y - 1.0f, 1.0f);
        }
    const auto titleFont = juce::Font(juce::FontOptions(32.0f, juce::Font::bold)).withExtraKerningFactor(0.12f);
    const auto titleWidth = juce::GlyphArrangement::getStringBounds(titleFont, "MODE").getWidth();
    juce::ColourGradient titleGradient(voiceColours[0], 32.0f, 0.0f,
                                       voiceColours[2], 32.0f + titleWidth, 0.0f, false);
    titleGradient.addColour(0.5, voiceColours[1]);
    g.setGradientFill(titleGradient);
    g.setFont(titleFont);
    g.drawText("MODE", juce::Rectangle<int>{32, 22, 128, 39}, juce::Justification::centredLeft);
    drawText(g, "THREE VOICES. ONE LOOP.", {34, 64, 250, 16}, 10.0f, muted, true);
    g.setColour(juce::Colours::black.withAlpha(0.45f));
    g.drawHorizontalLine(95, 32.0f, static_cast<float>(getWidth() - 32));
    g.setColour(juce::Colours::white.withAlpha(0.055f));
    g.drawHorizontalLine(96, 32.0f, static_cast<float>(getWidth() - 32));
    drawText(g, "SOURCE", {32, 106, 65, 22}, 9.0f, muted, true);
    if (!effectsView && !renderView && !voices.empty())
    {
        const auto& voice = voices.front();
        drawText(g, "VOICE", {52, columnHeader.getY(), 110, 18}, 9.0f, muted, true);
        drawText(g, "PITCH / SPEED", {voice.pitch.getX() + 1, columnHeader.getY(), 160, 18}, 9.0f, muted, true);
        drawText(g, "DIRECTION", {voice.reverse.getX() + 2, columnHeader.getY(), 100, 18}, 9.0f, muted, true);
        drawText(g, "LEVEL", {voice.gain.getX() + 9, columnHeader.getY(), 100, 18}, 9.0f, muted, true);
        drawText(g, "PAN", {voice.pan.getX() + 9, columnHeader.getY(), 100, 18}, 9.0f, muted, true);
    }
    if (!effectsView && !renderView)
    for (size_t index = 0; index < voices.size(); ++index)
    {
        const auto bounds = voices[index].bounds;
        drawRaisedSurface(g, bounds.toFloat(), juce::Colour{0xff2c333b}, juce::Colour{0xff222830}, 8.0f);
        g.setColour(voiceColours[index].withAlpha(0.06f));
        g.fillRoundedRectangle(bounds.toFloat().reduced(3.0f).withWidth(132.0f), 5.0f);
        g.setColour(voiceColours[index].withAlpha(0.12f));
        g.fillRoundedRectangle(static_cast<float>(bounds.getX() + 7),
            static_cast<float>(bounds.getY() + 17), 6.0f, static_cast<float>(bounds.getHeight() - 34), 3.0f);
        g.setColour(voiceColours[index]);
        g.fillRoundedRectangle(static_cast<float>(bounds.getX() + 9),
            static_cast<float>(bounds.getY() + 19), 2.0f, static_cast<float>(bounds.getHeight() - 38), 1.0f);
        drawText(g, "0" + juce::String(static_cast<int>(index + 1)),
            {bounds.getX() + 23, bounds.getY() + 9, 40, bounds.getHeight() - 18}, 23.0f, voiceColours[index], true);
    }
    if (effectsView)
    {
        const auto linked = linkedScrambler.enabled.getToggleState();
        drawRecess(g, linkedScramblerBounds.toFloat(), 7.0f);
        if (linked)
        {
            g.setColour(voiceColours[0].withAlpha(0.06f));
            g.fillRoundedRectangle(linkedScramblerBounds.toFloat().reduced(3.0f), 4.0f);
        }
        drawText(g, "MIX", {linkedScrambler.mix.getX() - 29, linkedScrambler.mix.getY(), 29, 30},
                 9.0f, muted, true);
        for (size_t index = 0; index < effects.size(); ++index)
        {
            const auto& effect = effects[index];
            const auto bounds = effect.bounds;
            drawRaisedSurface(g, bounds.toFloat(), juce::Colour{0xff2c333b}, juce::Colour{0xff222830}, 8.0f);
            g.setColour(voiceColours[index].withAlpha(0.07f));
            g.fillRoundedRectangle(bounds.toFloat().reduced(3.0f).withWidth(78.0f), 5.0f);
            drawText(g, "0" + juce::String(static_cast<int>(index + 1)),
                     {bounds.getX() + 23, bounds.getY() + 8, 40, 31}, 23.0f, voiceColours[index], true);
            const auto dividerX = effect.filterBounds.getX() - 12;
            g.setColour(juce::Colours::black.withAlpha(0.3f));
            g.drawVerticalLine(dividerX, static_cast<float>(bounds.getY() + 12), static_cast<float>(bounds.getBottom() - 12));
            g.setColour(juce::Colours::white.withAlpha(0.05f));
            g.drawVerticalLine(dividerX + 1, static_cast<float>(bounds.getY() + 12), static_cast<float>(bounds.getBottom() - 12));
            drawText(g, "MIX", {effect.scrambler.mix.getX() - 28, effect.scrambler.mix.getY(), 28, 30},
                     9.0f, muted, true);
            drawText(g, "RES", {effect.filter.resonance.getX() - 27, effect.filter.resonance.getY(), 27, 30},
                     9.0f, muted, true);
            drawText(g, "DRIVE", {effect.filter.drive.getX() - 40, effect.filter.drive.getY(), 40, 30},
                     9.0f, muted, true);
        }
    }
    g.setColour(juce::Colours::black.withAlpha(0.45f));
    g.drawHorizontalLine(footer.getY(), 32.0f, static_cast<float>(getWidth() - 32));
    g.setColour(juce::Colours::white.withAlpha(0.055f));
    g.drawHorizontalLine(footer.getY() + 1, 32.0f, static_cast<float>(getWidth() - 32));
    drawText(g, "OUTPUT", {footer.getX(), footer.getY() + 13, 78, 30}, 9.0f, muted, true);
    drawText(g, "LOOP FADE", {footer.getCentreX() + 22, footer.getY() + 13, 90, 30}, 9.0f, muted, true);
    g.setColour(voiceColours[0].withAlpha(0.8f));
    g.fillEllipse(33.0f, static_cast<float>(statusLabel.getY() + 8), 4.0f, 4.0f);
    g.setColour(muted.withAlpha(0.55f));
    g.setFont(juce::Font(juce::FontOptions(9.0f)));
    g.drawText("VARISPEED LOOP ENGINE", juce::Rectangle<int>{getWidth() - 205, statusLabel.getY(), 173, 20},
               juce::Justification::centredRight);
}

void Mode3AudioProcessorEditor::resized()
{
    brandMark.setBounds(134, 16, 48, 47);
    auto topButtons = juce::Rectangle<int>{getWidth() - 602, 32, 570, 40};
    loadButton.setBounds(topButtons.removeFromLeft(104));
    topButtons.removeFromLeft(10);
    clearAudioButton.setBounds(topButtons.removeFromLeft(104));
    topButtons.removeFromLeft(10);
    captureButton.setBounds(topButtons.removeFromLeft(116));
    topButtons.removeFromLeft(10);
    cancelCaptureButton.setBounds(topButtons.removeFromLeft(106));
    topButtons.removeFromLeft(10);
    playButton.setBounds(topButtons);
    auto body = getLocalBounds().reduced(32, 0);
    body.removeFromTop(106);
    auto sourceLine = body.removeFromTop(22);
    modeLabel.setBounds(sourceLine.removeFromRight(260));
    sourceLine.removeFromLeft(65);
    clipLabel.setBounds(sourceLine);
    body.removeFromTop(10);
    const auto waveformHeight = std::max(126, getHeight() - (effectsView ? 634 : 544));
    waveform.setBounds(body.removeFromTop(waveformHeight));
    body.removeFromTop(12);
    viewBar = body.removeFromTop(30);
    voicesTab.setBounds(viewBar.withWidth(80));
    effectsTab.setBounds(viewBar.withX(viewBar.getX() + 86).withWidth(80));
    renderTab.setBounds(viewBar.withX(viewBar.getX() + 172).withWidth(80));
    auto selectionBar = viewBar.withTrimmedLeft(270);
    fullViewButton.setBounds(selectionBar.removeFromRight(76));
    selectionBar.removeFromRight(6);
    zoomSelectionButton.setBounds(selectionBar.removeFromRight(58));
    selectionBar.removeFromRight(6);
    resetSelectionButton.setBounds(selectionBar.removeFromRight(110));
    selectionBar.removeFromRight(10);
    selectionLabel.setBounds(selectionBar);
    body.removeFromTop(10);
    if (renderView)
    {
        renderPanel->setBounds(body.removeFromTop(260));
    }
    else if (!effectsView)
    {
        columnHeader = body.removeFromTop(18);
        body.removeFromTop(6);
        for (auto& voice : voices)
        {
            voice.bounds = body.removeFromTop(68);
            auto row = voice.bounds.reduced(20, 15);
            row.removeFromLeft(46);
            voice.mute.setBounds(row.removeFromLeft(56));
            row.removeFromLeft(20);
            const auto pitchWidth = juce::roundToInt(static_cast<float>(row.getWidth()) * 0.23f);
            const auto pitchColumn = row.removeFromLeft(pitchWidth);
            voice.pitch.setBounds(pitchColumn.withY(voice.bounds.getY() + 2).withHeight(64));
            voice.semitone.setBounds(pitchColumn.getX() + 70, voice.bounds.getY() + 38,
                                    pitchColumn.getWidth() - 70, 26);
            row.removeFromLeft(20);
            voice.reverse.setBounds(row.removeFromLeft(104));
            row.removeFromLeft(18);
            const auto sliderWidth = (row.getWidth() - 22) / 2;
            voice.gain.setBounds(row.removeFromLeft(sliderWidth));
            row.removeFromLeft(22);
            voice.pan.setBounds(row);
            body.removeFromTop(8);
        }
        body.removeFromTop(8);
    }
    else
    {
        linkedScramblerBounds = body.removeFromTop(54);
        auto linkedRow = linkedScramblerBounds.reduced(14, 11);
        linkedScrambler.enabled.setBounds(linkedRow.removeFromLeft(137));
        linkedRow.removeFromLeft(40);
        const auto globalMixWidth = linkedRow.getWidth() - 322;
        linkedScrambler.mix.setBounds(linkedRow.removeFromLeft(globalMixWidth));
        linkedRow.removeFromLeft(12);
        linkedScrambler.slices.setBounds(linkedRow.removeFromLeft(108));
        linkedRow.removeFromLeft(10);
        linkedScrambler.evolve.setBounds(linkedRow.removeFromLeft(88));
        linkedRow.removeFromLeft(10);
        linkedScrambler.shuffle.setBounds(linkedRow);
        body.removeFromTop(8);
        for (size_t index = 0; index < effects.size(); ++index)
        {
            auto& effect = effects[index];
            effect.bounds = body.removeFromTop(88);
            voices[index].mute.setBounds(effect.bounds.getX() + 15, effect.bounds.getY() + 45, 58, 28);
            auto controls = effect.bounds.reduced(18, 10);
            controls.removeFromLeft(74);
            const auto scrambleWidth = juce::roundToInt(static_cast<float>(controls.getWidth() - 24) * 0.57f);
            effect.scramblerBounds = controls.removeFromLeft(scrambleWidth);
            controls.removeFromLeft(24);
            effect.filterBounds = controls;

            auto top = effect.scramblerBounds.withHeight(30);
            effect.scrambler.enabled.setBounds(top.removeFromLeft(92));
            top.removeFromLeft(7);
            effect.scrambler.slices.setBounds(top.removeFromLeft(98));
            top.removeFromLeft(7);
            effect.scrambler.evolve.setBounds(top.removeFromLeft(75));
            top.removeFromLeft(7);
            effect.scrambler.shuffle.setBounds(top);
            auto mixRow = effect.scramblerBounds.withY(effect.bounds.getY() + 48).withHeight(30);
            mixRow.removeFromLeft(28);
            effect.scrambler.mix.setBounds(mixRow);

            auto filterTop = effect.filterBounds.withHeight(30);
            effect.filter.enabled.setBounds(filterTop.removeFromLeft(67));
            filterTop.removeFromLeft(7);
            effect.filter.tone.setBounds(filterTop);
            auto filterBottom = effect.filterBounds.withY(effect.bounds.getY() + 48).withHeight(30);
            const auto resonanceWidth = (filterBottom.getWidth() - 8) / 2;
            auto resonance = filterBottom.removeFromLeft(resonanceWidth);
            resonance.removeFromLeft(27);
            effect.filter.resonance.setBounds(resonance);
            filterBottom.removeFromLeft(8);
            filterBottom.removeFromLeft(40);
            effect.filter.drive.setBounds(filterBottom);
            body.removeFromTop(8);
        }
    }
    footer = body.removeFromTop(52);
    auto left = footer.withTrimmedTop(13).withHeight(30);
    left.setWidth(footer.getWidth() / 2 - 24);
    left.removeFromLeft(78);
    master.setBounds(left);
    auto right = footer.withTrimmedTop(13).withHeight(30);
    right.removeFromLeft(footer.getWidth() / 2 + 116);
    fade.setBounds(right);
    body.removeFromTop(10);
    statusLabel.setBounds(body.removeFromTop(20).withTrimmedLeft(13).withTrimmedRight(190));
}

void Mode3AudioProcessorEditor::timerCallback()
{
    if (isShowing())
        brandMark.setAnimationTime((juce::Time::getMillisecondCounterHiRes() - brandAnimationStart) * 0.001);
    const auto displayClip = mode3Processor.getDisplayClip();
    waveform.setClip(displayClip);
    waveform.setPositions(mode3Processor.getPlayheadPositions());
    const auto name = mode3Processor.getClipName();
    clipLabel.setText(name.isNotEmpty() ? name : "No clip loaded", juce::dontSendNotification);
    const auto ara = mode3Processor.isARAActive();
    const auto host = mode3Processor.isUsingHostTransport();
    const auto capture = mode3Processor.getCaptureState();
    const auto capturing = capture.isActive();
    const auto canSelect = !ara && !capturing && displayClip != nullptr && !displayClip->channels.empty()
        && !displayClip->channels.front().empty();
    waveform.setSelection(ara ? juce::Range<double>{0.0, 1.0} : mode3Processor.getLoopSelection(), canSelect);
    const auto selected = waveform.getSelection();
    const auto trimmed = selected.getStart() > 0.0 || selected.getEnd() < 1.0;
    resetSelectionButton.setEnabled(canSelect && trimmed);
    zoomSelectionButton.setEnabled(canSelect && trimmed);
    fullViewButton.setEnabled(canSelect && waveform.getViewRange() != juce::Range<double>{0.0, 1.0});
    if (ara)
        selectionLabel.setText("Loop range follows host regions", juce::dontSendNotification);
    else if (capturing)
        selectionLabel.setText("Capture finishes into one shared loop", juce::dontSendNotification);
    else if (!canSelect)
        selectionLabel.setText("Load audio to select a loop", juce::dontSendNotification);
    else if (!trimmed)
        selectionLabel.setText("Drag waveform to select a shared loop", juce::dontSendNotification);
    else
    {
        const auto duration = static_cast<double>(displayClip->channels.front().size()) / displayClip->sampleRate;
        selectionLabel.setText(juce::String(selected.getStart() * duration, 3) + " \xe2\x80\x93 "
            + juce::String(selected.getEnd() * duration, 3) + " s  /  "
            + juce::String(selected.getLength() * duration, 3) + " s loop", juce::dontSendNotification);
    }
    const auto hostMode = mode3Processor.wrapperType == juce::AudioProcessor::wrapperType_VST3
        ? "VST3  /  HOST TRANSPORT" : "AUDIO UNIT  /  HOST TRANSPORT";
    modeLabel.setText(ara ? "ARA  /  HOST REGIONS" : host ? hostMode : "LOCAL PREVIEW",
                      juce::dontSendNotification);
    modeLabel.setColour(juce::Label::textColourId, ara ? voiceColours[0] : muted);
    loadButton.setEnabled(!ara && !capturing);
    clearAudioButton.setEnabled(mode3Processor.canClearAudio());
    using CapturePhase = mode3::CaptureState::Phase;
    const auto canStopCapture = capture.phase == CapturePhase::armed || capture.phase == CapturePhase::recording;
    captureButton.setEnabled(canStopCapture || (!capturing && mode3Processor.canCapture()));
    captureButton.setButtonText(capture.phase == CapturePhase::preparing ? "Preparing..."
        : capture.phase == CapturePhase::armed ? "Waiting..."
        : capture.phase == CapturePhase::recording ? "Stop capture"
        : capture.phase == CapturePhase::finalising ? "Saving..." : "Capture");
    captureButton.setColour(juce::TextButton::buttonColourId, capturing ? juce::Colour{0xffa1443d}
                                                                                     : juce::Colour{0xff2a353b});
    captureButton.setTooltip(ara
        ? "ARA supplies audio from host regions. Capture is available in regular AU or VST3 mode without ARA."
        : mode3Processor.wrapperType == juce::AudioProcessor::wrapperType_Standalone
            ? "Capture is available when Mode3 is inserted on an audio track in a DAW."
            : capture.phase == CapturePhase::armed
                ? "Waiting for DAW playback. Play the passage to capture it, or use Cancel capture."
                : "Capture the incoming track audio. Stop DAW playback or click Stop capture to finish. "
                  "Effects before Mode3 are included; captured WAVs are saved in the Captures folder.");
    cancelCaptureButton.setEnabled(capturing);
    playButton.setEnabled(canSelect && !host);
    playButton.setButtonText((ara || host) ? "Host play" : mode3Processor.isPreviewPlaying() ? "Stop" : "Play");
    playButton.setTooltip((ara || host) ? "Start and stop playback from your DAW transport."
                                      : "Start or stop the loaded loop preview.");
    statusLabel.setText(mode3Processor.getStatusText(), juce::dontSendNotification);
    statusLabel.setTooltip(statusLabel.getText());
    renderPanel->refresh();
}

void Mode3AudioProcessorEditor::chooseAudio()
{
    fileChooser = std::make_unique<juce::FileChooser>("Choose an audio clip", juce::File{},
                                                    "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3;*.m4a");
    const juce::Component::SafePointer<Mode3AudioProcessorEditor> safeThis(this);
    fileChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safeThis](const juce::FileChooser& chooser)
        {
            if (safeThis != nullptr && chooser.getResult().existsAsFile())
                safeThis->mode3Processor.loadFile(chooser.getResult());
        });
}

bool Mode3AudioProcessorEditor::isInterestedInFileDrag(const juce::StringArray& files)
{
    return !mode3Processor.isARAActive() && !mode3Processor.getCaptureState().isActive() && files.size() == 1
        && juce::File(files[0]).hasFileExtension("wav;aif;aiff;flac;ogg;mp3;m4a");
}

void Mode3AudioProcessorEditor::filesDropped(const juce::StringArray& files, int, int)
{
    if (isInterestedInFileDrag(files))
        mode3Processor.loadFile(juce::File(files[0]));
}
