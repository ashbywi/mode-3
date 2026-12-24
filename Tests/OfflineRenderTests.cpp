#include "OfflineRender.h"
#include "AudioFileWriter.h"
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "RenderPanel.h"
#include "TestPlatform.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <string>

namespace
{
int checks{};

void require(bool condition, const std::string& message)
{
    ++checks;
    if (!condition)
    {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

void near(double actual, double expected, const std::string& message, double tolerance = 2.0e-6)
{
    require(std::isfinite(actual) && std::abs(actual - expected) <= tolerance,
            message + " (actual " + std::to_string(actual) + ", expected " + std::to_string(expected) + ")");
}

struct TestFolder
{
    juce::File root{juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile(juce::String::fromUTF8("Mode3 render test \xc3\xa9-") + juce::Uuid().toString())};
    TestFolder() { require(root.createDirectory().wasOk(), "test output folder creates"); }
    ~TestFolder() { root.deleteRecursively(); }
};

void testExclusiveAudioFiles(const juce::File& folder)
{
    require(folder.createDirectory().wasOk(), "exclusive file test directory creates");
    const auto partial = folder.getChildFile(juce::String::fromUTF8("take \xc3\xa9.wav.part"));
    const auto existing = folder.getChildFile(juce::String::fromUTF8("existing \xc3\xa9.wav"));
    const auto completed = folder.getChildFile(juce::String::fromUTF8("completed \xc3\xa9.wav"));
    constexpr char capturedBytes[] = "original captured audio bytes";
    constexpr char existingBytes[] = "previous completed audio bytes";
    {
        mode3::AudioFileHandle writer(partial);
        require(writer.opened() && writer.good(), "exclusive file creation accepts Unicode paths");
        require(writer.write(capturedBytes, sizeof(capturedBytes) - 1), "exclusive file writes its original payload");
        writer.flush();
        writer.close();
        require(writer.good(), "exclusive file flush and close succeed before publication");
    }
    {
        mode3::AudioFileHandle duplicate(partial);
        require(!duplicate.opened() && !duplicate.good() && duplicate.errorText().isNotEmpty(),
                "exclusive creation refuses an existing closed file");
        require(!duplicate.write(existingBytes, sizeof(existingBytes) - 1),
                "failed exclusive creation cannot write through the handle");
    }
    require(partial.loadFileAsString() == capturedBytes, "duplicate creation preserves the original file contents");
    require(existing.replaceWithText(existingBytes), "existing completed file fixture creates");
    const auto collision = mode3::publishAudioFile(partial, existing);
    require(collision.failed() && collision.getErrorMessage().isNotEmpty(),
            "publishing refuses to replace an existing final path");
    require(existing.loadFileAsString() == existingBytes, "failed publication preserves the previous completed file");
    require(partial.existsAsFile() && partial.loadFileAsString() == capturedBytes,
            "failed publication retains the new partial file for cleanup or retry");
    require(mode3::publishAudioFile(partial, completed).wasOk(), "closed audio publishes to a new Unicode path");
    require(!partial.exists() && completed.loadFileAsString() == capturedBytes,
            "successful publication moves the original bytes intact and removes the partial path");
    require(existing.loadFileAsString() == existingBytes, "successful publication leaves unrelated completed audio intact");
}

template <typename Predicate>
void waitUntil(Predicate done, const std::string& message)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    auto finished = done();
    while (!finished && std::chrono::steady_clock::now() < deadline)
    {
        juce::Thread::sleep(1);
        finished = done();
    }
    require(finished, message);
}

mode3::RenderSnapshot rampSnapshot()
{
    auto source = std::make_shared<mode3::Clip>();
    source->sampleRate = 24000.0;
    source->channels.resize(2);
    for (auto& channel : source->channels)
        channel.resize(24000);
    for (size_t i = 0; i < 24000; ++i)
    {
        source->channels[0][i] = static_cast<float>(0.2 + static_cast<double>(i) / 24000.0 * 0.6);
        source->channels[1][i] = static_cast<float>(-0.1 - static_cast<double>(i) / 24000.0 * 0.3);
    }
    mode3::RenderSnapshot snapshot;
    snapshot.source = source;
    snapshot.sourceStartSeconds = 0.2;
    snapshot.sourceDurationSeconds = 0.6;
    snapshot.sampleRate = 48000.0;
    snapshot.sourceName = "Shared / fragment";
    snapshot.edgeFadeMs = 0.0f;
    for (auto& voice : snapshot.voices)
    {
        voice.gain = 0.0f;
        voice.speed = 1.0;
        voice.pan = 0.0f;
    }
    snapshot.voices[0].gain = 1.0f;
    return snapshot;
}

mode3::RenderState complete(mode3::OfflineRenderer& renderer)
{
    waitUntil([&] { return !renderer.getState().busy; }, "render worker completes without hanging");
    return renderer.getState();
}

mode3::RenderState render(mode3::OfflineRenderer& renderer, mode3::RenderSnapshot snapshot,
                         mode3::RenderOptions options, const juce::File& folder)
{
    require(renderer.start(std::move(snapshot), options, folder), "valid render starts");
    auto result = complete(renderer);
    require(result.file.existsAsFile() && result.audio != nullptr, "successful render publishes WAV and preview audio");
    require(result.progress == 1.0, "completed render reports full progress");
    return result;
}

void checkWav(const mode3::RenderState& result, int frames, double rate)
{
    juce::WavAudioFormat format;
    std::unique_ptr<juce::AudioFormatReader> reader(format.createReaderFor(result.file.createInputStream().release(), true));
    require(reader != nullptr, "export opens as an ordinary WAV file");
    require(reader->numChannels == 2 && reader->bitsPerSample == 32 && reader->usesFloatingPointData,
            "export is stereo 32-bit floating-point WAV");
    require(reader->lengthInSamples == frames, "WAV length is the exact requested sample count");
    near(reader->sampleRate, rate, "WAV uses requested output sample rate");
    require(result.audio->channels.size() == 2 && result.audio->channels[0].size() == static_cast<size_t>(frames)
            && result.audio->channels[1].size() == static_cast<size_t>(frames), "preview has exactly the exported frame count");
    juce::AudioBuffer<float> decoded(2, frames);
    require(reader->read(&decoded, 0, frames, 0, true, true), "rendered WAV decodes");
    for (int channel = 0; channel < 2; ++channel)
        for (int sample = 0; sample < frames; sample += 97)
            near(decoded.getSample(channel, sample), result.audio->channels[static_cast<size_t>(channel)][static_cast<size_t>(sample)],
                 "saved samples match preview without PCM clipping or quantisation", 1.0e-7);
}

void testAudioAndSnapshots(const juce::File& folder)
{
    mode3::OfflineRenderer renderer;
    auto snapshot = rampSnapshot();
    mode3::RenderOptions options;
    options.length = 0.2;
    require(renderer.start(snapshot, options, folder), "snapshot render starts");
    snapshot.source.reset();
    snapshot.voices[0].gain = 0.0f;
    auto first = complete(renderer);
    require(first.audio != nullptr, "worker owns its source snapshot after caller changes settings");
    checkWav(first, 9600, 48000.0);
    near(first.audio->channels[0][0], 0.32, "render begins at shared fragment's source start");
    near(first.audio->channels[1][0], -0.16, "stereo source remains independent");
    near(first.audio->channels[0][1000], 0.32 + 1000.0 / 48000.0 * 0.6,
         "render resamples source rate into output rate");
    near(first.durationSeconds, 0.2, "published duration matches requested seconds");
    require(!first.crossfaded, "boundary crossfade defaults off");
    juce::MemoryBlock originalFile;
    require(first.file.loadFileAsData(originalFile), "first permanent export can be read");

    snapshot = rampSnapshot();
    snapshot.voices[0].reverse = true;
    auto reversed = render(renderer, snapshot, options, folder);
    near(reversed.audio->channels[0][0], 0.2 + 19199.0 / 24000.0 * 0.6,
         "reverse starts at the selected fragment's last source sample");
    require(reversed.file != first.file, "each render gets a separate permanent filename");
    juce::MemoryBlock unchangedFile;
    require(first.file.loadFileAsData(unchangedFile) && unchangedFile == originalFile,
            "later render never overwrites an earlier dragged file");

    snapshot = rampSnapshot();
    for (auto& voice : snapshot.voices)
        voice.gain = 1.0f;
    options.length = 0.6;
    auto summed = render(renderer, snapshot, options, folder);
    checkWav(summed, 28800, 48000.0);
    near(summed.audio->channels[0][24000], 3.0 * (0.32 + 0.5 * 0.6), "all three voices contribute to export");
    require(summed.audio->channels[0][24000] > 1.0f, "float export retains peaks above full scale");

    options.length = 0.2;
    snapshot = rampSnapshot();
    snapshot.voices[0].speed = 0.5;
    snapshot.masterGain = 0.5f;
    auto pitched = render(renderer, snapshot, options, folder);
    near(pitched.audio->channels[0][4000], 0.5 * (0.32 + 2000.0 / 48000.0 * 0.6),
         "fixed voice speed and master level apply to exported audio");
    snapshot.voices[0].filter = {true, -0.8f, 0.4f, 0.2f};
    snapshot.scramble = {true, 4, false, 7123, 1.0f};
    auto effected = render(renderer, snapshot, options, folder);
    auto repeated = render(renderer, snapshot, options, folder);
    double changed = 0.0;
    for (size_t i = 0; i < effected.audio->channels[0].size(); ++i)
    {
        changed += std::abs(effected.audio->channels[0][i] - pitched.audio->channels[0][i]);
        near(effected.audio->channels[0][i], repeated.audio->channels[0][i], "fixed effect settings render reproducibly", 1.0e-7);
    }
    require(changed > 1.0, "filter and Scrambler settings materially affect exported samples");
}

void testCrossfade(const juce::File& folder)
{
    mode3::OfflineRenderer renderer;
    auto snapshot = rampSnapshot();
    mode3::RenderOptions options;
    options.length = 0.133; // Requested loop plus the 10 ms continuation.
    const auto extended = render(renderer, snapshot, options, folder);
    options.length = 0.123;
    const auto plain = render(renderer, snapshot, options, folder);
    options.boundaryCrossfade = true;
    options.crossfadeMs = 10.0;
    const auto blended = render(renderer, snapshot, options, folder);
    constexpr int frames = 5904, overlap = 480;
    checkWav(blended, frames, 48000.0);
    require(blended.crossfaded, "published result records enabled crossfade");
    for (size_t channel = 0; channel < 2; ++channel)
    {
        const auto& result = blended.audio->channels[channel];
        const auto& reference = extended.audio->channels[channel];
        near(result[0], reference[frames], "loop start uses continuation directly after its last sample", 1.0e-7);
        near(result[overlap - 1], reference[overlap - 1], "crossfade rejoins the original beginning", 1.0e-7);
        for (int i = overlap; i < frames; ++i)
            near(result[static_cast<size_t>(i)], reference[static_cast<size_t>(i)],
                 "crossfade preserves the body and exact render length", 1.0e-7);
        const auto midpoint = overlap / 2;
        const auto lower = std::min(reference[midpoint], reference[frames + midpoint]);
        const auto upper = std::max(reference[midpoint], reference[frames + midpoint]);
        require(result[midpoint] > lower && result[midpoint] < upper,
                "boundary processing blends both passages rather than fading to silence");
        const auto rawJump = std::abs(plain.audio->channels[channel].front() - plain.audio->channels[channel].back());
        const auto joinedJump = std::abs(result.front() - result.back());
        require(joinedJump < rawJump * 0.01, "optional crossfade reduces the loop seam discontinuity");
    }
    options.length = 0.1;
    options.crossfadeMs = 200.0;
    const auto shortLoop = render(renderer, snapshot, options, folder);
    checkWav(shortLoop, 4800, 48000.0);
    require(std::all_of(shortLoop.audio->channels[0].begin(), shortLoop.audio->channels[0].end(),
                       [](float sample) { return std::isfinite(sample); }),
            "crossfade longer than half the loop is bounded safely");
}

void testTimingAndFiles(const juce::File& folder)
{
    mode3::RenderOptions options;
    mode3::RenderTiming timing{140.0, 7, 8, true};
    options.unit = mode3::RenderOptions::Unit::bars;
    options.length = 2.0;
    near(mode3::OfflineRenderer::durationSeconds(options, timing), 3.0, "bars respect tempo and a 7/8 signature");
    require(!std::isfinite(mode3::OfflineRenderer::durationSeconds(options, {0.0, 7, 8, true})),
            "bars reject zero tempo");
    require(!std::isfinite(mode3::OfflineRenderer::durationSeconds(options, {140.0, 7, 0, true})),
            "bars reject an invalid meter denominator");
    options.unit = mode3::RenderOptions::Unit::seconds;
    options.length = 0.2;
    near(mode3::OfflineRenderer::durationSeconds(options, timing), 0.2, "seconds are independent of tempo and signature");
    auto snapshot = rampSnapshot();
    snapshot.timing = {90.0, 3, 8, true};
    options.unit = mode3::RenderOptions::Unit::bars;
    options.length = 1.0;
    mode3::OfflineRenderer renderer;
    const auto saved = render(renderer, snapshot, options, folder);
    checkWav(saved, 48000, 48000.0);
    const auto reject = [&](mode3::RenderSnapshot invalidSnapshot, mode3::RenderOptions invalidOptions)
    {
        renderer.start(std::move(invalidSnapshot), invalidOptions, folder);
        const auto state = complete(renderer);
        require(state.file == saved.file && saved.file.existsAsFile(), "failed render preserves the last completed file");
        require(!state.message.isEmpty(), "failed render provides a status message");
    };
    options.unit = mode3::RenderOptions::Unit::seconds;
    options.length = std::numeric_limits<double>::quiet_NaN();
    require(!std::isfinite(mode3::OfflineRenderer::durationSeconds(options, timing)), "invalid duration is not silently substituted");
    reject(snapshot, options);
    options.length = -1.0;
    reject(snapshot, options);
    options.length = 300.0;
    auto oversized = snapshot;
    oversized.sampleRate = 192000.0;
    reject(oversized, options);
    options.length = 0.2;
    auto missing = snapshot;
    missing.source.reset();
    reject(missing, options);
    auto invalidRate = snapshot;
    invalidRate.sampleRate = std::numeric_limits<double>::infinity();
    reject(invalidRate, options);
    auto badFolder = folder.getChildFile("not-a-folder");
    require(badFolder.replaceWithText("existing file"), "unwritable destination fixture creates");
    renderer.start(snapshot, options, badFolder);
    require(complete(renderer).file == saved.file, "destination failure retains the last completed render");
    require(badFolder.loadFileAsString() == "existing file", "render failure does not replace an unrelated file");
    require(badFolder.deleteFile(), "destination fixture cleans up");

    const auto completedCount = folder.findChildFiles(juce::File::findFiles, false).size();
    options.length = 200.0;
    auto longSnapshot = snapshot;
    longSnapshot.sampleRate = 96000.0;
    require(renderer.start(longSnapshot, options, folder), "long render starts for cancellation check");
    renderer.cancel();
    require(complete(renderer).file == saved.file, "cancelling retains prior completed export");
    require(folder.findChildFiles(juce::File::findFiles, false).size() == completedCount,
            "cancellation removes only its incomplete output");
    require(renderer.start(longSnapshot, options, folder), "render starts before restoring prior session state");
    renderer.restoreFile(saved.file);
    require(complete(renderer).file == saved.file, "restore supersedes an in-flight render");
    renderer.restoreFile(folder.getChildFile("missing-render.wav"));
    require(renderer.getState().file.getFileName() == "missing-render.wav", "missing last-render reference survives restore");
    require(saved.file.existsAsFile(), "restoring another reference does not delete exported audio");
}

class RenderPlayHead final : public juce::AudioPlayHead
{
public:
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo position;
        position.setTimeInSamples(0);
        position.setTimeInSeconds(0.0);
        position.setIsPlaying(false);
        position.setBpm(90.0);
        position.setTimeSignature(juce::AudioPlayHead::TimeSignature{3, 8});
        return position;
    }
};

void setParameter(Mode3AudioProcessor& processor, const juce::String& id, float value)
{
    auto* parameter = processor.parameters.getParameter(id);
    require(parameter != nullptr, "render integration parameter exists");
    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
}

void process(Mode3AudioProcessor& processor, juce::AudioBuffer<float>& audio)
{
    for (int channel = 0; channel < audio.getNumChannels(); ++channel)
        for (int frame = 0; frame < audio.getNumSamples(); ++frame)
            audio.setSample(channel, frame, 0.125f);
    juce::MidiBuffer midi;
    processor.processBlock(audio, midi);
}

void testProcessorRenderAndPreview(const juce::File& folder)
{
    juce::AudioProcessor::setTypeOfNextNewPlugin(mode3::test::hostedWrapper);
    Mode3AudioProcessor processor;
    RenderPlayHead playhead;
    processor.setPlayHead(&playhead);
    processor.prepareToPlay(48000.0, 512);
    processor.setNonRealtime(true);
    juce::AudioBuffer<float> audio(2, 512);
    processor.loadDemo();
    process(processor, audio); // Offline callbacks wait for source loading.
    auto source = processor.getDisplayClip();
    require(source != nullptr, "processor source loads before render capture");
    processor.setLoopSelection({0.25, 0.5});
    for (int voice = 0; voice < 3; ++voice)
    {
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "pitch"), 0.0f);
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "gain"), voice == 0 ? 0.0f : -60.0f);
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "pan"), 0.0f);
    }
    setParameter(processor, "master", 0.0f);
    setParameter(processor, "fade", 0.0f);
    processor.setRenderFolder(folder);
    auto options = processor.getRenderOptions();
    options.unit = mode3::RenderOptions::Unit::bars;
    options.length = 1.0;
    options.manualBpm = 135.0;
    options.manualNumerator = 7;
    options.manualDenominator = 8;
    processor.setRenderOptions(options);
    const auto timing = processor.getRenderTiming();
    require(timing.fromHost && timing.numerator == 3 && timing.denominator == 8,
            "render captures the host meter rather than assuming four beats");
    near(timing.bpm, 90.0, "render captures host BPM");
    require(processor.startRender(), "processor captures source, fragment, and parameters for rendering");
    processor.setLoopSelection({0.5, 0.75});
    setParameter(processor, "v1.pitch", 12.0f);
    setParameter(processor, "master", -12.0f);
    waitUntil([&] { return !processor.getRenderState().busy; }, "processor render completes");
    const auto rendered = processor.getRenderState();
    checkWav(rendered, 48000, 48000.0);
    near(rendered.audio->channels[0][400], source->channels[0][48000 + 400] * std::sqrt(0.5),
         "processor render keeps its captured fragment, pitch, and gain after edits");
    const auto selected = processor.getLoopSelection();
    require(processor.startRenderPreview(), "completed output can be previewed");
    process(processor, audio);
    near(audio.getMagnitude(0, 512), 0.0, "preview is excluded from offline host rendering");
    require(processor.isRenderPreviewPlaying(), "offline bounce does not consume pending realtime preview");
    processor.setNonRealtime(false);
    process(processor, audio);
    for (int channel = 0; channel < 2; ++channel)
        for (int frame : {0, 37, 200, 400, 511})
            near(audio.getSample(channel, frame), rendered.audio->channels[static_cast<size_t>(channel)][static_cast<size_t>(frame)],
                 "preview plays the exported audio without reapplying edited effects", 1.0e-7);
    require(processor.getDisplayClip() == source && processor.getLoopSelection() == selected,
            "preview does not replace the source or shared selection");
    int callbacks = 1;
    while (processor.isRenderPreviewPlaying() && callbacks < 200)
    {
        process(processor, audio);
        ++callbacks;
    }
    require(!processor.isRenderPreviewPlaying() && callbacks == 94,
            "render preview plays once and stops at the WAV's exact end");
    near(audio.getMagnitude(0, 384, 128), 0.0, "preview clears the final partial block after EOF");

    processor.prepareToPlay(96000.0, 512);
    require(processor.startRenderPreview(), "existing render can be previewed after device rate changes");
    process(processor, audio);
    for (int channel = 0; channel < 2; ++channel)
        near(audio.getSample(channel, 200), rendered.audio->channels[static_cast<size_t>(channel)][100],
             "preview converts stored WAV rate to the current device rate", 1.0e-7);
    processor.stopRenderPreview();
    require(!processor.isRenderPreviewPlaying(), "preview stop is immediate");

    options.boundaryCrossfade = true;
    options.crossfadeMs = 25.0;
    processor.setRenderOptions(options);
    juce::MemoryBlock saved;
    processor.getStateInformation(saved);
    Mode3AudioProcessor restored;
    restored.prepareToPlay(48000.0, 512);
    restored.setPlayHead(&playhead);
    restored.setNonRealtime(true);
    restored.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    process(restored, audio);
    const auto restoredOptions = restored.getRenderOptions();
    require(restoredOptions.unit == mode3::RenderOptions::Unit::bars && restoredOptions.boundaryCrossfade,
            "render units and optional crossfade survive session restore");
    near(restoredOptions.crossfadeMs, 25.0, "crossfade duration survives session restore");
    near(restoredOptions.manualBpm, 135.0, "manual tempo survives session restore");
    require(restoredOptions.manualNumerator == 7 && restoredOptions.manualDenominator == 8,
            "manual meter survives session restore");
    require(restored.getRenderFolder() == folder && restored.getRenderState().file == rendered.file,
            "permanent render folder and last file survive session restore");
    require(restored.startRenderPreview(), "restored WAV can be decoded for preview asynchronously");
    restored.setNonRealtime(false);
    waitUntil([&]
    {
        process(restored, audio);
        return audio.getMagnitude(0, 512) > 1.0e-5f;
    }, "restored preview becomes audible without re-rendering");
    near(audio.getSample(0, 400), rendered.audio->channels[0][400],
         "restored preview reads the permanent file from its beginning", 1.0e-7);
    restored.stopRenderPreview();
    restored.releaseResources();
    restored.setPlayHead(nullptr);
    processor.releaseResources();
    processor.setPlayHead(nullptr);
}

void checkVisibleBounds(juce::Component& parent)
{
    for (auto* child : parent.getChildren())
    {
        if (!child->isVisible())
            continue;
        require(!child->getBounds().isEmpty(), "visible render control has usable bounds");
        require(parent.getLocalBounds().contains(child->getBounds()),
                "render control remains inside its parent at supported window sizes");
        checkVisibleBounds(*child);
    }
}

void testRenderPanel(const juce::File& folder)
{
    juce::AudioProcessor::setTypeOfNextNewPlugin(mode3::test::hostedWrapper);
    Mode3AudioProcessor processor;
    processor.prepareToPlay(48000.0, 512);
    processor.setNonRealtime(true);
    processor.setRenderFolder(folder);
    juce::AudioBuffer<float> audio(2, 512);
    processor.loadDemo();
    process(processor, audio);
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    auto* tab = dynamic_cast<juce::Button*>(editor->findChildWithID("view.render"));
    auto* panel = dynamic_cast<Mode3RenderPanel*>(editor->findChildWithID("render.panel"));
    require(tab != nullptr && panel != nullptr && static_cast<bool>(tab->onClick),
            "editor exposes the Render tab and panel");
    require(!panel->isVisible(), "render controls start behind their tab");
    tab->onClick();
    require(panel->isVisible(), "Render tab reveals its controls");
    for (const auto* id : {"v1.pitch", "v2.pitch", "v3.pitch", "v1.scrambleOn", "v2.filterOn", "scramble.link"})
    {
        auto* control = editor->findChildWithID(id);
        require(control != nullptr && !control->isVisible(), "Render view hides control " + std::string(id));
    }
    for (int voice = 1; voice <= 3; ++voice)
    {
        juce::Component* mute = nullptr;
        for (auto* child : editor->getChildren())
            if (child->getName() == "Voice " + juce::String(voice) + " Mute")
                mute = child;
        require(mute != nullptr && !mute->isVisible(), "Render view hides each named mute control");
    }
    const auto slider = [&](const juce::String& id)
    {
        auto* control = dynamic_cast<juce::Slider*>(panel->findChildWithID(id));
        require(control != nullptr, "render numeric control exists: " + id.toStdString());
        return control;
    };
    const auto button = [&](const juce::String& id)
    {
        auto* control = dynamic_cast<juce::Button*>(panel->findChildWithID(id));
        require(control != nullptr && static_cast<bool>(control->onClick), "render button exists: " + id.toStdString());
        return control;
    };
    auto* units = dynamic_cast<juce::ComboBox*>(panel->findChildWithID("render.unit"));
    auto* denominator = dynamic_cast<juce::ComboBox*>(panel->findChildWithID("render.denominator"));
    auto* tile = dynamic_cast<Mode3RenderedFileTile*>(panel->findChildWithID("render.drag"));
    require(units != nullptr && denominator != nullptr && tile != nullptr, "render units, meter, and drag tile exist");
    require(tile->getDragFiles().isEmpty(), "no drag file is offered before a successful render");
    require(!button("render.preview")->isEnabled(), "preview is disabled before a file exists");
    require(!slider("render.crossfadeMs")->isEnabled(), "crossfade duration is disabled when the option is off");
    units->setSelectedId(2, juce::sendNotificationSync);
    require(processor.getRenderOptions().unit == mode3::RenderOptions::Unit::bars,
            "bars selector reaches processor settings");
    require(slider("render.tempo")->isEnabled() && slider("render.numerator")->isEnabled()
            && denominator->isEnabled(), "manual timing is editable without host timing");
    slider("render.length")->setValue(2.0, juce::sendNotificationSync);
    slider("render.tempo")->setValue(135.0, juce::sendNotificationSync);
    slider("render.numerator")->setValue(7.0, juce::sendNotificationSync);
    denominator->setSelectedId(8, juce::sendNotificationSync);
    auto options = processor.getRenderOptions();
    near(options.length, 2.0, "render length editing reaches processor");
    near(options.manualBpm, 135.0, "manual BPM editing reaches processor");
    require(options.manualNumerator == 7 && options.manualDenominator == 8,
            "manual meter editing reaches processor");
    auto* crossfade = button("render.crossfade");
    crossfade->setToggleState(true, juce::dontSendNotification);
    crossfade->onClick();
    require(processor.getRenderOptions().boundaryCrossfade && slider("render.crossfadeMs")->isEnabled(),
            "optional boundary crossfade enables its duration control");
    slider("render.crossfadeMs")->setValue(25.0, juce::sendNotificationSync);
    near(processor.getRenderOptions().crossfadeMs, 25.0, "crossfade duration editing reaches processor");

    RenderPlayHead host;
    processor.setPlayHead(&host);
    process(processor, audio);
    panel->refresh();
    require(!slider("render.tempo")->isEnabled() && !slider("render.numerator")->isEnabled()
            && !denominator->isEnabled(), "supplied host timing locks manual timing controls");
    near(slider("render.tempo")->getValue(), 90.0, "panel displays the current host BPM");
    near(slider("render.numerator")->getValue(), 3.0, "panel displays the host meter numerator");
    require(denominator->getSelectedId() == 8, "panel displays the host meter denominator");
    units->setSelectedId(1, juce::sendNotificationSync);
    slider("render.length")->setValue(0.2, juce::sendNotificationSync);
    near(processor.getRenderOptions().manualBpm, 135.0, "host timing does not overwrite remembered manual BPM");
    require(button("render.start")->isEnabled(), "valid loaded source enables Render");
    button("render.start")->onClick();
    waitUntil([&] { return !processor.getRenderState().busy; }, "render started through UI completes");
    panel->refresh();
    const auto rendered = processor.getRenderState();
    require(rendered.file.existsAsFile() && rendered.crossfaded, "UI rendering creates a WAV with requested crossfade");
    const auto files = tile->getDragFiles();
    require(files.size() == 1 && files[0] == rendered.file.getFullPathName(),
            "drag tile exposes the exact completed permanent WAV path");
    require(button("render.preview")->isEnabled() && button("render.reveal")->isEnabled(),
            "completed file enables preview and Finder access");
    button("render.preview")->onClick();
    require(processor.isRenderPreviewPlaying(), "preview control starts auditioning the rendered file");
    button("render.preview")->onClick();
    require(!processor.isRenderPreviewPlaying(), "preview control also stops auditioning");
    tile->setFile(folder.getChildFile("absent.wav"));
    require(tile->getDragFiles().isEmpty(), "drag tile refuses a missing file");
    panel->refresh();
    checkVisibleBounds(*panel);
    editor->setSize(900, 760);
    require(editor->getLocalBounds().contains(panel->getBounds()), "render panel fits the minimum editor size");
    checkVisibleBounds(*panel);
    button("render.preview")->onClick();
    editor.reset();
    require(!processor.isRenderPreviewPlaying(), "closing the editor stops render preview");
    processor.releaseResources();
    processor.setPlayHead(nullptr);
}
}

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;
    TestFolder temporary;
    testExclusiveAudioFiles(temporary.root.getChildFile("exclusive files"));
    testAudioAndSnapshots(temporary.root.getChildFile("audio"));
    testCrossfade(temporary.root.getChildFile("crossfade"));
    testTimingAndFiles(temporary.root.getChildFile("files"));
    testProcessorRenderAndPreview(temporary.root.getChildFile("processor"));
    testRenderPanel(temporary.root.getChildFile("ui"));
    std::cout << "Offline render: " << checks << " checks passed\n";
    return 0;
}
