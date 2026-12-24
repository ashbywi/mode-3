#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "TestPlatform.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <string>

namespace
{
constexpr double sampleRate = 48000.0;
constexpr int blockSize = 512;
constexpr std::array<float, 11> testPitchSemitones{{-24.0f, -21.0f, -14.0f, -7.25f, -0.125f,
                                                  0.0f, 0.375f, 7.125f, 14.0f, 21.0f, 24.0f}};
int checks = 0;

void require(bool condition, const std::string& message)
{
    ++checks;
    if (!condition)
    {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

void near(double actual, double expected, const std::string& message, double tolerance = 1.0e-5)
{
    require(std::isfinite(actual) && std::abs(actual - expected) <= tolerance,
            message + " (actual " + std::to_string(actual) + ", expected "
            + std::to_string(expected) + ")");
}

class FakePlayHead final : public juce::AudioPlayHead
{
public:
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo info;
        info.setTimeInSamples(sample);
        info.setTimeInSeconds(static_cast<double>(sample) / sampleRate);
        info.setIsPlaying(playing);
        info.setBpm(120.0);
        info.setTimeSignature(juce::AudioPlayHead::TimeSignature{4, 4});
        return info;
    }

    juce::int64 sample = 0;
    bool playing = true;
};

void fillInput(juce::AudioBuffer<float>& buffer)
{
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
        for (int i = 0; i < buffer.getNumSamples(); ++i)
            buffer.setSample(channel, i, channel == 0 ? 0.2f : -0.1f);
}

void render(Mode3AudioProcessor& processor, juce::AudioBuffer<float>& buffer)
{
    juce::MidiBuffer midi;
    fillInput(buffer);
    processor.processBlock(buffer, midi);
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
        for (int i = 0; i < buffer.getNumSamples(); ++i)
            require(std::isfinite(buffer.getSample(channel, i)), "processor output is finite");
}

void setParameter(Mode3AudioProcessor& processor, const juce::String& id, float value)
{
    auto* parameter = processor.parameters.getParameter(id);
    require(parameter != nullptr, "parameter exists: " + id.toStdString());
    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
}

void useSingleUnityVoice(Mode3AudioProcessor& processor)
{
    for (int i = 0; i < 3; ++i)
    {
        setParameter(processor, Mode3AudioProcessor::voiceID(i, "pitch"), 0.0f);
        setParameter(processor, Mode3AudioProcessor::voiceID(i, "semitone"), 0.0f);
        setParameter(processor, Mode3AudioProcessor::voiceID(i, "reverse"), 0.0f);
        setParameter(processor, Mode3AudioProcessor::voiceID(i, "mute"), 0.0f);
        setParameter(processor, Mode3AudioProcessor::voiceID(i, "gain"), i == 0 ? 0.0f : -60.0f);
        setParameter(processor, Mode3AudioProcessor::voiceID(i, "pan"), 0.0f);
    }
    setParameter(processor, "master", 0.0f);
    setParameter(processor, "fade", 0.0f);
}

void testPitchParameters(Mode3AudioProcessor& processor)
{
    const std::array<float, 3> defaults{{0.0f, -12.0f, 7.0f}};
    for (int voice = 0; voice < 3; ++voice)
    {
        auto* parameter = dynamic_cast<juce::AudioParameterFloat*>(
            processor.parameters.getParameter(Mode3AudioProcessor::voiceID(voice, "pitch")));
        require(parameter != nullptr, "each head exposes continuous pitch in semitones");
        const auto& range = parameter->getNormalisableRange();
        near(range.start, -24.0, "continuous pitch starts at -24 semitones");
        near(range.end, 24.0, "continuous pitch ends at +24 semitones");
        near(range.interval, 0.0, "pitch automation has no quantisation interval");
        require(!parameter->isDiscrete(), "host sees pitch as a continuous parameter");
        near(parameter->get(), defaults[static_cast<size_t>(voice)],
             "default head pitches remain 0, -12, and +7 semitones");
        const auto* semitone = processor.parameters.getRawParameterValue(Mode3AudioProcessor::voiceID(voice, "semitone"));
        require(semitone != nullptr, "each head exposes semitone mode");
        near(semitone->load(), 0.0, "semitone mode defaults off");
    }

    juce::MemoryBlock initialState;
    processor.getStateInformation(initialState);
    for (size_t sample = 0; sample < testPitchSemitones.size(); ++sample)
    {
        for (int voice = 0; voice < 3; ++voice)
        {
            setParameter(processor, Mode3AudioProcessor::voiceID(voice, "pitch"),
                         testPitchSemitones[(sample + static_cast<size_t>(voice) * 4) % testPitchSemitones.size()]);
            setParameter(processor, Mode3AudioProcessor::voiceID(voice, "semitone"),
                         static_cast<float>((sample + static_cast<size_t>(voice)) % 2));
        }
        juce::MemoryBlock state;
        processor.getStateInformation(state);
        useSingleUnityVoice(processor);
        processor.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        for (int voice = 0; voice < 3; ++voice)
        {
            near(processor.parameters.getRawParameterValue(Mode3AudioProcessor::voiceID(voice, "pitch"))->load(),
                 testPitchSemitones[(sample + static_cast<size_t>(voice) * 4) % testPitchSemitones.size()],
                 "fractional pitches and endpoints restore independently for every head");
            near(processor.parameters.getRawParameterValue(Mode3AudioProcessor::voiceID(voice, "semitone"))->load(),
                 (sample + static_cast<size_t>(voice)) % 2, "per-head semitone mode restores independently");
        }
    }
    processor.setStateInformation(initialState.getData(), static_cast<int>(initialState.getSize()));
}

void testPitchPlaybackRates(Mode3AudioProcessor& processor, FakePlayHead& playhead,
                            juce::AudioBuffer<float>& output)
{
    useSingleUnityVoice(processor);
    for (size_t sample = 0; sample < testPitchSemitones.size(); ++sample)
    {
        for (int voice = 0; voice < 3; ++voice)
            setParameter(processor, Mode3AudioProcessor::voiceID(voice, "pitch"),
                         testPitchSemitones[(sample + static_cast<size_t>(voice) * 4) % testPitchSemitones.size()]);
        // A transport seek snaps rate smoothing, so this measures the selected
        // speed directly against the half-second, 22.05 kHz source fixture.
        playhead.sample = 0;
        render(processor, output);
        const auto positions = processor.getPlayheadPositions();
        for (size_t voice = 0; voice < positions.size(); ++voice)
        {
            const auto semitones = testPitchSemitones[(sample + voice * 4) % testPitchSemitones.size()];
            const auto expectedPhase = blockSize * std::exp2(semitones / 12.0) / (0.5 * sampleRate);
            near(positions[voice], expectedPhase,
                 "fractional pitches and endpoints drive the correct independent speed on every head", 1.0e-8);
        }
    }

    const std::array<float, 3> fractional{{7.125f, -7.625f, 14.25f}};
    for (int voice = 0; voice < 3; ++voice)
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "pitch"), fractional[static_cast<size_t>(voice)]);
    for (int quantisedVoice = 0; quantisedVoice < 4; ++quantisedVoice)
    {
        for (int voice = 0; voice < 3; ++voice)
            setParameter(processor, Mode3AudioProcessor::voiceID(voice, "semitone"), voice == quantisedVoice ? 1.0f : 0.0f);
        playhead.sample = 0;
        render(processor, output);
        const auto positions = processor.getPlayheadPositions();
        for (size_t voice = 0; voice < positions.size(); ++voice)
        {
            const auto rawPitch = fractional[voice];
            const auto effectivePitch = static_cast<int>(voice) == quantisedVoice ? std::round(rawPitch) : rawPitch;
            near(positions[voice], blockSize * std::exp2(effectivePitch / 12.0) / (0.5 * sampleRate),
                 "semitone mode rounds only its head and switching off restores fractional playback", 1.0e-8);
            near(processor.parameters.getRawParameterValue(Mode3AudioProcessor::voiceID(static_cast<int>(voice), "pitch"))->load(),
                 rawPitch, "semitone mode retains the unrounded pitch setting");
        }
    }
    useSingleUnityVoice(processor);
}

void testPitchEditorBindings(Mode3AudioProcessor& processor)
{
    juce::MemoryBlock initialState;
    processor.getStateInformation(initialState);
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    require(editor != nullptr, "pitch editor creates");
    editor->setVisible(true);
    const std::array<float, 3> automated{{-7.125f, 0.125f, 7.125f}};
    const std::array<float, 3> typed{{-14.125f, 0.375f, 14.125f}};
    for (int voice = 0; voice < 3; ++voice)
    {
        const auto pitchID = Mode3AudioProcessor::voiceID(voice, "pitch");
        const auto semitoneID = Mode3AudioProcessor::voiceID(voice, "semitone");
        auto* knob = dynamic_cast<Mode3PitchSlider*>(editor->findChildWithID(pitchID));
        auto* semitone = dynamic_cast<juce::Button*>(editor->findChildWithID(semitoneID));
        require(knob != nullptr && semitone != nullptr, "each head has a bound pitch knob and semitone toggle");
        near(knob->getMinimum(), -24.0, "pitch knob reaches -24 semitones");
        near(knob->getMaximum(), 24.0, "pitch knob reaches +24 semitones");
        near(knob->getInterval(), 0.0, "pitch knob supports continuous values");
        juce::Label* readout = nullptr;
        for (auto* child : knob->getChildren())
            if (auto* label = dynamic_cast<juce::Label*>(child))
                readout = label;
        require(readout != nullptr, "pitch knob has a numeric readout");
        setParameter(processor, pitchID, automated[static_cast<size_t>(voice)]);
        near(knob->getValue(), automated[static_cast<size_t>(voice)], "host automation updates knob without detent snapping");

        semitone->setToggleState(true, juce::sendNotificationSync);
        near(processor.parameters.getRawParameterValue(semitoneID)->load(), 1.0, "semitone button updates host parameter");
        near(processor.parameters.getRawParameterValue(pitchID)->load(), automated[static_cast<size_t>(voice)],
             "enabling semitone mode keeps stored fine tuning");
        near(knob->getValue(), automated[static_cast<size_t>(voice)], "mode toggle preserves underlying knob value");
        setParameter(processor, semitoneID, 0.0f);
        require(!semitone->getToggleState(), "host semitone automation updates its toggle");
        setParameter(processor, pitchID, -7.5f);
        setParameter(processor, semitoneID, 1.0f);
        near(knob->getEffectiveValue(), -8.0, "host semitone mode rounds negative half-step ties in the knob");
        near(readout->getText().getDoubleValue(), -8.0, "host semitone mode refreshes the displayed pitch immediately");
        setParameter(processor, semitoneID, 0.0f);
        near(knob->getEffectiveValue(), -7.5, "disabling semitone mode restores the knob's fine value");
        near(readout->getText().getDoubleValue(), -7.5, "disabling semitone mode restores the fractional readout");

        knob->showTextBox();
        auto* textEditor = readout->getCurrentTextEditor();
        require(textEditor != nullptr, "pitch knob allows direct text entry");
        textEditor->setText(juce::String(typed[static_cast<size_t>(voice)], 3), false);
        knob->hideTextBox(false);
        near(processor.parameters.getRawParameterValue(pitchID)->load(), typed[static_cast<size_t>(voice)],
             "committing a fractional pitch readout updates host without quantisation");
        near(knob->snapValue(7.1, juce::Slider::notDragging), 7.1, "typed pitch bypasses continuous drag detents");
        near(knob->snapValue(7.1, juce::Slider::absoluteDrag), 7.0, "mouse drag has a light fifth detent");
        near(knob->snapValue(-12.1, juce::Slider::absoluteDrag), -12.0, "mouse drag has a lower octave detent");
        near(knob->snapValue(7.4, juce::Slider::absoluteDrag), 7.4, "mouse drag stays continuous outside detents");
        near(knob->snapValue(14.1, juce::Slider::absoluteDrag), 14.1, "stacked fifths remain continuously adjustable");

        const auto point = knob->getLocalBounds().getCentre().toFloat();
        const auto now = juce::Time::getCurrentTime();
        const juce::MouseEvent doubleClick(juce::Desktop::getInstance().getMainMouseSource(), point,
            juce::ModifierKeys::leftButtonModifier, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
            knob, knob, now, point, now, 2, false);
        const juce::MouseEvent fineDrag(juce::Desktop::getInstance().getMainMouseSource(), point,
            juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::shiftModifier,
            1.0f, 0.0f, 0.0f, 0.0f, 0.0f, knob, knob, now, point, now, 1, true);
        // No mouseDown is sent, so JUCE does not begin native cursor tracking;
        // the subclass still captures the drag modifiers used by snapValue.
        knob->mouseDrag(fineDrag);
        near(knob->snapValue(7.1, juce::Slider::absoluteDrag), 7.1, "Shift-drag bypasses continuous detents");
        knob->mouseDrag(doubleClick);
        near(knob->snapValue(7.1, juce::Slider::absoluteDrag), 7.0, "releasing Shift restores drag detents");
        knob->mouseDoubleClick(doubleClick);
        near(knob->getValue(), 0.0, "double-click resets every pitch knob to unity");
        near(processor.parameters.getRawParameterValue(pitchID)->load(), 0.0, "double-click reset reaches host parameter");
        if (voice == 0)
        {
            setParameter(processor, semitoneID, 1.0f);
            Mode3PitchSlider exactPitch;
            exactPitch.setSemitoneMode(true);
            for (const auto direction : {-1, 1})
            {
                setParameter(processor, pitchID, -0.5f * static_cast<float>(direction));
                // Host normalisation can move an exact half-step slightly to
                // either side; use the bound knob's actual audible baseline.
                const auto expectedPitch = knob->getEffectiveValue() + direction;
                const auto wheelTime = juce::Time(now.toMilliseconds() + direction + 2);
                const juce::MouseEvent wheelEvent(juce::Desktop::getInstance().getMainMouseSource(), point,
                    juce::ModifierKeys{}, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                    knob, knob, wheelTime, point, wheelTime, 0, false);
                juce::MouseWheelDetails wheel{};
                wheel.deltaY = static_cast<float>(direction);
                knob->mouseWheelMove(wheelEvent, wheel);
                near(processor.parameters.getRawParameterValue(pitchID)->load(), expectedPitch,
                     "bound semitone wheel steps from the actual effective pitch");
                // An unattached knob avoids float normalisation so both exact
                // ties exercise the zero-crossing regression deterministically.
                exactPitch.setValue(-0.5 * direction, juce::dontSendNotification);
                exactPitch.mouseWheelMove(wheelEvent, wheel);
                near(exactPitch.getValue(), 0.0,
                     "semitone wheel does not skip zero at exact half-step ties", 1.0e-12);
            }
            setParameter(processor, semitoneID, 0.0f);
        }
    }
    editor.reset();
    processor.setStateInformation(initialState.getData(), static_cast<int>(initialState.getSize()));
}

void testEffects(Mode3AudioProcessor& processor, FakePlayHead& playhead, juce::AudioBuffer<float>& output)
{
    juce::MemoryBlock original;
    processor.getStateInformation(original);
    useSingleUnityVoice(processor);
    const auto draw = [&](juce::int64 sample)
    {
        playhead.sample = sample;
        render(processor, output);
        return juce::AudioBuffer<float>(output);
    };
    const auto difference = [](const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
    {
        float maximum = 0.0f;
        for (int channel = 0; channel < a.getNumChannels(); ++channel)
            for (int sample = 0; sample < a.getNumSamples(); ++sample)
                maximum = std::max(maximum, std::abs(a.getSample(channel, sample) - b.getSample(channel, sample)));
        return maximum;
    };
    for (int voice = 0; voice < 3; ++voice)
    {
        near(processor.parameters.getRawParameterValue(Mode3AudioProcessor::voiceID(voice, "scrambleOn"))->load(),
             0.0, "new head scrambler defaults off");
        near(processor.parameters.getRawParameterValue(Mode3AudioProcessor::voiceID(voice, "filterOn"))->load(),
             0.0, "new head filter defaults off");
    }
    const auto dry = draw(12345);
    setParameter(processor, "v1.scrambleOn", 1.0f);
    setParameter(processor, "v1.scrambleSeed", 93.0f);
    const auto scrambled = draw(12345);
    require(difference(dry, scrambled) > 0.001f, "per-head scrambler changes loaded-file playback");
    draw(98000);
    near(difference(scrambled, draw(12345)), 0.0, "scramble pattern survives arbitrary transport seeks", 1.0e-6);
    setParameter(processor, "v1.scrambleMix", 0.0f);
    near(difference(dry, draw(12345)), 0.0, "zero scramble mix restores original audio", 1.0e-6);
    setParameter(processor, "v1.scrambleMix", 1.0f);
    setParameter(processor, "scramble.link", 1.0f);
    draw(12345);
    const auto linked = processor.getPlayheadPositions();
    near(linked[0], linked[1], "linked scrambler applies one source destination to all heads", 1.0e-8);
    near(linked[1], linked[2], "linked scrambler also drives muted heads", 1.0e-8);
    near(processor.parameters.getRawParameterValue("v1.scrambleSeed")->load(), 93.0,
         "global link preserves local pattern settings");
    setParameter(processor, "scramble.link", 0.0f);
    near(difference(scrambled, draw(12345)), 0.0, "unlink restores the individual scramble pattern", 1.0e-6);
    setParameter(processor, "v1.scrambleOn", 0.0f);

    setParameter(processor, "v2.filterOn", 1.0f);
    setParameter(processor, "v2.filterTone", 0.7f);
    near(difference(dry, draw(12345)), 0.0, "filter on silent second head leaves first head untouched", 1.0e-6);
    setParameter(processor, "v1.filterOn", 1.0f);
    setParameter(processor, "v1.filterTone", -0.7f);
    setParameter(processor, "v1.filterResonance", 0.4f);
    setParameter(processor, "v1.filterDrive", 0.2f);
    const auto filtered = draw(12345);
    require(difference(dry, filtered) > 0.001f, "filter is audible on the active head");
    draw(98000);
    near(difference(filtered, draw(12345)), 0.0, "filter state resets reproducibly on seeks", 1.0e-6);

    // Include every effect parameter, so seeds and local settings remain stored
    // even when the linked scrambler is overriding them.
    for (int voice = 0; voice < 3; ++voice)
    {
        const auto id = [&](const char* suffix) { return Mode3AudioProcessor::voiceID(voice, suffix); };
        setParameter(processor, id("scrambleOn"), 1.0f);
        setParameter(processor, id("scrambleMix"), 0.25f + static_cast<float>(voice) * 0.25f);
        setParameter(processor, id("scrambleSlices"), static_cast<float>(voice));
        setParameter(processor, id("scrambleEvolve"), voice == 1 ? 1.0f : 0.0f);
        setParameter(processor, id("scrambleSeed"), static_cast<float>(voice * 100 + 31));
        setParameter(processor, id("filterOn"), 1.0f);
        setParameter(processor, id("filterTone"), static_cast<float>(voice - 1) * 0.6f);
        setParameter(processor, id("filterResonance"), 0.2f + static_cast<float>(voice) * 0.2f);
        setParameter(processor, id("filterDrive"), 0.15f + static_cast<float>(voice) * 0.2f);
    }
    setParameter(processor, "scramble.link", 1.0f);
    setParameter(processor, "scramble.mix", 0.75f);
    setParameter(processor, "scramble.slices", 4.0f);
    setParameter(processor, "scramble.evolve", 1.0f);
    setParameter(processor, "scramble.seed", 61234.0f);
    juce::MemoryBlock effectsState;
    processor.getStateInformation(effectsState);
    auto stateXml = juce::AudioProcessor::getXmlFromBinary(effectsState.getData(), static_cast<int>(effectsState.getSize()));
    auto expected = juce::ValueTree::fromXml(*stateXml);
    processor.setStateInformation(original.getData(), static_cast<int>(original.getSize()));
    processor.setStateInformation(effectsState.getData(), static_cast<int>(effectsState.getSize()));
    for (const auto& child : expected)
    {
        const auto id = child.getProperty("id").toString();
        if (id.startsWith("scramble.") || id.contains(".scramble") || id.contains(".filter"))
            near(processor.parameters.getRawParameterValue(id)->load(), static_cast<double>(child.getProperty("value")),
                 "effect parameter restores: " + id.toStdString(), 0.01);
    }
    for (int index = expected.getNumChildren(); --index >= 0;)
    {
        const auto id = expected.getChild(index).getProperty("id").toString();
        if (id.startsWith("scramble.") || id.contains(".scramble") || id.contains(".filter"))
            expected.removeChild(index, nullptr);
    }
    expected.setProperty("version", 4, nullptr);
    juce::MemoryBlock earlier;
    juce::AudioProcessor::copyXmlToBinary(*expected.createXml(), earlier);
    processor.setStateInformation(earlier.getData(), static_cast<int>(earlier.getSize()));
    near(processor.parameters.getRawParameterValue("scramble.link")->load(), 0.0, "earlier presets do not inherit linked scrambling");
    for (int voice = 0; voice < 3; ++voice)
    {
        near(processor.parameters.getRawParameterValue(Mode3AudioProcessor::voiceID(voice, "scrambleOn"))->load(), 0.0,
             "earlier presets restore scrambler bypass");
        near(processor.parameters.getRawParameterValue(Mode3AudioProcessor::voiceID(voice, "filterOn"))->load(), 0.0,
             "earlier presets restore filter bypass");
    }
    processor.setStateInformation(original.getData(), static_cast<int>(original.getSize()));
    draw(0);
}

void writeFixture(const juce::File& file)
{
    juce::AudioBuffer<float> pcm(2, 11025);
    for (int i = 0; i < pcm.getNumSamples(); ++i)
    {
        pcm.setSample(0, i, 0.25f);
        pcm.setSample(1, i, -0.125f);
    }
    std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
    require(stream != nullptr, "temporary WAV stream opens");
    juce::WavAudioFormat format;
    const auto options = juce::AudioFormatWriterOptions()
                             .withSampleRate(22050.0)
                             .withChannelLayout(juce::AudioChannelSet::stereo())
                             .withBitsPerSample(24);
    auto writer = format.createWriterFor(stream, options);
    require(writer != nullptr, "temporary WAV writer opens");
    require(writer->writeFromAudioSampleBuffer(pcm, 0, pcm.getNumSamples()), "temporary WAV writes");
}

void waitForFile(Mode3AudioProcessor& processor, const juce::String& expectedName)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (processor.getClipName() != expectedName && std::chrono::steady_clock::now() < deadline)
        juce::Thread::sleep(2);
    require(processor.getClipName() == expectedName, "asynchronous replacement finished within ten seconds");
}

juce::MemoryBlock stateWithPath(const juce::MemoryBlock& original, const juce::String& path)
{
    auto xml = juce::AudioProcessor::getXmlFromBinary(original.getData(), static_cast<int>(original.getSize()));
    require(xml != nullptr, "saved processor state decodes");
    auto tree = juce::ValueTree::fromXml(*xml);
    tree.setProperty("sourcePath", path, nullptr);
    auto replacement = tree.createXml();
    require(replacement != nullptr, "edited state encodes");
    juce::MemoryBlock result;
    juce::AudioProcessor::copyXmlToBinary(*replacement, result);
    return result;
}

// A ramp gives every source frame an identifiable value; a constant fixture
// cannot detect an ignored trim or a playhead escaping its selected fragment.
void writeSelectionFixture(const juce::File& file)
{
    juce::AudioBuffer<float> pcm(2, 48000);
    for (int frame = 0; frame < pcm.getNumSamples(); ++frame)
    {
        const auto value = 0.1f + 0.6f * static_cast<float>(frame) / 48000.0f;
        pcm.setSample(0, frame, value);
        pcm.setSample(1, frame, -0.25f * value);
    }
    std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
    require(stream != nullptr, "fragment fixture stream opens");
    juce::WavAudioFormat format;
    const auto options = juce::AudioFormatWriterOptions().withSampleRate(sampleRate)
        .withChannelLayout(juce::AudioChannelSet::stereo()).withBitsPerSample(24);
    auto writer = format.createWriterFor(stream, options);
    require(writer != nullptr && writer->writeFromAudioSampleBuffer(pcm, 0, pcm.getNumSamples()),
            "fragment fixture WAV writes");
}

void expectSelection(const juce::Range<double>& actual, double start, double end,
                     const std::string& message, double tolerance = 1.0e-8)
{
    near(actual.getStart(), start, message + " start", tolerance);
    near(actual.getEnd(), end, message + " end", tolerance);
}

void testSharedLoopSelection()
{
    juce::AudioProcessor::setTypeOfNextNewPlugin(mode3::test::hostedWrapper);
    Mode3AudioProcessor processor;
    FakePlayHead playhead;
    processor.setPlayHead(&playhead);
    processor.setNonRealtime(true);
    processor.prepareToPlay(sampleRate, blockSize);
    juce::AudioBuffer<float> output(2, blockSize);
    const juce::TemporaryFile fixture(".wav");
    writeSelectionFixture(fixture.getFile());
    processor.loadFile(fixture.getFile());
    render(processor, output);
    useSingleUnityVoice(processor);
    expectSelection(processor.getLoopSelection(), 0.0, 1.0, "a new file uses the full source");

    processor.setLoopSelection({0.25, 0.5});
    expectSelection(processor.getLoopSelection(), 0.25, 0.5, "one shared fragment is selected");
    const auto draw = [&](juce::int64 sample)
    {
        playhead.sample = sample;
        render(processor, output);
    };
    const auto sourceAt = [](double frame) { return 0.1 + 0.6 * frame / 48000.0; };
    draw(0);
    near(output.getSample(0, 0), sourceAt(12000), "forward playback begins at the fragment's first frame", 2.0e-6);
    near(output.getSample(1, 200), -0.25 * sourceAt(12200), "fragment keeps the source stereo channels", 2.0e-6);
    draw(11900);
    near(output.getSample(0, 99), sourceAt(23999), "forward playback includes the last selected frame", 2.0e-6);
    near(output.getSample(0, 100), sourceAt(12000), "forward playback wraps inside the fragment", 2.0e-6);

    setParameter(processor, "v1.reverse", 1.0f);
    draw(0);
    near(output.getSample(0, 0), sourceAt(23999), "reverse begins at the fragment's final frame", 2.0e-6);
    draw(11900);
    near(output.getSample(0, 99), sourceAt(12000), "reverse includes the fragment's first frame", 2.0e-6);
    near(output.getSample(0, 100), sourceAt(23999), "reverse wraps inside the same fragment", 2.0e-6);

    // Muted heads still move. Their displayed positions must be relative to
    // the full source waveform rather than filling the entire display again.
    const std::array<float, 3> pitch{{0.0f, -12.0f, 12.0f}};
    for (int voice = 0; voice < 3; ++voice)
    {
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "pitch"), pitch[static_cast<size_t>(voice)]);
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "reverse"), voice == 1 ? 1.0f : 0.0f);
    }
    draw(17000);
    const auto positions = processor.getPlayheadPositions();
    for (size_t voice = 0; voice < positions.size(); ++voice)
    {
        const auto speed = std::exp2(pitch[voice] / 12.0);
        auto frame = std::fmod((voice == 1 ? 11999.0 : 0.0)
                              + (voice == 1 ? -speed : speed) * (17000.0 + blockSize), 12000.0);
        if (frame < 0.0)
            frame += 12000.0;
        near(positions[voice], (12000.0 + frame) / 48000.0,
             "all head positions map to the shared fragment within the full waveform", 1.0e-8);
        require(positions[voice] >= 0.25 && positions[voice] < 0.5,
                "each independently pitched or reversed head remains inside the fragment");
    }

    // Selection edits during continuous transport must seek to the current
    // host time, rather than momentarily restarting at the fragment's start.
    useSingleUnityVoice(processor);
    processor.setLoopSelection({0.5, 0.75});
    draw(17000 + blockSize);
    near(output.getSample(0, 0), sourceAt(24000 + (17000 + blockSize) % 12000),
         "editing the fragment preserves deterministic host timeline phase", 2.0e-6);
    processor.setLoopSelection({0.25, 0.5});

    // Pattern repeats on the selected source duration, not the full file's
    // duration, for both independent and linked scrambling.
    for (const bool linked : {false, true})
    {
        setParameter(processor, "v1.scrambleOn", 1.0f);
        setParameter(processor, "v1.scrambleSeed", 93.0f);
        setParameter(processor, "v1.scrambleSlices", 2.0f);
        setParameter(processor, "v1.pitch", 12.0f);
        setParameter(processor, "scramble.link", linked ? 1.0f : 0.0f);
        setParameter(processor, "scramble.seed", 93.0f);
        setParameter(processor, "scramble.slices", 2.0f);
        draw(4100);
        const juce::AudioBuffer<float> reference(output);
        draw(16100);
        for (int sample = 0; sample < blockSize; ++sample)
        {
            near(output.getSample(0, sample), reference.getSample(0, sample),
                 "scrambler pattern repeats after one selected source duration", 2.0e-6);
            require(output.getSample(0, sample) >= 0.24999f && output.getSample(0, sample) <= 0.40001f,
                    "scrambling reads only the shared source fragment");
        }
        processor.setLoopSelection({0.5, 0.75});
        draw(4100);
        for (int sample = 0; sample < blockSize; ++sample)
            near(output.getSample(0, sample) - reference.getSample(0, sample), 0.15,
                 "moving a fragment moves the same scramble pattern to the new source range", 2.0e-6);
        processor.setLoopSelection({0.25, 0.5});
    }
    setParameter(processor, "v1.scrambleOn", 0.0f);
    setParameter(processor, "scramble.link", 0.0f);
    useSingleUnityVoice(processor);
    draw(0);
    juce::MemoryBlock selectedState;
    processor.getStateInformation(selectedState);
    processor.resetLoopSelection();
    expectSelection(processor.getLoopSelection(), 0.0, 1.0, "reset restores the full source");
    processor.setStateInformation(selectedState.getData(), static_cast<int>(selectedState.getSize()));
    draw(0); // Offline rendering must await the restored file and its selection.
    expectSelection(processor.getLoopSelection(), 0.25, 0.5, "session restore keeps the selected fragment");
    near(output.getSample(0, 0), sourceAt(12000), "restored audio uses the selected fragment immediately", 2.0e-6);

    processor.loadFile(fixture.getFile());
    draw(0);
    expectSelection(processor.getLoopSelection(), 0.0, 1.0, "loading a file explicitly resets the selection");
    // Queue a restore and replace it immediately: a stale load must never
    // attach its selection to the later user-requested file.
    processor.setStateInformation(selectedState.getData(), static_cast<int>(selectedState.getSize()));
    processor.loadFile(fixture.getFile());
    draw(0);
    expectSelection(processor.getLoopSelection(), 0.0, 1.0, "new file supersedes an in-flight restored selection");

    const auto savedXml = juce::AudioProcessor::getXmlFromBinary(selectedState.getData(),
                                                               static_cast<int>(selectedState.getSize()));
    require(savedXml != nullptr, "fragment state decodes");
    const auto selectedTree = juce::ValueTree::fromXml(*savedXml);
    const auto restoreTree = [&](const juce::ValueTree& tree)
    {
        juce::MemoryBlock state;
        juce::AudioProcessor::copyXmlToBinary(*tree.createXml(), state);
        processor.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        draw(0);
    };
    auto legacy = selectedTree.createCopy();
    legacy.removeProperty("loopStart", nullptr);
    legacy.removeProperty("loopEnd", nullptr);
    legacy.setProperty("version", 5, nullptr);
    restoreTree(legacy);
    expectSelection(processor.getLoopSelection(), 0.0, 1.0, "older sessions restore full-source playback");
    near(output.getSample(0, 0), sourceAt(0), "older session audio begins at the source start", 2.0e-6);
    for (int kind = 0; kind < 5; ++kind)
    {
        auto malformed = selectedTree.createCopy();
        if (kind == 0)
            malformed.setProperty("loopEnd", "not a number", nullptr);
        else if (kind == 1)
            malformed.setProperty("loopStart", 0.75, nullptr);
        else if (kind == 2)
            malformed.setProperty("loopStart", 0.5, nullptr);
        else if (kind == 3)
            malformed.setProperty("loopStart", std::numeric_limits<double>::quiet_NaN(), nullptr);
        else
            malformed.removeProperty("loopEnd", nullptr);
        restoreTree(malformed);
        expectSelection(processor.getLoopSelection(), 0.0, 1.0,
                        "malformed stored selections fall back to the full source");
    }

    const auto missingPath = fixture.getFile().getSiblingFile("Mode3-fragment-missing-" + juce::Uuid().toString() + ".wav")
                                 .getFullPathName();
    const auto missingState = stateWithPath(selectedState, missingPath);
    processor.setStateInformation(missingState.getData(), static_cast<int>(missingState.getSize()));
    draw(0);
    require(processor.getDisplayClip() == nullptr, "a missing fragment source does not keep stale audio");
    expectSelection(processor.getLoopSelection(), 0.25, 0.5, "missing source retains its saved fragment");
    juce::MemoryBlock resavedMissing;
    processor.getStateInformation(resavedMissing);
    const auto missingXml = juce::AudioProcessor::getXmlFromBinary(resavedMissing.getData(),
                                                                 static_cast<int>(resavedMissing.getSize()));
    require(missingXml != nullptr, "missing-source fragment state can be resaved");
    const auto missingTree = juce::ValueTree::fromXml(*missingXml);
    near(static_cast<double>(missingTree.getProperty("loopStart")), 0.25, "resave keeps missing-source fragment start");
    near(static_cast<double>(missingTree.getProperty("loopEnd")), 0.5, "resave keeps missing-source fragment end");
    restoreTree(selectedTree);

    processor.setLoopSelection({0.999999, 1.0});
    const auto tiny = processor.getLoopSelection();
    require(tiny.getLength() >= 1.0 / 48000.0 - 1.0e-12 && tiny.getEnd() <= 1.0,
            "a tiny selection retains at least one real source frame");
    draw(0);
    require(output.getMagnitude(0, blockSize) > 0.1f, "a one-frame fragment stays playable");
    processor.setLoopSelection({-0.2, 1.2});
    expectSelection(processor.getLoopSelection(), 0.0, 1.0, "out-of-range selection clamps to the source");
    processor.setLoopSelection({std::numeric_limits<double>::quiet_NaN(), 0.5});
    expectSelection(processor.getLoopSelection(), 0.0, 1.0, "nonfinite edits cannot corrupt the selected range");

    processor.setPlayHead(nullptr);
    processor.setPreviewPlaying(true);
    processor.setLoopSelection({0.25, 0.5});
    render(processor, output);
    near(output.getSample(0, 0), sourceAt(12000), "local preview starts at the selected fragment", 2.0e-6);
    render(processor, output);
    processor.setLoopSelection({0.5, 0.75});
    render(processor, output);
    near(output.getSample(0, 0), sourceAt(24000), "editing a local preview restarts at the new fragment", 2.0e-6);
    processor.releaseResources();
}

void testLoopSelectionGestures()
{
    juce::AudioProcessor::setTypeOfNextNewPlugin(mode3::test::hostedWrapper);
    Mode3AudioProcessor processor;
    processor.setNonRealtime(true);
    processor.prepareToPlay(sampleRate, blockSize);
    processor.loadDemo();
    juce::AudioBuffer<float> output(2, blockSize);
    render(processor, output);
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    auto* waveform = dynamic_cast<Mode3Waveform*>(editor->findChildWithID("waveform"));
    auto* reset = dynamic_cast<juce::Button*>(editor->findChildWithID("selection.reset"));
    require(waveform != nullptr && reset != nullptr && static_cast<bool>(reset->onClick),
            "waveform and shared-selection reset are available");
    const auto plot = waveform->getPlotBounds();
    require(plot.getWidth() > 100.0f && plot.getHeight() > 0.0f, "waveform has usable selection geometry");
    const auto pointAt = [&](double position)
    {
        return juce::Point<float>{plot.getX() + plot.getWidth() * static_cast<float>(position), plot.getCentreY()};
    };
    const auto event = [&](double position, double start, bool dragged, bool shift)
    {
        const auto now = juce::Time::getCurrentTime();
        return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), pointAt(position),
            juce::ModifierKeys::leftButtonModifier | (shift ? juce::ModifierKeys::shiftModifier : 0),
            1.0f, 0.0f, 0.0f, 0.0f, 0.0f, waveform, waveform, now, pointAt(start), now, 1, dragged);
    };
    const auto drag = [&](double start, double end, bool shift = false)
    {
        waveform->mouseDown(event(start, start, false, shift));
        waveform->mouseDrag(event(end, start, true, shift));
        waveform->mouseUp(event(end, start, true, shift));
    };
    waveform->mouseDown(event(0.2, 0.2, false, false));
    waveform->mouseDrag(event(0.6, 0.2, true, false));
    expectSelection(processor.getLoopSelection(), 0.0, 1.0,
                    "drag previews do not repeatedly change audio playback");
    waveform->mouseUp(event(0.6, 0.2, true, false));
    expectSelection(processor.getLoopSelection(), 0.2, 0.6, "releasing a drag commits the shared fragment", 1.0e-5);
    drag(0.4, 0.55);
    expectSelection(processor.getLoopSelection(), 0.35, 0.75, "dragging within a fragment moves it", 1.0e-5);
    drag(0.35, 0.15);
    expectSelection(processor.getLoopSelection(), 0.15, 0.75, "left handle edits only the start", 1.0e-5);
    drag(0.75, 0.85);
    expectSelection(processor.getLoopSelection(), 0.15, 0.85, "right handle edits only the end", 1.0e-5);
    drag(0.8, 0.3, true);
    expectSelection(processor.getLoopSelection(), 0.3, 0.8, "Shift-drag creates a new selection in either direction", 1.0e-5);
    drag(0.5, 1.2);
    expectSelection(processor.getLoopSelection(), 0.5, 1.0, "moving beyond the end keeps the fragment length", 1.0e-5);
    waveform->mouseDown(event(0.2, 0.2, false, false));
    waveform->mouseUp(event(0.2, 0.2, false, false));
    expectSelection(processor.getLoopSelection(), 0.5, 1.0, "a click leaves the existing fragment intact", 1.0e-5);
    waveform->zoomToSelection();
    const auto zoomed = waveform->getViewRange();
    require(zoomed.getStart() <= 0.5 && zoomed.getEnd() >= 1.0 - 1.0e-5 && zoomed.getLength() < 1.0,
            "zoom focuses the shared fragment with room around its edges");
    drag((0.6 - zoomed.getStart()) / zoomed.getLength(),
         (0.8 - zoomed.getStart()) / zoomed.getLength(), true);
    expectSelection(processor.getLoopSelection(), 0.6, 0.8,
                    "zoomed gestures still select the correct full-source coordinates", 1.0e-5);
    waveform->showFullSource();
    expectSelection(waveform->getViewRange(), 0.0, 1.0, "full-source zoom reveals the whole file again");
    waveform->mouseDown(event(0.2, 0.2, false, false));
    waveform->mouseDrag(event(0.4, 0.2, true, false));
    require(waveform->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)), "Escape cancels an active fragment drag");
    waveform->mouseUp(event(0.4, 0.2, true, false));
    expectSelection(processor.getLoopSelection(), 0.6, 0.8, "Escape leaves the committed fragment unchanged", 1.0e-5);
    expectSelection(waveform->getSelection(), 0.6, 0.8, "Escape restores the committed highlight", 1.0e-5);
    reset->onClick();
    expectSelection(processor.getLoopSelection(), 0.0, 1.0, "Reset selection reaches the processor");

    // A decode may finish between two UI timer ticks. The drag still refers
    // to source A, so committing it must not crop newly published source B.
    const auto previousClip = waveform->getClip();
    waveform->mouseDown(event(0.2, 0.2, false, false));
    waveform->mouseDrag(event(0.6, 0.2, true, false));
    processor.loadDemo();
    render(processor, output); // Waits for the new source without pumping UI timers.
    const auto replacementClip = processor.getDisplayClip();
    require(replacementClip != nullptr && replacementClip != previousClip,
            "source replacement completes while a waveform drag is active");
    require(waveform->getClip() == previousClip,
            "waveform retains the old source until the next UI refresh");
    waveform->mouseUp(event(0.6, 0.2, true, false));
    expectSelection(processor.getLoopSelection(), 0.0, 1.0,
                    "a stale drag cannot apply its selection to a replacement source");
    require(waveform->getClip() == replacementClip,
            "releasing a stale drag refreshes the waveform to the replacement source");
    expectSelection(waveform->getSelection(), 0.0, 1.0,
                    "replacement waveform displays its full-source selection");

    waveform->setSelection({0.25, 0.75}, false);
    drag(0.3, 0.6, true);
    expectSelection(waveform->getSelection(), 0.25, 0.75, "host-controlled waveform rejects local selection edits");
    expectSelection(processor.getLoopSelection(), 0.0, 1.0, "disabled waveform cannot change processor selection");
    editor.reset();
    processor.releaseResources();
}

void testVoiceMutes(Mode3AudioProcessor& processor, FakePlayHead& playhead,
                   juce::AudioBuffer<float>& output)
{
    const std::array<float, 3> levels{{-6.0f, -12.0f, -18.0f}};
    double totalGain = 0.0;
    for (int voice = 0; voice < 3; ++voice)
    {
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "gain"), levels[static_cast<size_t>(voice)]);
        totalGain += juce::Decibels::decibelsToGain(levels[static_cast<size_t>(voice)]);
    }
    const auto nextBlock = [&]
    {
        playhead.sample += blockSize;
        render(processor, output);
    };
    nextBlock();
    const auto fullLevel = 0.25 * totalGain;
    near(output.getSample(0, blockSize - 1), fullLevel, "all unmuted heads sum independently");

    for (int voice = 0; voice < 3; ++voice)
    {
        const auto index = static_cast<size_t>(voice);
        const auto muteID = Mode3AudioProcessor::voiceID(voice, "mute");
        const auto gain = juce::Decibels::decibelsToGain(levels[index]);
        const auto mutedLevel = 0.25 * (totalGain - gain);
        const auto phaseBefore = processor.getPlayheadPositions()[index];
        setParameter(processor, muteID, 1.0f);
        nextBlock();
        require(output.getSample(0, 0) > mutedLevel && output.getSample(0, 0) < fullLevel,
                "muting begins with a gain ramp rather than an abrupt cut");
        near(output.getSample(0, blockSize - 1), mutedLevel, "mute removes only the selected head");
        near(output.getSample(1, blockSize - 1), -0.5 * mutedLevel, "mute covers both source channels");
        near(processor.parameters.getRawParameterValue(Mode3AudioProcessor::voiceID(voice, "gain"))->load(),
             levels[index], "muting preserves the head's level setting");
        near(processor.getPlayheadPositions()[index],
             std::fmod(phaseBefore + static_cast<double>(blockSize) / (sampleRate * 0.5), 1.0),
             "muted playhead continues advancing", 1.0e-8);
        setParameter(processor, muteID, 0.0f);
        nextBlock();
        require(output.getSample(0, 0) > mutedLevel && output.getSample(0, 0) < fullLevel,
                "unmuting ramps back to the preserved level");
        near(output.getSample(0, blockSize - 1), fullLevel, "unmute restores the head's contribution");
    }

    setParameter(processor, "v1.mute", 1.0f);
    setParameter(processor, "v3.mute", 1.0f);
    juce::MemoryBlock mutedState;
    processor.getStateInformation(mutedState);
    setParameter(processor, "v1.mute", 0.0f);
    setParameter(processor, "v3.mute", 0.0f);
    processor.setStateInformation(mutedState.getData(), static_cast<int>(mutedState.getSize()));
    nextBlock();
    for (int voice = 0; voice < 3; ++voice)
        near(processor.parameters.getRawParameterValue(Mode3AudioProcessor::voiceID(voice, "mute"))->load(),
             voice == 1 ? 0.0 : 1.0, "each mute restores from saved state");
    near(output.getSample(0, blockSize - 1), 0.25 * juce::Decibels::decibelsToGain(levels[1]),
         "restored mute state changes the rendered mix");

    setParameter(processor, "v2.mute", 1.0f);
    nextBlock();
    near(output.getMagnitude(0, 256, 256), 0.0, "all-muted mix is silent after the smoothing ramp");
    nextBlock();
    near(output.getMagnitude(0, blockSize), 0.0, "all-muted mix remains silent");

    auto xml = juce::AudioProcessor::getXmlFromBinary(mutedState.getData(), static_cast<int>(mutedState.getSize()));
    require(xml != nullptr, "mute state decodes for legacy compatibility test");
    auto legacyTree = juce::ValueTree::fromXml(*xml);
    int removed = 0;
    for (int child = legacyTree.getNumChildren() - 1; child >= 0; --child)
        if (legacyTree.getChild(child).getProperty("id").toString().endsWith(".mute"))
        {
            legacyTree.removeChild(child, nullptr);
            ++removed;
        }
    require(removed == 3, "legacy fixture omits all newly added mute parameters");
    juce::MemoryBlock legacyState;
    juce::AudioProcessor::copyXmlToBinary(*legacyTree.createXml(), legacyState);
    processor.setStateInformation(legacyState.getData(), static_cast<int>(legacyState.getSize()));
    nextBlock();
    for (int voice = 0; voice < 3; ++voice)
        near(processor.parameters.getRawParameterValue(Mode3AudioProcessor::voiceID(voice, "mute"))->load(),
             0.0, "old sessions restore heads unmuted instead of inheriting current mutes");
    near(output.getSample(0, blockSize - 1), fullLevel, "legacy state preserves the original audible mix");
    useSingleUnityVoice(processor);
}

void testEffectsEditorBindings(Mode3AudioProcessor& processor)
{
    juce::MemoryBlock original;
    processor.getStateInformation(original);
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    const auto button = [&](const juce::String& id)
    {
        auto* control = dynamic_cast<juce::Button*>(editor->findChildWithID(id));
        require(control != nullptr && control->getName().isNotEmpty(), "named effects button exists: " + id.toStdString());
        return control;
    };
    const auto slider = [&](const juce::String& id)
    {
        auto* control = dynamic_cast<juce::Slider*>(editor->findChildWithID(id));
        require(control != nullptr && control->getName().isNotEmpty(), "named effects slider exists: " + id.toStdString());
        return control;
    };
    const auto raw = [&](const juce::String& id) { return processor.parameters.getRawParameterValue(id)->load(); };
    button("view.effects")->onClick();
    require(slider("v1.scrambleMix")->isVisible(), "Effects view exposes its controls");
    require(!slider("v1.pitch")->isVisible(), "Effects view hides voice pitch controls");
    for (int voice = 0; voice < 3; ++voice)
    {
        const auto id = [voice](const juce::String& suffix) { return Mode3AudioProcessor::voiceID(voice, suffix); };
        for (const auto* suffix : {"scrambleOn", "scrambleEvolve", "scrambleSeed", "filterOn"})
            button(id(suffix));
        for (const auto* suffix : {"scrambleMix", "filterTone", "filterResonance", "filterDrive"})
            slider(id(suffix));
        auto* slices = dynamic_cast<juce::ComboBox*>(editor->findChildWithID(id("scrambleSlices")));
        require(slices != nullptr && slices->getNumItems() == 5, "each voice exposes all five loop division choices");
    }
    setParameter(processor, "scramble.link", 0.0f);
    setParameter(processor, "v1.scrambleOn", 1.0f);
    setParameter(processor, "v2.scrambleOn", 0.0f);
    setParameter(processor, "v1.filterOn", 1.0f);
    setParameter(processor, "v1.scrambleMix", 0.37f);
    near(slider("v1.scrambleMix")->getValue(), 0.37, "Scrambler host automation updates the local mix");
    slider("v1.scrambleMix")->setValue(0.61, juce::sendNotificationSync);
    near(raw("v1.scrambleMix"), 0.61, "local Scrambler mix editing reaches its parameter");
    auto* localSlices = dynamic_cast<juce::ComboBox*>(editor->findChildWithID("v1.scrambleSlices"));
    localSlices->setSelectedId(5, juce::sendNotificationSync);
    near(raw("v1.scrambleSlices"), 4.0, "loop division menu maps to its choice parameter");
    setParameter(processor, "v1.scrambleSeed", 65535.0f);
    button("v1.scrambleSeed")->onClick();
    near(raw("v1.scrambleSeed"), 0.0, "local Shuffle wraps to a saved deterministic seed");

    button("scramble.link")->setToggleState(true, juce::sendNotificationSync);
    near(raw("scramble.link"), 1.0, "Link button updates its host parameter");
    require(!button("v1.scrambleOn")->isEnabled() && !slider("v1.scrambleMix")->isEnabled()
            && !localSlices->isEnabled() && !button("v1.scrambleEvolve")->isEnabled()
            && !button("v1.scrambleSeed")->isEnabled(), "linking disables every local Scrambler control");
    near(raw("v1.scrambleMix"), 0.61, "linking preserves local Scrambler settings");
    near(raw("v1.scrambleOn"), 1.0, "linking preserves local Scrambler enable state");
    require(button("v1.filterOn")->isEnabled() && slider("v1.filterTone")->isEnabled(),
            "Scrambler linking leaves enabled per-voice filters editable");
    slider("v1.filterTone")->setValue(-0.42, juce::sendNotificationSync);
    near(raw("v1.filterTone"), -0.42, "local filter editing remains independent while linked");
    slider("scramble.mix")->setValue(0.82, juce::sendNotificationSync);
    near(raw("scramble.mix"), 0.82, "linked Scrambler mix editing reaches its parameter");
    near(raw("v1.scrambleMix"), 0.61, "linked edits do not overwrite stored local mix");
    setParameter(processor, "scramble.seed", 65535.0f);
    button("scramble.seed")->onClick();
    near(raw("scramble.seed"), 0.0, "linked Shuffle wraps its saved seed");
    setParameter(processor, "scramble.link", 0.0f);
    require(button("v1.scrambleOn")->isEnabled() && slider("v1.scrambleMix")->isEnabled(),
            "host unlink automation restores previously enabled local controls");
    require(!slider("v2.scrambleMix")->isEnabled(), "unlinking preserves another voice's bypass state");
    require(!slider("scramble.mix")->isEnabled(), "unlinked global controls do not imply an active override");
    button("view.voices")->onClick();
    require(slider("v1.pitch")->isVisible() && !slider("v1.scrambleMix")->isVisible(),
            "Voices view restores the original controls");
    editor.reset();
    processor.setStateInformation(original.getData(), static_cast<int>(original.getSize()));
}

void saveSnapshot(Mode3AudioProcessor& processor, const juce::File& output,
                  int width = 0, int height = 0,
                  std::optional<std::array<double, 3>> positions = std::nullopt,
                  bool effectsView = false, bool zoomSelection = false, bool renderView = false)
{
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    require(editor != nullptr, "plugin editor creates");
    require(editor->getWidth() >= 820 && editor->getHeight() >= 610, "editor has expected usable dimensions");
    if (width > 0 && height > 0)
        editor->setSize(width, height);
    if (effectsView)
    {
        auto* tab = dynamic_cast<juce::Button*>(editor->findChildWithID("view.effects"));
        require(tab != nullptr && static_cast<bool>(tab->onClick), "effects view is available");
        tab->onClick();
    }
    if (renderView)
    {
        auto* tab = dynamic_cast<juce::Button*>(editor->findChildWithID("view.render"));
        require(tab != nullptr && static_cast<bool>(tab->onClick), "render view is available");
        tab->onClick();
    }
    if (zoomSelection)
    {
        auto* zoom = dynamic_cast<juce::Button*>(editor->findChildWithID("selection.zoom"));
        require(zoom != nullptr && zoom->isEnabled() && static_cast<bool>(zoom->onClick),
                "selected fragment can be magnified for visual review");
        zoom->onClick();
    }
    editor->setVisible(true);
    for (auto* child : editor->getChildren())
    {
        if (auto* waveform = dynamic_cast<Mode3Waveform*>(child); waveform != nullptr && positions.has_value())
            waveform->setPositions(*positions);
        if (child->isVisible() && (dynamic_cast<juce::Button*>(child) != nullptr
            || dynamic_cast<juce::Slider*>(child) != nullptr
            || dynamic_cast<juce::ComboBox*>(child) != nullptr
            || dynamic_cast<juce::Label*>(child) != nullptr))
        {
            require(!child->getBounds().isEmpty(), "editor control has usable bounds");
            require(editor->getLocalBounds().contains(child->getBounds()), "editor control stays inside the window");
        }
    }
    auto image = editor->createComponentSnapshot(editor->getLocalBounds(), true, 1.0f);
    require(image.isValid(), "editor snapshot renders");
    require(output.getParentDirectory().createDirectory().wasOk(), "snapshot directory is available");
    if (output.existsAsFile())
        require(output.deleteFile(), "old snapshot can be replaced");
    auto stream = output.createOutputStream();
    require(stream != nullptr, "snapshot stream opens");
    juce::PNGImageFormat png;
    require(png.writeImageToStream(image, *stream), "editor snapshot writes as PNG");
    std::cout << "Editor snapshot: " << output.getFullPathName() << '\n';
}

// Opt-in visual fixtures keep the normal regression run small while making the
// actual JUCE editor reviewable at its supported sizes and important UI states.
void saveSnapshotMatrix(Mode3AudioProcessor& processor, FakePlayHead& playhead,
                        juce::AudioBuffer<float>& output, const juce::File& destination)
{
    const auto variant = [&](const juce::String& suffix)
    {
        return destination.getSiblingFile(destination.getFileNameWithoutExtension() + "-" + suffix + ".png");
    };
    const std::array<float, 3> pitches{{-12.0f, -7.0f, 7.0f}};
    for (int voice = 0; voice < 3; ++voice)
    {
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "pitch"), pitches[static_cast<size_t>(voice)]);
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "semitone"), 0.0f);
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "reverse"), voice == 1 ? 0.0f : 1.0f);
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "mute"), 0.0f);
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "gain"), -8.0f - 2.0f * static_cast<float>(voice));
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "pan"), static_cast<float>(voice - 1) * 0.55f);
    }
    setParameter(processor, "master", -3.0f);
    setParameter(processor, "fade", 7.5f);
    playhead.sample = 75000;
    render(processor, output);
    saveSnapshot(processor, destination);
    saveSnapshot(processor, variant("minimum"), 900, 760);
    saveSnapshot(processor, variant("large"), 1500, 1100);

    processor.setLoopSelection({0.18, 0.62});
    render(processor, output);
    saveSnapshot(processor, variant("fragment"));
    saveSnapshot(processor, variant("fragment-minimum"), 900, 760);
    saveSnapshot(processor, variant("fragment-effects-minimum"), 900, 760, std::nullopt, true);
    saveSnapshot(processor, variant("fragment-zoomed"), 0, 0, std::nullopt, false, true);
    processor.setRenderFolder(destination.getParentDirectory().getChildFile("render-preview"));
    auto renderOptions = processor.getRenderOptions();
    renderOptions.unit = mode3::RenderOptions::Unit::bars;
    renderOptions.length = 4.0;
    renderOptions.boundaryCrossfade = true;
    renderOptions.crossfadeMs = 20.0;
    processor.setRenderOptions(renderOptions);
    saveSnapshot(processor, variant("render"), 0, 0, std::nullopt, false, false, true);
    require(processor.startRender(), "visual fixture starts a real WAV render");
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 10000.0;
    while (processor.getRenderState().busy && juce::Time::getMillisecondCounterHiRes() < deadline)
        juce::Thread::sleep(2);
    require(!processor.getRenderState().busy && processor.getRenderState().file.existsAsFile(),
            "visual fixture completes a real WAV export");
    saveSnapshot(processor, variant("render-ready"), 0, 0, std::nullopt, false, false, true);
    saveSnapshot(processor, variant("render-minimum"), 900, 760, std::nullopt, false, false, true);
    processor.resetLoopSelection();
    render(processor, output);

    const std::array<float, 3> tuningPitches{{7.35f, -7.5f, 14.25f}};
    for (int voice = 0; voice < 3; ++voice)
    {
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "pitch"), tuningPitches[static_cast<size_t>(voice)]);
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "semitone"), voice == 1 ? 1.0f : 0.0f);
    }
    render(processor, output);
    saveSnapshot(processor, variant("tuning-modes"), 900, 760);
    for (int voice = 0; voice < 3; ++voice)
    {
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "pitch"), pitches[static_cast<size_t>(voice)]);
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "semitone"), 0.0f);
    }
    render(processor, output);

    setParameter(processor, "v2.mute", 1.0f);
    saveSnapshot(processor, variant("muted-overlap"), 900, 760, std::array<double, 3>{{0.0, 0.0, 0.0}});

    setParameter(processor, "scramble.link", 0.0f);
    for (int voice = 0; voice < 3; ++voice)
    {
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "mute"), 0.0f);
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "scrambleOn"), voice == 2 ? 0.0f : 1.0f);
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "scrambleMix"), 0.45f + 0.2f * static_cast<float>(voice));
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "scrambleSlices"), static_cast<float>(voice + 1));
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "scrambleEvolve"), voice == 1 ? 1.0f : 0.0f);
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "filterOn"), 1.0f);
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "filterTone"), static_cast<float>(voice - 1) * 0.55f);
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "filterResonance"), 0.25f + 0.15f * static_cast<float>(voice));
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "filterDrive"), 0.1f + 0.2f * static_cast<float>(voice));
    }
    render(processor, output);
    saveSnapshot(processor, variant("effects"), 0, 0, std::nullopt, true);
    saveSnapshot(processor, variant("effects-minimum"), 900, 760, std::nullopt, true);
    setParameter(processor, "scramble.link", 1.0f);
    setParameter(processor, "scramble.mix", 0.8f);
    setParameter(processor, "scramble.slices", 3.0f);
    setParameter(processor, "scramble.evolve", 1.0f);
    render(processor, output);
    saveSnapshot(processor, variant("effects-linked"), 900, 760, std::nullopt, true);

    juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Standalone);
    Mode3AudioProcessor preview;
    preview.setNonRealtime(true);
    preview.prepareToPlay(sampleRate, blockSize);
    saveSnapshot(preview, variant("empty"));
    preview.loadDemo();
    preview.setPreviewPlaying(true);
    render(preview, output);
    saveSnapshot(preview, variant("standalone"));
    preview.releaseResources();
}
}

int main(int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    testSharedLoopSelection();
    testLoopSelectionGestures();
    juce::AudioProcessor::setTypeOfNextNewPlugin(mode3::test::hostedWrapper);
    FakePlayHead playhead;
    Mode3AudioProcessor processor;
    testPitchParameters(processor);
    testPitchEditorBindings(processor);
    testEffectsEditorBindings(processor);
    for (int voice = 0; voice < 3; ++voice)
    {
        const auto* mute = processor.parameters.getRawParameterValue(Mode3AudioProcessor::voiceID(voice, "mute"));
        require(mute != nullptr, "each head exposes a mute parameter");
        near(mute->load(), 0.0, "new voice mute defaults to off");
    }
    processor.setPlayHead(&playhead);
    processor.setPlayConfigDetails(2, 2, sampleRate, blockSize);
    processor.setNonRealtime(true);
    processor.prepareToPlay(sampleRate, blockSize);
    juce::AudioBuffer<float> output(2, blockSize);

    // Ordinary hosted instances pass audio through before a source is loaded.
    render(processor, output);
    near(output.getSample(0, 23), 0.2, "empty plug-in preserves left input");
    near(output.getSample(1, 23), -0.1, "empty plug-in preserves right input");

    // Render immediately after an async request: offline processing must wait.
    processor.loadDemo();
    render(processor, output);
    require(processor.getDisplayClip() != nullptr, "offline render waits for demo loading");
    require(output.getMagnitude(0, blockSize) > 0.005f, "demo produces audible nonzero output");
    require(processor.isUsingHostTransport(), "Plug-in follows supplied host transport");
    testEffects(processor, playhead, output);

    playhead.playing = false;
    render(processor, output);
    near(output.getMagnitude(0, blockSize), 0.0, "loaded plug-in is silent while transport is stopped");

    playhead.playing = true;
    playhead.sample = 12000;
    render(processor, output);
    const juce::AudioBuffer<float> seekReference(output);
    playhead.sample = 80000;
    render(processor, output);
    playhead.sample = 12000;
    render(processor, output);
    for (int channel = 0; channel < 2; ++channel)
        for (int sample = 0; sample < blockSize; ++sample)
            near(output.getSample(channel, sample), seekReference.getSample(channel, sample),
                 "host seek produces repeatable audio", 1.0e-6);

    // Replace the source without an intervening render, then change device setup.
    // This catches raw source pointers retained across source retirement.
    const juce::TemporaryFile fixture(".wav");
    writeFixture(fixture.getFile());
    useSingleUnityVoice(processor);
    processor.loadFile(fixture.getFile());
    waitForFile(processor, fixture.getFile().getFileName());
    processor.releaseResources();
    processor.prepareToPlay(sampleRate, blockSize);
    playhead.sample = 30000;
    render(processor, output);
    near(processor.getDisplayClip()->sampleRate, 22050.0, "decoded file retains its source sample rate");
    near(output.getSample(0, 200), 0.25, "loaded stereo WAV preserves left audio");
    near(output.getSample(1, 200), -0.125, "loaded stereo WAV preserves right audio");

    testVoiceMutes(processor, playhead, output);
    testPitchPlaybackRates(processor, playhead, output);

    setParameter(processor, "v1.pitch", -7.0f);
    setParameter(processor, "v1.reverse", 1.0f);
    setParameter(processor, "v1.gain", -9.0f);
    setParameter(processor, "v1.pan", -0.3f);
    setParameter(processor, "master", -4.0f);
    juce::MemoryBlock saved;
    processor.getStateInformation(saved);
    require(saved.getSize() > 0, "processor state serialises");
    useSingleUnityVoice(processor);
    processor.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    render(processor, output);
    near(processor.parameters.getRawParameterValue("v1.pitch")->load(), -7.0, "pitch restores from state");
    near(processor.parameters.getRawParameterValue("v1.reverse")->load(), 1.0, "direction restores from state");
    near(processor.parameters.getRawParameterValue("v1.gain")->load(), -9.0, "voice level restores from state");
    near(processor.parameters.getRawParameterValue("v1.pan")->load(), -0.3, "pan restores from state");
    near(processor.parameters.getRawParameterValue("master")->load(), -4.0, "master level restores from state");
    require(output.getMagnitude(0, blockSize) > 0.01f, "offline state restore loads source before rendering");

    const auto missingPath = fixture.getFile().getSiblingFile("Mode3-missing-" + juce::Uuid().toString() + ".wav")
                                  .getFullPathName();
    const auto missing = stateWithPath(saved, missingPath);
    processor.setStateInformation(missing.getData(), static_cast<int>(missing.getSize()));
    render(processor, output);
    require(processor.getDisplayClip() == nullptr, "missing restored file clears previous audio");
    require(processor.getStatusText().containsIgnoreCase("could not load"), "missing restored file is reported");
    near(output.getSample(0, 200), 0.2, "missing source plug-in follows documented dry behavior");
    juce::MemoryBlock savedMissing;
    processor.getStateInformation(savedMissing);
    auto missingXml = juce::AudioProcessor::getXmlFromBinary(savedMissing.getData(),
                                                          static_cast<int>(savedMissing.getSize()));
    require(missingXml != nullptr, "missing-source state still serialises");
    require(juce::ValueTree::fromXml(*missingXml).getProperty("sourcePath").toString() == missingPath,
            "missing source reference survives resave");

    // A missing-source restore may leave a detached old engine; reprepare must
    // remain safe even before any replacement source has been decoded.
    processor.releaseResources();
    processor.prepareToPlay(sampleRate, blockSize);
    render(processor, output);
    near(output.getSample(1, 200), -0.1, "reprepare after missing-source restore is safe");

    processor.loadDemo();
    playhead.sample = 42000;
    render(processor, output);
    const auto snapshot = argc > 1
        ? juce::File::getCurrentWorkingDirectory().getChildFile(juce::String::fromUTF8(argv[1]))
        : juce::File::getCurrentWorkingDirectory().getChildFile("Mode3-editor.png");
    if (argc > 2 && juce::String::fromUTF8(argv[2]) == "--ui-matrix")
        saveSnapshotMatrix(processor, playhead, output, snapshot);
    else
        saveSnapshot(processor, snapshot);
    processor.releaseResources();
    processor.setPlayHead(nullptr);
    std::cout << "Plugin smoke: " << checks << " checks passed\n";
    return 0;
}
