#include "AudioCapture.h"
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "TestPlatform.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <new>
#include <string>

#if JUCE_WINDOWS
#include <malloc.h>
#endif

namespace captureAllocationCheck
{
thread_local bool active{false};
thread_local std::size_t calls{};
}

// Count C++ allocations only on the thread executing an audio callback; worker
// allocation and file I/O are intentionally outside this guard.
void* operator new(std::size_t size)
{
    if (captureAllocationCheck::active)
        ++captureAllocationCheck::calls;
    if (auto* memory = std::malloc(std::max<std::size_t>(size, 1)))
        return memory;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }
void* operator new(std::size_t size, std::align_val_t alignment)
{
    if (captureAllocationCheck::active)
        ++captureAllocationCheck::calls;
#if JUCE_WINDOWS
    if (auto* memory = ::_aligned_malloc(std::max<std::size_t>(size, 1), static_cast<std::size_t>(alignment)))
        return memory;
#else
    void* memory = nullptr;
    if (::posix_memalign(&memory, static_cast<std::size_t>(alignment), std::max<std::size_t>(size, 1)) == 0)
        return memory;
#endif
    throw std::bad_alloc();
}
void* operator new[](std::size_t size, std::align_val_t alignment) { return ::operator new(size, alignment); }
void operator delete(void* memory, std::align_val_t) noexcept
{
#if JUCE_WINDOWS
    ::_aligned_free(memory);
#else
    std::free(memory);
#endif
}
void operator delete[](void* memory, std::align_val_t alignment) noexcept { ::operator delete(memory, alignment); }
void operator delete(void* memory, std::size_t, std::align_val_t alignment) noexcept { ::operator delete(memory, alignment); }
void operator delete[](void* memory, std::size_t, std::align_val_t alignment) noexcept { ::operator delete(memory, alignment); }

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

void near(double actual, double expected, const std::string& message, double tolerance = 1.0e-7)
{
    require(std::isfinite(actual) && std::abs(actual - expected) <= tolerance,
            message + " (actual " + std::to_string(actual) + ", expected " + std::to_string(expected) + ")");
}

struct TestFolder
{
    juce::File root{juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile(juce::String::fromUTF8("Mode3 capture test \xc3\xa9-") + juce::Uuid().toString())};
    TestFolder() { require(root.createDirectory().wasOk(), "capture test folder creates"); }
    ~TestFolder() { root.deleteRecursively(); }
};

template <typename Predicate>
void waitUntil(Predicate ready, const std::string& message)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    auto done = ready();
    while (!done && std::chrono::steady_clock::now() < deadline)
    {
        juce::Thread::sleep(2);
        juce::Timer::callPendingTimersSynchronously();
        done = ready();
    }
    require(done, message);
}

class CapturePlayHead final : public juce::AudioPlayHead
{
public:
    juce::Optional<PositionInfo> getPosition() const override
    {
        if (!available)
            return {};
        PositionInfo result;
        result.setIsPlaying(playing);
        result.setTimeInSamples(sample);
        result.setTimeInSeconds(static_cast<double>(sample) / rate);
        result.setBpm(120.0);
        result.setTimeSignature(TimeSignature{4, 4});
        result.setIsLooping(looping);
        return result;
    }

    double rate{8000.0};
    juce::int64 sample{};
    bool playing{false}, available{true}, looping{false};
};

float inputSample(int channel, int frame)
{
    // Above-unity input also verifies that capture's float WAV never clips.
    // Binary fractions make every multiply and add exact, including when SIMD
    // fixture writes and scalar checks contract their arithmetic differently.
    return channel == 0 ? 1.125f + static_cast<float>(frame % 1000) * (1.0f / 4096.0f)
                        : -0.375f - static_cast<float>(frame % 1000) * (1.0f / 8192.0f);
}

void fillInput(juce::AudioBuffer<float>& buffer, int firstFrame)
{
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
        for (int frame = 0; frame < buffer.getNumSamples(); ++frame)
            buffer.setSample(channel, frame, inputSample(channel, firstFrame + frame));
}

void process(Mode3AudioProcessor& processor, juce::AudioBuffer<float>& buffer)
{
    juce::MidiBuffer midi;
    captureAllocationCheck::calls = 0;
    captureAllocationCheck::active = true;
    processor.processBlock(buffer, midi);
    captureAllocationCheck::active = false;
    require(captureAllocationCheck::calls == 0, "audio callback performs no C++ allocations");
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
        for (int frame = 0; frame < buffer.getNumSamples(); ++frame)
            require(std::isfinite(buffer.getSample(channel, frame)), "capture callback output remains finite");
}

void expectDry(const juce::AudioBuffer<float>& buffer, int firstFrame)
{
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
        for (int frame = 0; frame < buffer.getNumSamples(); ++frame)
            near(buffer.getSample(channel, frame), inputSample(channel, firstFrame + frame),
                 "capture passes through the incoming signal exactly once", 0.0);
}

void setParameter(Mode3AudioProcessor& processor, const juce::String& id, float value)
{
    auto* parameter = processor.parameters.getParameter(id);
    require(parameter != nullptr, "capture fixture parameter exists");
    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
}

void configureProcessor(Mode3AudioProcessor& processor, CapturePlayHead& playhead, int channels = 2)
{
    processor.setPlayHead(&playhead);
    processor.setPlayConfigDetails(channels, channels, playhead.rate, 512);
    processor.prepareToPlay(playhead.rate, 512);
    processor.setNonRealtime(false);
}

void loadDemo(Mode3AudioProcessor& processor)
{
    processor.loadDemo();
    waitUntil([&] { return processor.getDisplayClip() != nullptr; }, "previous source loads for capture tests");
}

juce::File sourceFile(Mode3AudioProcessor& processor)
{
    juce::MemoryBlock state;
    processor.getStateInformation(state);
    auto xml = juce::AudioProcessor::getXmlFromBinary(state.getData(), static_cast<int>(state.getSize()));
    require(xml != nullptr, "capture session state decodes");
    const auto path = juce::ValueTree::fromXml(*xml).getProperty("sourcePath").toString();
    require(juce::File::isAbsolutePath(path), "captured audio has a durable absolute source path");
    return juce::File(path);
}

void checkCapturedAudio(const std::shared_ptr<const mode3::Clip>& captured, const juce::File& file,
                        int channels, int frames, double rate, int offset = 0)
{
    require(captured != nullptr && captured->channels.size() == static_cast<std::size_t>(channels),
            "captured source preserves its input channel count");
    near(captured->sampleRate, rate, "captured source retains the input sample rate");
    for (const auto& channel : captured->channels)
        require(channel.size() == static_cast<std::size_t>(frames), "capture keeps the exact number of input frames");
    for (int channel = 0; channel < channels; ++channel)
        for (int frame = 0; frame < frames; ++frame)
            near(captured->channels[static_cast<std::size_t>(channel)][static_cast<std::size_t>(frame)],
                 inputSample(channel, offset + frame), "captured samples match input before Mode3 processing", 0.0);
    require(file.existsAsFile(), "captured source is persisted before publication");
    juce::WavAudioFormat format;
    std::unique_ptr<juce::AudioFormatReader> reader(format.createReaderFor(file.createInputStream().release(), true));
    require(reader != nullptr && reader->bitsPerSample == 32 && reader->usesFloatingPointData,
            "capture is stored as an ordinary 32-bit float WAV");
    require(reader->numChannels == static_cast<unsigned int>(channels) && reader->lengthInSamples == frames,
            "capture WAV metadata agrees with the published source");
    near(reader->sampleRate, rate, "capture WAV preserves the host rate");
    juce::AudioBuffer<float> decoded(channels, frames);
    require(reader->read(&decoded, 0, frames, 0, true, channels > 1), "permanent capture WAV decodes");
    for (int channel = 0; channel < channels; ++channel)
        for (int frame = 0; frame < frames; frame += 97)
            near(decoded.getSample(channel, frame), inputSample(channel, offset + frame),
                 "capture WAV retains samples and above-unity peaks exactly", 0.0);
}

void checkCapturedAudio(Mode3AudioProcessor& processor, int channels, int frames, double rate, int offset = 0)
{
    const auto selection = processor.getLoopSelection();
    near(selection.getStart(), 0.0, "captured source selection begins at its first frame");
    near(selection.getEnd(), 1.0, "captured source selection includes its entire length");
    checkCapturedAudio(processor.getDisplayClip(), sourceFile(processor), channels, frames, rate, offset);
}

using CapturePhase = mode3::CaptureState::Phase;

void waitArmed(mode3::AudioCapture& capture)
{
    waitUntil([&] { return capture.getState().phase == CapturePhase::armed; }, "capture prepares and arms off the audio thread");
}

void waitArmed(Mode3AudioProcessor& processor)
{
    waitUntil([&] { return processor.getCaptureState().phase == CapturePhase::armed; }, "processor capture prepares and arms");
}

mode3::AudioCapture::Result complete(mode3::AudioCapture& capture)
{
    waitUntil([&] { return !capture.isActive(); }, "capture finalisation completes without an audio callback");
    return capture.getResult();
}

bool input(mode3::AudioCapture& capture, juce::AudioBuffer<float>& buffer, double rate,
           bool playing, double timelineSample, bool realtime = true)
{
    captureAllocationCheck::calls = 0;
    captureAllocationCheck::active = true;
    const auto ownsBlock = capture.processInput(buffer.getArrayOfReadPointers(), buffer.getNumChannels(),
        buffer.getNumSamples(), rate, playing, realtime, true, timelineSample);
    captureAllocationCheck::active = false;
    require(captureAllocationCheck::calls == 0, "capture input processing allocates no C++ objects");
    return ownsBlock;
}

void testCaptureService(const juce::File& folder)
{
    constexpr double rate = 8000.0;
    mode3::AudioCapture capture({0.1, 1024 * 1024});
    require(capture.start(rate, 2, folder), "bounded stereo capture starts");
    waitArmed(capture);
    juce::AudioBuffer<float> block(2, 257);
    fillInput(block, 100);
    require(input(capture, block, rate, false, 0), "armed capture owns stopped blocks for passthrough");
    expectDry(block, 100);
    near(capture.getState().durationSeconds, 0.0, "arming while stopped records no samples");
    int frames = 0;
    for (int index = 0; index < 4; ++index)
    {
        fillInput(block, frames);
        require(input(capture, block, rate, true, frames), "active capture owns the incoming block");
        expectDry(block, frames);
        frames += block.getNumSamples();
    }
    const auto limited = complete(capture);
    checkCapturedAudio(limited.audio, limited.state.file, 2, 800, rate);
    near(limited.state.durationSeconds, 0.1, "duration limit includes exactly its allowed frames");
    require(limited.state.file.isAChildOf(folder), "capture only writes to the requested test folder");

    // A separate tiny byte budget reaches its bound mid-block independently
    // of the duration bound, without allocating a production-size test buffer.
    mode3::AudioCapture memoryLimited({300.0, 37 * 2 * sizeof(float)});
    require(memoryLimited.start(rate, 2, folder), "memory-bounded capture starts");
    waitArmed(memoryLimited);
    fillInput(block, 0);
    input(memoryLimited, block, rate, true, 0);
    const auto memoryResult = complete(memoryLimited);
    checkCapturedAudio(memoryResult.audio, memoryResult.state.file, 2, 37, rate);

    mode3::AudioCapture mono({1.0, 1024 * 1024});
    require(mono.start(16000.0, 1, folder), "mono capture starts");
    waitArmed(mono);
    juce::AudioBuffer<float> monoBlock(1, 93);
    fillInput(monoBlock, 0);
    require(input(mono, monoBlock, 16000.0, true, 2000), "capture can begin while transport is already playing");
    mono.stop(); // No further processInput call: stop must freeze the last complete block.
    const auto monoResult = complete(mono);
    checkCapturedAudio(monoResult.audio, monoResult.state.file, 1, 93, 16000.0);

    const auto priorFile = limited.state.file;
    require(!capture.start(rate, 0, folder), "capture rejects a missing input bus");
    require(!capture.start(rate, 3, folder), "capture rejects unsupported multichannel input");
    require(priorFile.existsAsFile(), "invalid arm requests preserve completed capture files");
    require(capture.start(rate, 2, folder), "capture arms for empty-stop check");
    waitArmed(capture);
    capture.stop();
    const auto empty = complete(capture);
    require(empty.audio == nullptr && priorFile.existsAsFile(),
            "stopping before playback publishes no empty source and preserves completed files");
    require(capture.start(rate, 2, folder), "capture arms for cancellation check");
    waitArmed(capture);
    fillInput(block, 0);
    input(capture, block, rate, true, 0);
    capture.cancel();
    const auto cancelled = complete(capture);
    require(cancelled.audio == nullptr && priorFile.existsAsFile(),
            "cancelling discards incomplete audio and preserves completed capture files");

    // A seek or cycle wrap ends the previous contiguous passage. Samples from
    // the jumped-to block must not silently become part of that capture.
    for (const auto nextSample : {2000.0, 0.0})
    {
        mode3::AudioCapture discontinuity({1.0, 1024 * 1024});
        require(discontinuity.start(rate, 2, folder), "capture arms for a transport discontinuity");
        waitArmed(discontinuity);
        fillInput(block, 0);
        input(discontinuity, block, rate, true, 1000);
        fillInput(block, 600);
        input(discontinuity, block, rate, true, nextSample);
        const auto result = complete(discontinuity);
        checkCapturedAudio(result.audio, result.state.file, 2, 257, rate);
    }
    mode3::AudioCapture stopped({1.0, 1024 * 1024});
    require(stopped.start(rate, 2, folder), "capture arms for transport-stop check");
    waitArmed(stopped);
    fillInput(block, 0);
    input(stopped, block, rate, true, 0);
    fillInput(block, 257);
    input(stopped, block, rate, false, 257);
    const auto stoppedResult = complete(stopped);
    checkCapturedAudio(stoppedResult.audio, stoppedResult.state.file, 2, 257, rate);

    auto blockedFolder = folder.getChildFile("capture-destination-is-a-file");
    require(blockedFolder.replaceWithText("keep this file"), "capture failure fixture creates");
    if (capture.start(rate, 2, blockedFolder))
    {
        waitUntil([&]
        {
            return capture.getState().phase == CapturePhase::armed || !capture.isActive();
        }, "invalid destination arm either prepares or fails promptly");
        if (capture.isActive())
        {
            fillInput(block, 0);
            input(capture, block, rate, true, 0);
            capture.stop();
        }
    }
    const auto failed = complete(capture);
    require(failed.audio == nullptr && priorFile.existsAsFile(),
            "capture destination failure publishes no source and preserves completed files");
    require(blockedFolder.loadFileAsString() == "keep this file", "capture never replaces an unrelated file");
    require(folder.findChildFiles(juce::File::findFiles, false, "*.part").isEmpty(),
            "capture leaves no incomplete WAV files after success, cancellation, or failure");
}

void testProcessorCapture(const juce::File& folder)
{
    juce::AudioProcessor::setTypeOfNextNewPlugin(mode3::test::hostedWrapper);
    Mode3AudioProcessor processor;
    CapturePlayHead playhead;
    playhead.rate = 48000.0;
    configureProcessor(processor, playhead);
    processor.setCaptureFolder(folder);
    loadDemo(processor);
    const auto original = processor.getDisplayClip();
    processor.setLoopSelection({0.25, 0.5});
    setParameter(processor, "v1.pitch", 12.0f);
    setParameter(processor, "v1.filterOn", 1.0f);
    setParameter(processor, "v1.filterTone", -0.7f);
    setParameter(processor, "scramble.link", 1.0f);
    setParameter(processor, "master", -18.0f);
    juce::AudioBuffer<float> block(2, 512);
    fillInput(block, 100);
    process(processor, block);
    require(processor.canCapture(), "prepared ordinary hosted plug-in supports capture");
    require(processor.startCapture(), "processor starts capture with an existing loop loaded");
    waitArmed(processor);
    fillInput(block, 500);
    process(processor, block);
    expectDry(block, 500);
    near(processor.getCaptureState().durationSeconds, 0.0, "stopped host does not enter the capture file");
    require(processor.getDisplayClip() == original, "arming preserves the existing source until success");

    playhead.playing = true;
    playhead.sample = 7000;
    int frames = 0;
    for (const auto size : {127, 512, 89})
    {
        block.setSize(2, size);
        fillInput(block, frames);
        process(processor, block);
        expectDry(block, frames);
        require(processor.getCaptureState().phase == CapturePhase::recording,
                "host playback starts capture automatically");
        frames += size;
        playhead.sample += size;
    }
    processor.stopCapture(); // Deliberately no processBlock after this manual stop.
    waitUntil([&]
    {
        return !processor.getCaptureState().isActive() && processor.getDisplayClip() != original;
    }, "manual stop saves and publishes without waiting for another host callback");
    checkCapturedAudio(processor, 2, frames, playhead.rate);
    const auto capturedFile = sourceFile(processor);
    require(capturedFile.isAChildOf(folder), "processor capture respects the configured test destination");
    const auto capturedClip = processor.getDisplayClip();
    juce::MemoryBlock saved;
    processor.getStateInformation(saved);

    // Restoring the completed capture follows the same durable source path as
    // an imported file. Capture itself must not restart on session restore.
    juce::AudioProcessor::setTypeOfNextNewPlugin(mode3::test::hostedWrapper);
    Mode3AudioProcessor restored;
    CapturePlayHead restoredPlayhead;
    configureProcessor(restored, restoredPlayhead);
    restored.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    waitUntil([&] { return restored.getDisplayClip() != nullptr; }, "session restore reloads the captured WAV");
    checkCapturedAudio(restored, 2, frames, playhead.rate);
    require(!restored.getCaptureState().isActive(), "restoring a session never arms capture");
    require(restored.getCaptureFolder() == folder, "capture destination survives session restore");

    // Cancellation and source replacement must never publish a stale capture.
    require(processor.startCapture(), "processor rearms for cancellation check");
    waitArmed(processor);
    block.setSize(2, 256);
    fillInput(block, 0);
    process(processor, block);
    processor.cancelCapture();
    waitUntil([&] { return !processor.getCaptureState().isActive(); }, "processor capture cancels");
    require(processor.getDisplayClip() == capturedClip && capturedFile.existsAsFile(),
            "cancelling active capture preserves the loaded source and permanent file");
    processor.setLoopSelection({0.25, 0.5});
    const auto beforeEmptyStop = processor.getLoopSelection();
    playhead.playing = false;
    require(processor.startCapture(), "processor rearms before an empty manual stop");
    waitArmed(processor);
    processor.stopCapture();
    waitUntil([&] { return !processor.getCaptureState().isActive(); }, "empty processor capture stops");
    require(processor.getDisplayClip() == capturedClip && processor.getLoopSelection() == beforeEmptyStop,
            "empty capture preserves the source and its shared selection");
    processor.resetLoopSelection();
    playhead.playing = true;
    const auto badFolder = folder.getChildFile("processor-capture-destination-is-a-file");
    require(badFolder.replaceWithText("keep this file"), "processor capture failure fixture creates");
    processor.setCaptureFolder(badFolder);
    if (processor.startCapture())
    {
        waitUntil([&]
        {
            return processor.getCaptureState().phase == CapturePhase::armed
                || !processor.getCaptureState().isActive();
        }, "invalid processor destination either prepares or fails promptly");
        if (processor.getCaptureState().isActive())
        {
            fillInput(block, 0);
            process(processor, block);
            processor.stopCapture();
        }
    }
    waitUntil([&] { return !processor.getCaptureState().isActive(); }, "processor capture write failure completes");
    require(processor.getDisplayClip() == capturedClip && capturedFile.existsAsFile(),
            "capture write failure preserves the processor's previous source");
    require(badFolder.loadFileAsString() == "keep this file", "capture does not replace an unrelated destination file");
    processor.setCaptureFolder(folder);
    require(processor.startCapture(), "processor rearms before an explicit import");
    waitArmed(processor);
    fillInput(block, 0);
    process(processor, block);
    processor.loadFile(capturedFile);
    waitUntil([&]
    {
        return !processor.getCaptureState().isActive() && processor.getDisplayClip() != capturedClip;
    }, "explicit source import cancels pending capture");
    checkCapturedAudio(processor, 2, frames, playhead.rate);
    const auto imported = processor.getDisplayClip();
    require(processor.startCapture(), "processor rearms before session restore");
    waitArmed(processor);
    fillInput(block, 0);
    process(processor, block);
    processor.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    waitUntil([&]
    {
        return !processor.getCaptureState().isActive() && processor.getDisplayClip() != nullptr
            && processor.getDisplayClip() != imported;
    }, "session restore cancels stale capture and loads its saved source");
    checkCapturedAudio(processor, 2, frames, playhead.rate);
    const auto restoredSource = processor.getDisplayClip();
    require(processor.startCapture(), "processor rearms before device change");
    waitArmed(processor);
    fillInput(block, 0);
    process(processor, block);
    playhead.rate = 96000.0;
    processor.prepareToPlay(playhead.rate, 512);
    waitUntil([&] { return !processor.getCaptureState().isActive(); }, "device change cancels active capture");
    require(processor.getDisplayClip() == restoredSource, "device change preserves the previous source");

    // Legacy state has no capture-specific properties. It must not inherit an
    // armed capture from the running instance or require a migrated audio file.
    auto xml = juce::AudioProcessor::getXmlFromBinary(saved.getData(), static_cast<int>(saved.getSize()));
    require(xml != nullptr, "capture compatibility fixture decodes");
    auto legacy = juce::ValueTree::fromXml(*xml);
    for (int index = legacy.getNumProperties(); --index >= 0;)
        if (legacy.getPropertyName(index).toString().startsWithIgnoreCase("capture"))
            legacy.removeProperty(legacy.getPropertyName(index), nullptr);
    legacy.setProperty("version", 7, nullptr);
    juce::MemoryBlock legacyState;
    juce::AudioProcessor::copyXmlToBinary(*legacy.createXml(), legacyState);
    processor.setStateInformation(legacyState.getData(), static_cast<int>(legacyState.getSize()));
    waitUntil([&] { return processor.getDisplayClip() != nullptr; }, "old state still restores its audio source");
    require(!processor.getCaptureState().isActive(), "legacy restore leaves capture idle");
    near(processor.getLoopSelection().getStart(), 0.0, "legacy captured source retains its saved selection");

    processor.releaseResources();
    processor.setPlayHead(nullptr);
    restored.releaseResources();
    restored.setPlayHead(nullptr);
}

void testHostedCaptureFormats(const juce::File& folder)
{
    // VST3 must expose the same capture lifecycle as AU, including on macOS
    // where the rest of this suite normally exercises the AU wrapper.
    for (const auto wrapper : {juce::AudioProcessor::wrapperType_AudioUnit,
                               juce::AudioProcessor::wrapperType_VST3})
    {
        juce::AudioProcessor::setTypeOfNextNewPlugin(wrapper);
        Mode3AudioProcessor processor;
        CapturePlayHead playhead;
        configureProcessor(processor, playhead);
        processor.setCaptureFolder(folder);
        require(processor.canCapture(), "AU and VST3 both support ordinary input capture");
        require(processor.startCapture(), "supported hosted format starts capture");
        waitArmed(processor);
        playhead.playing = true;
        juce::AudioBuffer<float> block(2, 128);
        fillInput(block, 0);
        process(processor, block);
        expectDry(block, 0);
        processor.stopCapture();
        waitUntil([&] { return !processor.getCaptureState().isActive() && processor.getDisplayClip() != nullptr; },
                  "supported hosted format publishes captured audio");
        checkCapturedAudio(processor, 2, 128, playhead.rate);
        processor.releaseResources();
        processor.setPlayHead(nullptr);
    }
}

void testUnsupportedCapture(const juce::File& folder)
{
    juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Standalone);
    Mode3AudioProcessor standalone;
    standalone.setCaptureFolder(folder);
    standalone.prepareToPlay(8000.0, 512);
    require(!standalone.canCapture() && !standalone.startCapture(), "output-only standalone cannot arm input capture");
    require(!standalone.getCaptureState().isActive(), "unsupported capture stays idle");
    standalone.releaseResources();
}

void testClearAudio(const juce::File& folder)
{
    juce::AudioProcessor::setTypeOfNextNewPlugin(mode3::test::hostedWrapper);
    Mode3AudioProcessor processor;
    CapturePlayHead playhead;
    configureProcessor(processor, playhead);
    processor.setCaptureFolder(folder);
    require(!processor.canClearAudio(), "empty processor has nothing to clear");
    require(processor.startCapture(), "capture starts for clearing a completed source");
    waitArmed(processor);
    playhead.playing = true;
    juce::AudioBuffer<float> block(2, 512);
    fillInput(block, 0);
    process(processor, block);
    processor.stopCapture();
    waitUntil([&] { return !processor.getCaptureState().isActive() && processor.getDisplayClip() != nullptr; },
              "capture publishes before clearing");
    const auto capturedFile = sourceFile(processor);
    processor.setLoopSelection({0.25, 0.75});
    setParameter(processor, "v1.pitch", 7.0f);
    setParameter(processor, "v2.mute", 1.0f);
    setParameter(processor, "v3.filterOn", 1.0f);
    const auto pitchBeforeClear = processor.parameters.getRawParameterValue("v1.pitch")->load();
    process(processor, block);
    require(processor.canClearAudio(), "completed capture can be cleared");
    processor.clearAudio();
    require(processor.getDisplayClip() == nullptr && processor.getClipName().isEmpty(),
            "clearing removes the source and its display name");
    require(processor.getLoopSelection() == juce::Range<double>{0.0, 1.0},
            "clearing resets the shared selection");
    for (const auto position : processor.getPlayheadPositions())
        near(position, 0.0, "clearing resets every displayed playhead");
    require(!processor.canClearAudio() && capturedFile.existsAsFile(),
            "clearing unloads audio without deleting the permanent capture WAV");
    near(processor.parameters.getRawParameterValue("v1.pitch")->load(), pitchBeforeClear,
         "clearing preserves pitch exactly", 0.0);
    near(processor.parameters.getRawParameterValue("v2.mute")->load(), 1.0, "clearing preserves mute");
    near(processor.parameters.getRawParameterValue("v3.filterOn")->load(), 1.0, "clearing preserves effects");
    fillInput(block, 700);
    process(processor, block);
    expectDry(block, 700);

    juce::MemoryBlock clearedState;
    processor.getStateInformation(clearedState);
    const auto xml = juce::AudioProcessor::getXmlFromBinary(clearedState.getData(), static_cast<int>(clearedState.getSize()));
    require(xml != nullptr && juce::ValueTree::fromXml(*xml).getProperty("sourcePath").toString().isEmpty(),
            "clearing removes the source reference from saved session state");
    loadDemo(processor);
    processor.setStateInformation(clearedState.getData(), static_cast<int>(clearedState.getSize()));
    require(processor.getDisplayClip() == nullptr, "restoring cleared state leaves the source empty");

    // Clear must invalidate both loader and capture publications, including a
    // take stopped just before its worker finishes saving.
    processor.loadFile(capturedFile);
    require(processor.canClearAudio(), "a pending source load can be cleared");
    processor.clearAudio();
    waitUntil([&] { return processor.canCapture(); }, "cleared source loader retires");
    require(processor.getDisplayClip() == nullptr, "late source loading cannot undo clear");
    for (int stage = 0; stage < 4; ++stage)
    {
        require(processor.startCapture(), "capture starts for clear during its lifecycle");
        if (stage > 0)
            waitArmed(processor);
        if (stage > 1)
        {
            fillInput(block, 0);
            process(processor, block);
        }
        if (stage > 2)
            processor.stopCapture();
        require(processor.canClearAudio(), "pending capture can be cleared without a previous source");
        processor.clearAudio();
        waitUntil([&] { return processor.canCapture(); }, "cleared capture retires");
        require(processor.getDisplayClip() == nullptr, "late capture completion cannot undo clear");
        fillInput(block, 800);
        process(processor, block);
        expectDry(block, 800);
    }
    processor.loadFile(capturedFile);
    waitUntil([&] { return processor.getDisplayClip() != nullptr; }, "saved capture can be loaded again after clear");
    processor.releaseResources();
    processor.setPlayHead(nullptr);

    juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Standalone);
    Mode3AudioProcessor standalone;
    standalone.prepareToPlay(8000.0, 512);
    loadDemo(standalone);
    standalone.setPreviewPlaying(true);
    standalone.clearAudio();
    require(!standalone.isPreviewPlaying(), "clear stops standalone loop preview");
    fillInput(block, 0);
    process(standalone, block);
    near(block.getMagnitude(0, block.getNumSamples()), 0.0, "empty standalone output is silent");
    loadDemo(standalone);
    standalone.setRenderFolder(folder);
    auto options = standalone.getRenderOptions();
    options.length = 0.1;
    standalone.setRenderOptions(options);
    require(standalone.startRender(), "render starts for clear-preview regression");
    waitUntil([&] { return !standalone.getRenderState().busy; }, "render completes before preview");
    const auto renderedFile = standalone.getRenderState().file;
    require(standalone.startRenderPreview(), "render preview starts before clearing");
    standalone.clearAudio();
    require(!standalone.isRenderPreviewPlaying() && renderedFile.existsAsFile(),
            "clear stops render preview and preserves the completed render");
    fillInput(block, 0);
    process(standalone, block);
    near(block.getMagnitude(0, block.getNumSamples()), 0.0, "cleared render preview cannot leak into standalone output");
    standalone.releaseResources();
}

void testFinalisingPassthrough(const juce::File& folder)
{
    juce::AudioProcessor::setTypeOfNextNewPlugin(mode3::test::hostedWrapper);
    Mode3AudioProcessor processor;
    CapturePlayHead playhead;
    configureProcessor(processor, playhead);
    processor.setCaptureFolder(folder);
    loadDemo(processor);
    const auto previous = processor.getDisplayClip();
    setParameter(processor, "master", -24.0f);
    setParameter(processor, "v1.reverse", 1.0f);
    require(processor.startCapture(), "capture arms for finalising passthrough test");
    waitArmed(processor);
    playhead.playing = true;
    juce::AudioBuffer<float> block(2, 64);
    fillInput(block, 0);
    process(processor, block);
    processor.stopCapture();
    playhead.sample += 64;
    block.setSize(2, 256);
    fillInput(block, 6000);
    process(processor, block); // UI timers have not published the capture yet.
    expectDry(block, 6000);
    waitUntil([&]
    {
        return !processor.getCaptureState().isActive() && processor.getDisplayClip() != previous;
    }, "finalised capture replaces the source after its permanent WAV is ready");
    checkCapturedAudio(processor, 2, 64, playhead.rate);
    processor.releaseResources();
    processor.setPlayHead(nullptr);
}

void testOfflineCaptureCancellation(const juce::File& folder)
{
    for (const auto waitForArming : {false, true})
    {
        juce::AudioProcessor::setTypeOfNextNewPlugin(mode3::test::hostedWrapper);
        Mode3AudioProcessor processor;
        juce::AudioProcessor::setTypeOfNextNewPlugin(mode3::test::hostedWrapper);
        Mode3AudioProcessor reference;
        CapturePlayHead playhead;
        configureProcessor(processor, playhead);
        configureProcessor(reference, playhead);
        const auto destination = folder.getChildFile(waitForArming ? "offline-armed" : "offline-preparing");
        processor.setCaptureFolder(destination);
        loadDemo(processor);
        loadDemo(reference);
        const auto previous = processor.getDisplayClip();
        for (auto* instance : {&processor, &reference})
        {
            setParameter(*instance, "master", -24.0f);
            setParameter(*instance, "v1.reverse", 1.0f);
        }
        require(processor.startCapture(), "capture starts before offline bounce");
        // The immediate case deliberately does not wait for buffer allocation or
        // worker publication, exercising cancellation during preparation too.
        if (waitForArming)
            waitArmed(processor);
        processor.setNonRealtime(true);
        reference.setNonRealtime(true);
        playhead.playing = true;
        juce::AudioBuffer<float> block(2, 512), expected(2, 512);
        fillInput(block, 4000);
        fillInput(expected, 4000);
        process(reference, expected);
        process(processor, block);
        double energy{};
        for (int channel = 0; channel < block.getNumChannels(); ++channel)
            for (int frame = 0; frame < block.getNumSamples(); ++frame)
            {
                near(block.getSample(channel, frame), expected.getSample(channel, frame),
                     "offline bounce retains the previous source DSP while capture cancels");
                energy += std::abs(block.getSample(channel, frame));
            }
        require(energy > 0.001, "offline cancellation leaves audible previous-source output");
        require(std::abs(block.getSample(0, 0) - inputSample(0, 4000)) > 0.1f,
                "offline bounce does not become dry capture monitoring");
        waitUntil([&] { return !processor.getCaptureState().isActive(); }, "offline bounce cancels pending capture");
        require(processor.getDisplayClip() == previous, "offline input never replaces the previous source");
        require(destination.findChildFiles(juce::File::findFiles, true, "*.wav").isEmpty(),
                "offline capture cancellation publishes no audio file");
        processor.releaseResources();
        reference.releaseResources();
        processor.setPlayHead(nullptr);
        reference.setPlayHead(nullptr);
    }
}

void saveSnapshot(juce::AudioProcessorEditor& editor, const juce::File& folder,
                  const juce::String& name, int width, int height)
{
    editor.setSize(width, height);
    auto image = editor.createComponentSnapshot(editor.getLocalBounds(), true, 1.0f);
    require(image.isValid(), "capture editor snapshot renders");
    require(folder.createDirectory().wasOk(), "capture snapshot folder creates");
    const auto file = folder.getChildFile(name + ".png");
    if (file.existsAsFile())
        require(file.deleteFile(), "old capture snapshot can be replaced");
    auto stream = file.createOutputStream();
    require(stream != nullptr, "capture snapshot stream opens");
    juce::PNGImageFormat png;
    require(png.writeImageToStream(image, *stream), "capture editor snapshot writes");
    std::cout << "Capture snapshot: " << file.getFullPathName() << '\n';
}

void testCaptureControls(const juce::File& folder, const juce::File& snapshots)
{
    juce::AudioProcessor::setTypeOfNextNewPlugin(mode3::test::hostedWrapper);
    Mode3AudioProcessor processor;
    CapturePlayHead playhead;
    configureProcessor(processor, playhead);
    processor.setCaptureFolder(folder);
    loadDemo(processor);
    const auto original = processor.getDisplayClip();
    juce::AudioBuffer<float> block(2, 512);
    fillInput(block, 0);
    process(processor, block);
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    auto* capture = dynamic_cast<juce::Button*>(editor->findChildWithID("capture.start"));
    auto* cancel = dynamic_cast<juce::Button*>(editor->findChildWithID("capture.cancel"));
    auto* clear = dynamic_cast<juce::Button*>(editor->findChildWithID("source.clear"));
    auto* load = dynamic_cast<juce::Button*>(editor->findChildWithID("source.load"));
    require(capture != nullptr && cancel != nullptr && static_cast<bool>(capture->onClick)
            && static_cast<bool>(cancel->onClick), "capture and cancellation controls are connected");
    require(clear != nullptr && load != nullptr && static_cast<bool>(clear->onClick)
            && clear->isVisible() && clear->isEnabled(), "clear audio is visible and connected for a loaded source");
    require(capture->isVisible() && cancel->isVisible() && capture->isEnabled(),
            "capture controls are visible on the ordinary hosted plug-in editor");
    require(!cancel->isEnabled(), "idle capture has no cancellation action");
    const auto defaultWidth = editor->getWidth(), defaultHeight = editor->getHeight();
    const auto snapshot = [&](const juce::String& state)
    {
        for (const auto size : {juce::Point<int>{defaultWidth, defaultHeight}, juce::Point<int>{900, 760}})
        {
            editor->setSize(size.x, size.y);
            require(editor->getLocalBounds().contains(capture->getBounds())
                    && editor->getLocalBounds().contains(cancel->getBounds())
                    && editor->getLocalBounds().contains(clear->getBounds()),
                    "capture controls stay inside the supported editor sizes");
            for (auto* other : {load, capture, cancel})
                require(!clear->getBounds().intersects(other->getBounds()),
                        "clear audio does not overlap the other source controls");
            if (snapshots != juce::File{})
                saveSnapshot(*editor, snapshots, "capture-" + state
                    + (size.x == 900 ? "-minimum" : "-default"), size.x, size.y);
        }
    };
    capture->onClick();
    waitArmed(processor);
    waitUntil([&] { return capture->getButtonText().containsIgnoreCase("waiting") && cancel->isEnabled(); },
              "armed controls show waiting for host playback");
    snapshot("waiting");
    playhead.playing = true;
    for (int index = 0; index < 8; ++index)
    {
        for (int frame = 0; frame < block.getNumSamples(); ++frame)
        {
            const auto time = static_cast<double>(index * block.getNumSamples() + frame) / playhead.rate;
            block.setSample(0, frame, static_cast<float>(0.6 * std::sin(time * 691.1503837897545)));
            block.setSample(1, frame, static_cast<float>(0.4 * std::sin(time * 1036.7255756846316)));
        }
        process(processor, block);
        playhead.sample += block.getNumSamples();
    }
    waitUntil([&] { return capture->getButtonText().containsIgnoreCase("stop capture"); },
              "recording control becomes Stop capture");
    snapshot("recording");
    capture->onClick();
    waitUntil([&]
    {
        return !processor.getCaptureState().isActive() && processor.getDisplayClip() != original
            && capture->getButtonText() == "Capture";
    }, "capture button finalises and returns to its idle label");
    snapshot("completed");
    require(!cancel->isEnabled(), "completed capture disables cancellation");
    const auto completedClip = processor.getDisplayClip();
    const auto completedFile = sourceFile(processor);
    const auto expectAudible = [&](const std::string& message)
    {
        block.clear();
        process(processor, block);
        playhead.sample += block.getNumSamples();
        require(block.getMagnitude(0, block.getNumSamples()) > 0.001f, message);
    };
    expectAudible("captured loop produces audio before closing the editor");
    editor.reset();
    expectAudible("captured loop keeps playing while the editor is closed");
    editor.reset(processor.createEditor());
    require(processor.getDisplayClip() == completedClip, "reopening the editor preserves the captured source");
    expectAudible("captured loop stays audible after reopening the editor");
    processor.releaseResources();
    processor.prepareToPlay(playhead.rate, 512);
    expectAudible("captured loop stays audible after host audio resources are recreated");
    const auto muteLabelsMatch = [&](const juce::String& label)
    {
        for (int voice = 0; voice < 3; ++voice)
        {
            auto* mute = dynamic_cast<juce::Button*>(editor->findChildWithID(Mode3AudioProcessor::voiceID(voice, "mute")));
            if (mute == nullptr || mute->getButtonText() != label)
                return false;
        }
        return true;
    };
    for (int voice = 0; voice < 3; ++voice)
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "mute"), 1.0f);
    waitUntil([&] { return muteLabelsMatch("Muted"); }, "automated mute state is explicit on every voice button");
    editor.reset();
    editor.reset(processor.createEditor());
    require(muteLabelsMatch("Muted"), "reopened editor explicitly identifies muted voices");
    for (int voice = 0; voice < 3; ++voice)
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "mute"), 0.0f);
    waitUntil([&] { return muteLabelsMatch("Mute"); }, "unmuting restores the Mute action label");
    expectAudible("unmuting the reopened captured source restores audible playback");
    clear = dynamic_cast<juce::Button*>(editor->findChildWithID("source.clear"));
    require(clear != nullptr && clear->isEnabled(), "reopened editor offers clear for the captured source");
    clear->onClick();
    require(processor.getDisplayClip() == nullptr && !clear->isEnabled() && completedFile.existsAsFile(),
            "clear button empties the reopened editor without deleting captured audio");
    fillInput(block, 900);
    process(processor, block);
    expectDry(block, 900);
    if (snapshots != juce::File{})
        saveSnapshot(*editor, snapshots, "capture-cleared-minimum", 900, 760);
    editor.reset();
    processor.releaseResources();
    processor.setPlayHead(nullptr);

    juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Standalone);
    Mode3AudioProcessor standalone;
    standalone.prepareToPlay(8000.0, 512);
    std::unique_ptr<juce::AudioProcessorEditor> standaloneEditor(standalone.createEditor());
    auto* standaloneCapture = dynamic_cast<juce::Button*>(standaloneEditor->findChildWithID("capture.start"));
    auto* standaloneClear = dynamic_cast<juce::Button*>(standaloneEditor->findChildWithID("source.clear"));
    require(standaloneCapture != nullptr && standaloneCapture->isVisible() && !standaloneCapture->isEnabled(),
            "standalone capture remains visible but unavailable");
    require(standaloneClear != nullptr && standaloneClear->isVisible() && !standaloneClear->isEnabled(),
            "empty standalone shows clear audio disabled");
    standaloneEditor.reset();
    standalone.releaseResources();
}
}

int main(int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    const TestFolder temporary;
    juce::File snapshots;
    if (argc == 3 && juce::String::fromUTF8(argv[1]) == "--snapshots")
        snapshots = juce::File::getCurrentWorkingDirectory().getChildFile(juce::String::fromUTF8(argv[2]));
    testCaptureService(temporary.root);
    testProcessorCapture(temporary.root);
    testHostedCaptureFormats(temporary.root);
    testUnsupportedCapture(temporary.root);
    testClearAudio(temporary.root);
    testFinalisingPassthrough(temporary.root);
    testOfflineCaptureCancellation(temporary.root);
    testCaptureControls(temporary.root, snapshots);
    std::cout << "Audio capture: " << checks << " checks passed\n";
    return 0;
}
