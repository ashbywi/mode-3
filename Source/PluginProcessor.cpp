#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "ARAIntegration.h"
#include "ARAParameterBridge.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace
{
constexpr int64_t maximumClipBytes = 256 * 1024 * 1024;

juce::File defaultRenderFolder()
{
    return juce::File::getSpecialLocation(juce::File::userMusicDirectory)
        .getChildFile("Mode3").getChildFile("Renders");
}

juce::File defaultCaptureFolder()
{
    return juce::File::getSpecialLocation(juce::File::userMusicDirectory)
        .getChildFile("Mode3").getChildFile("Captures");
}

bool validDenominator(int value) noexcept
{
    return value >= 1 && value <= 32 && (value & (value - 1)) == 0;
}

mode3::RenderOptions sanitiseRenderOptions(mode3::RenderOptions options)
{
    if (options.unit != mode3::RenderOptions::Unit::bars)
        options.unit = mode3::RenderOptions::Unit::seconds;
    if (!std::isfinite(options.length))
        options.length = options.unit == mode3::RenderOptions::Unit::bars ? 4.0 : 10.0;
    options.length = options.unit == mode3::RenderOptions::Unit::bars
        ? juce::jlimit(0.25, 128.0, options.length) : juce::jlimit(0.1, 300.0, options.length);
    options.crossfadeMs = std::isfinite(options.crossfadeMs) ? juce::jlimit(1.0, 200.0, options.crossfadeMs) : 10.0;
    options.manualBpm = std::isfinite(options.manualBpm) ? juce::jlimit(20.0, 400.0, options.manualBpm) : 120.0;
    options.manualNumerator = juce::jlimit(1, 32, options.manualNumerator);
    if (!validDenominator(options.manualDenominator))
        options.manualDenominator = 4;
    return options;
}

bool sameRenderOptions(const mode3::RenderOptions& a, const mode3::RenderOptions& b) noexcept
{
    return a.unit == b.unit && juce::exactlyEqual(a.length, b.length) && a.boundaryCrossfade == b.boundaryCrossfade
        && juce::exactlyEqual(a.crossfadeMs, b.crossfadeMs) && juce::exactlyEqual(a.manualBpm, b.manualBpm)
        && a.manualNumerator == b.manualNumerator && a.manualDenominator == b.manualDenominator;
}

bool readStateNumber(const juce::ValueTree& state, const char* key, double& result)
{
    if (!state.hasProperty(key))
        return false;
    const auto text = state.getProperty(key).toString().trim();
    const auto* begin = text.toRawUTF8();
    char* end = nullptr;
    result = std::strtod(begin, &end);
    return end != begin && *end == '\0' && std::isfinite(result);
}

juce::Range<double> sanitiseLoopSelection(double start, double end, size_t frames)
{
    if (!std::isfinite(start) || !std::isfinite(end) || end < start)
        return {0.0, 1.0};
    start = juce::jlimit(0.0, 1.0, start);
    end = juce::jlimit(0.0, 1.0, end);
    if (frames == 0)
        return end > start ? juce::Range<double>{start, end} : juce::Range<double>{0.0, 1.0};
    const auto count = static_cast<double>(frames);
    const auto first = std::min(frames - 1, static_cast<size_t>(std::round(start * count)));
    const auto last = std::clamp(static_cast<size_t>(std::round(end * count)), first + 1, frames);
    return {static_cast<double>(first) / count, static_cast<double>(last) / count};
}

juce::Range<double> loopSelectionFromState(const juce::ValueTree& state)
{
    double start = 0.0, end = 1.0;
    if (!readStateNumber(state, "loopStart", start) || !readStateNumber(state, "loopEnd", end) || end <= start)
        return {0.0, 1.0};
    return sanitiseLoopSelection(start, end, 0);
}

mode3::RenderOptions renderOptionsFromState(const juce::ValueTree& state)
{
    mode3::RenderOptions options;
    if (state.getProperty("renderUnit").toString() == "bars")
        options.unit = mode3::RenderOptions::Unit::bars;
    double value = 0.0;
    if (readStateNumber(state, "renderLength", value)) options.length = value;
    if (readStateNumber(state, "renderBoundaryCrossfade", value)) options.boundaryCrossfade = value >= 0.5;
    if (readStateNumber(state, "renderCrossfadeMs", value)) options.crossfadeMs = value;
    if (readStateNumber(state, "renderManualBpm", value)) options.manualBpm = value;
    if (readStateNumber(state, "renderManualNumerator", value))
        options.manualNumerator = static_cast<int>(juce::jlimit(1.0, 32.0, value));
    if (readStateNumber(state, "renderManualDenominator", value))
        options.manualDenominator = static_cast<int>(juce::jlimit(1.0, 32.0, value));
    return sanitiseRenderOptions(options);
}

struct LoadCompletion
{
    std::atomic<int>& pending;
    juce::WaitableEvent& event;
    ~LoadCompletion() { --pending; event.signal(); }
};

struct AudioClipLock
{
    AudioClipLock(const juce::CriticalSection& mutexIn, bool realtime) : mutex(mutexIn)
    {
        if (realtime)
            locked = mutex.tryEnter();
        else
        {
            mutex.enter();
            locked = true;
        }
    }
    ~AudioClipLock() { if (locked) mutex.exit(); }
    const juce::CriticalSection& mutex;
    bool locked{false};
};
}

juce::String Mode3AudioProcessor::voiceID(int index, const juce::String& suffix)
{
    return "v" + juce::String(index + 1) + "." + suffix;
}

juce::AudioProcessorValueTreeState::ParameterLayout Mode3AudioProcessor::createParameters()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    const std::array<float, 3> defaultSemitones{{0.0f, -12.0f, 7.0f}};
    const std::array<float, 3> pans{{-0.55f, 0.0f, 0.55f}};
    const auto pitchAttributes = juce::AudioParameterFloatAttributes().withLabel("st")
        .withStringFromValueFunction([](float value, int)
        {
            const auto rounded = std::abs(value) < 0.005f ? 0.0f : value;
            return (rounded > 0.0f ? juce::String("+") : juce::String()) + juce::String(rounded, 2);
        })
        .withValueFromStringFunction([](const juce::String& value) { return value.getFloatValue(); });
    for (int i = 0; i < 3; ++i)
    {
        const auto name = "Voice " + juce::String(i + 1) + " ";
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{voiceID(i, "pitch"), 1}, name + "Pitch",
            juce::NormalisableRange<float>{-24.0f, 24.0f, 0.0f},
            defaultSemitones[static_cast<size_t>(i)], pitchAttributes));
        layout.add(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID{voiceID(i, "reverse"), 1}, name + "Reverse", false));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{voiceID(i, "gain"), 1}, name + "Level", -60.0f, 0.0f, -12.0f));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{voiceID(i, "pan"), 1}, name + "Pan", -1.0f, 1.0f, pans[static_cast<size_t>(i)]));
    }
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"master", 1}, "Output Level", -24.0f, 0.0f, -3.0f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"fade", 1}, "Loop Edge Fade", 0.0f, 20.0f, 5.0f));
    // Append new controls and use a newer AU version hint so existing Logic
    // automation continues to address the original parameters in the same order.
    for (int i = 0; i < 3; ++i)
        layout.add(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID{voiceID(i, "mute"), 2}, "Voice " + juce::String(i + 1) + " Mute", false));
    for (int i = 0; i < 3; ++i)
        layout.add(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID{voiceID(i, "semitone"), 3}, "Voice " + juce::String(i + 1) + " Semitone", false));
    const juce::StringArray divisions{"2", "4", "8", "16", "32"};
    for (int i = 0; i < 3; ++i)
    {
        const auto name = "Voice " + juce::String(i + 1) + " ";
        layout.add(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID{voiceID(i, "scrambleOn"), 4}, name + "Scrambler", false));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{voiceID(i, "scrambleMix"), 4}, name + "Scrambler Mix", 0.0f, 1.0f, 1.0f));
        layout.add(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID{voiceID(i, "scrambleSlices"), 4}, name + "Scrambler Divisions", divisions, 2));
        layout.add(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID{voiceID(i, "scrambleEvolve"), 4}, name + "Scrambler Evolve", false));
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID{voiceID(i, "scrambleSeed"), 4}, name + "Scrambler Pattern", 0, 65535, 1001 + i * 997));
        layout.add(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID{voiceID(i, "filterOn"), 4}, name + "Filter", false));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{voiceID(i, "filterTone"), 4}, name + "Filter Tone",
            juce::NormalisableRange<float>{-1.0f, 1.0f, 0.0f}, 0.0f));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{voiceID(i, "filterResonance"), 4}, name + "Filter Resonance", 0.0f, 1.0f, 0.15f));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{voiceID(i, "filterDrive"), 4}, name + "Filter Drive", 0.0f, 1.0f, 0.0f));
    }
    layout.add(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID{"scramble.link", 4}, "Scrambler Link All Heads", false));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"scramble.mix", 4}, "Linked Scrambler Mix", 0.0f, 1.0f, 1.0f));
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"scramble.slices", 4}, "Linked Scrambler Divisions", divisions, 2));
    layout.add(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID{"scramble.evolve", 4}, "Linked Scrambler Evolve", false));
    layout.add(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID{"scramble.seed", 4}, "Linked Scrambler Pattern", 0, 65535, 4242));
    return layout;
}

Mode3AudioProcessor::Mode3AudioProcessor()
    : AudioProcessor(BusesProperties().withInput("Input", juce::AudioChannelSet::stereo(), true)
                                      .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      parameters(*this, nullptr, "Mode3State", createParameters())
{
    renderFolder = defaultRenderFolder();
    captureFolder = defaultCaptureFolder();
    if (wrapperType == wrapperType_Standalone)
    {
        auto layout = getBusesLayout();
        layout.inputBuses.getReference(0) = juce::AudioChannelSet::disabled();
        setBusesLayout(layout); // File auditioning needs an output device only.
    }
    formats.registerBasicFormats();
    for (int i = 0; i < 3; ++i)
    {
        auto& p = voiceParams[static_cast<size_t>(i)];
        p.pitch = parameters.getRawParameterValue(voiceID(i, "pitch"));
        p.semitone = parameters.getRawParameterValue(voiceID(i, "semitone"));
        p.reverse = parameters.getRawParameterValue(voiceID(i, "reverse"));
        p.gain = parameters.getRawParameterValue(voiceID(i, "gain"));
        p.pan = parameters.getRawParameterValue(voiceID(i, "pan"));
        p.mute = parameters.getRawParameterValue(voiceID(i, "mute"));
        p.scramble = {parameters.getRawParameterValue(voiceID(i, "scrambleOn")),
                      parameters.getRawParameterValue(voiceID(i, "scrambleMix")),
                      parameters.getRawParameterValue(voiceID(i, "scrambleSlices")),
                      parameters.getRawParameterValue(voiceID(i, "scrambleEvolve")),
                      parameters.getRawParameterValue(voiceID(i, "scrambleSeed"))};
        p.filterOn = parameters.getRawParameterValue(voiceID(i, "filterOn"));
        p.filterTone = parameters.getRawParameterValue(voiceID(i, "filterTone"));
        p.filterResonance = parameters.getRawParameterValue(voiceID(i, "filterResonance"));
        p.filterDrive = parameters.getRawParameterValue(voiceID(i, "filterDrive"));
    }
    globalScrambleParams = {parameters.getRawParameterValue("scramble.link"),
                           parameters.getRawParameterValue("scramble.mix"),
                           parameters.getRawParameterValue("scramble.slices"),
                           parameters.getRawParameterValue("scramble.evolve"),
                           parameters.getRawParameterValue("scramble.seed")};
    masterParam = parameters.getRawParameterValue("master");
    fadeParam = parameters.getRawParameterValue("fade");
}

Mode3AudioProcessor::~Mode3AudioProcessor()
{
    stopTimer();
    invalidateCapture();
    stopRenderPreview();
    offlineRenderer.cancel();
    araParameters.reset();
    shuttingDown.store(true);
    ++loadGeneration;
    loader.removeAllJobs(true, -1);
}

void Mode3AudioProcessor::didBindToARA() noexcept
{
    invalidateCapture();
    stopRenderPreview();
    juce::AudioProcessorARAExtension::didBindToARA();
    araActive.store(true);
    hostTransport.store(true);
    // Playback-only instances are transient: their default AU parameters must
    // never replace edits stored by a separate, persistent editor instance.
    if (isEditorView() || isEditorRenderer())
        araParameters = std::make_unique<Mode3ARAParameterBridge>(*this);
}

void Mode3AudioProcessor::setARAEditorOpen(bool open)
{
    if (araParameters != nullptr)
        araParameters->setEditorOpen(open);
}

void Mode3AudioProcessor::prepareToPlay(double rate, int samplesPerBlock)
{
    invalidateCapture();
    sampleRateHz = rate;
    capturePreparedRate.store(std::isfinite(rate) && rate > 0.0 ? rate : 0.0);
    capturePreparedChannels.store(getTotalNumInputChannels());
    renderSampleRate.store(std::isfinite(rate) && rate > 0.0 ? rate : 44100.0);
    renderHostTimingValid.store(false);
    {
        const juce::ScopedLock lock(clipMutex);
        // A loader may have replaced the clip while the host was suspended.
        // Detach before prepare(), which seeks the previously attached source.
        engine.setClip(nullptr);
        activeClip = nullptr;
        engine.prepare(rate);
    }
    expectedHostSample = -1.0;
    wasPlaying = false;
    prepareToPlayForARA(rate, samplesPerBlock, getTotalNumOutputChannels(), getProcessingPrecision());
}

void Mode3AudioProcessor::releaseResources()
{
    invalidateCapture();
    capturePreparedRate.store(0.0);
    capturePreparedChannels.store(0);
    stopRenderPreview();
    releaseResourcesForARA();
}

bool Mode3AudioProcessor::isBusesLayoutSupported(const BusesLayout& layout) const
{
    const auto output = layout.getMainOutputChannelSet();
    return (output == juce::AudioChannelSet::mono() || output == juce::AudioChannelSet::stereo())
        && (layout.getMainInputChannelSet() == output
            || (wrapperType == wrapperType_Standalone && layout.getMainInputChannelSet().isDisabled()));
}

mode3::ScrambleSettings Mode3AudioProcessor::ScrambleParameterPointers::read() const noexcept
{
    constexpr std::array<int, 5> divisions{{2, 4, 8, 16, 32}};
    const auto choice = slices->load();
    const auto index = std::isfinite(choice) ? juce::jlimit(0, 4, static_cast<int>(choice)) : 2;
    const auto pattern = seed->load();
    mode3::ScrambleSettings result;
    result.enabled = enabled->load() >= 0.5f;
    result.mix = mix->load();
    result.slices = divisions[static_cast<size_t>(index)];
    result.evolve = evolve->load() >= 0.5f;
    result.seed = std::isfinite(pattern) ? static_cast<uint32_t>(juce::jlimit(0.0f, 65535.0f, pattern)) : 1;
    return result;
}

mode3::VoiceSettings Mode3AudioProcessor::readVoiceSettings() const noexcept
{
    mode3::VoiceSettings result;
    for (size_t i = 0; i < result.size(); ++i)
    {
        const auto& p = voiceParams[i];
        // Quantisation is a playback mode: retaining the raw pitch lets switching
        // back to continuous tuning recover the previous fine adjustment.
        const auto pitch = mode3::effectivePitchSemitones(p.pitch->load(), p.semitone->load() >= 0.5f);
        result[i].speed = mode3::pitchRatioForSemitone(pitch);
        result[i].reverse = p.reverse->load() >= 0.5f;
        // Mute changes the smoothed DSP gain target, not the saved level or
        // playback phase. The same settings feed standalone, AU, and ARA.
        result[i].gain = p.mute->load() >= 0.5f ? 0.0f
            : juce::Decibels::decibelsToGain(p.gain->load(), -60.0f);
        result[i].pan = p.pan->load();
        result[i].scramble = p.scramble.read();
        result[i].filter = {p.filterOn->load() >= 0.5f, p.filterTone->load(),
                            p.filterResonance->load(), p.filterDrive->load()};
    }
    return result;
}

void Mode3AudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    midi.clear();
    const auto voices = readVoiceSettings();
    const auto master = juce::Decibels::decibelsToGain(masterParam->load());
    const auto fade = fadeParam->load();
    const auto scramble = globalScrambleParams.read();
    auto* renderer = getPlaybackRenderer<Mode3PlaybackRenderer>();
    araActive.store(isBoundToARA());
    if (renderer != nullptr)
        renderer->setParameters(voices, master, fade, scramble);
    if (processBlockForARA(buffer, isRealtime(), getPlayHead()))
    {
        hostTransport.store(true);
        if (renderer != nullptr)
        {
            const auto positions = renderer->getNormalisedPositions();
            for (size_t i = 0; i < positions.size(); ++i)
                playheadPositions[i].store(positions[i]);
        }
        return;
    }

    const bool standalone = wrapperType == wrapperType_Standalone;
    const auto position = getPlayHead() != nullptr ? getPlayHead()->getPosition()
                                                  : juce::Optional<juce::AudioPlayHead::PositionInfo>{};
    const bool followHost = !standalone && position.hasValue();
    hostTransport.store(followHost);
    const auto bpm = followHost ? position->getBpm() : juce::Optional<double>{};
    const auto signature = followHost ? position->getTimeSignature()
                                     : juce::Optional<juce::AudioPlayHead::TimeSignature>{};
    const bool timingValid = bpm.hasValue() && signature.hasValue()
        && std::isfinite(*bpm) && *bpm > 0.0 && signature->numerator > 0
        && signature->denominator > 0;
    renderTimingVersion.fetch_add(1);
    if (timingValid)
    {
        renderHostBpm.store(*bpm);
        renderHostNumerator.store(signature->numerator);
        renderHostDenominator.store(signature->denominator);
    }
    renderHostTimingValid.store(timingValid);
    renderTimingVersion.fetch_add(1);
    const bool playing = followHost ? position->getIsPlaying() : previewPlaying.load();
    const bool realtime = isRealtime() == Realtime::yes;
    bool captureTimelineKnown = false;
    double captureTimelineSample = 0.0;
    if (followHost)
    {
        if (const auto samples = position->getTimeInSamples())
        {
            captureTimelineKnown = true;
            captureTimelineSample = static_cast<double>(*samples);
        }
        else if (const auto seconds = position->getTimeInSeconds())
        {
            captureTimelineKnown = std::isfinite(*seconds);
            captureTimelineSample = *seconds * sampleRateHz;
        }
    }
    // Capture receives the actual insert input before any audition or loop DSP.
    // Keep monitoring dry until the worker's new source is published by the timer.
    const auto captureOwnsBlock = audioCapture.processInput(buffer.getArrayOfReadPointers(),
            std::min(getTotalNumInputChannels(), buffer.getNumChannels()), buffer.getNumSamples(),
            sampleRateHz, followHost && playing, realtime, captureTimelineKnown, captureTimelineSample);
    if (!realtime && (captureOwnsBlock || capturePendingPublication.load()))
        captureDiscarded.store(true);
    if (realtime && (captureOwnsBlock || capturePendingPublication.load()))
    {
        wasPlaying = false;
        expectedHostSample = -1.0;
        return;
    }
    // Session restoration decodes off-thread. Offline bounces must wait for
    // that work rather than silently rendering a missing or previous source.
    if (!realtime)
        while (pendingLoads.load() > 0 && !shuttingDown.load())
            loadFinished.wait(50);
    const AudioClipLock lock(clipMutex, realtime);
    if (!lock.locked)
    {
        buffer.clear();
        return;
    }
    // Audition is independent of transport and is never part of an offline bounce.
    // Its immutable samples remain owned here after playback finishes.
    if (realtime && processRenderPreview(buffer))
    {
        wasPlaying = false;
        return;
    }
    if (clip == nullptr)
    {
        if (standalone)
            buffer.clear();
        wasPlaying = false;
        return; // Ordinary AU is dry until a file is loaded.
    }
    const auto fullDuration = static_cast<double>(clip->channels.front().size()) / clip->sampleRate;
    engine.setClip(clip.get(), loopSelection.getStart() * fullDuration,
                   loopSelection.getLength() * fullDuration);
    engine.setParameters(voices, master, fade);
    engine.setGlobalScramble(scramble);
    const bool clipChanged = activeClip != clip.get();
    activeClip = clip.get();
    const bool reset = resetPreview.exchange(false);
    if (!playing)
    {
        buffer.clear();
        wasPlaying = false;
        const auto positions = engine.getNormalisedPositions();
        for (size_t i = 0; i < positions.size(); ++i)
            playheadPositions[i].store(loopSelection.getStart() + positions[i] * loopSelection.getLength());
        return;
    }
    if (followHost)
    {
        double hostSample = expectedHostSample >= 0.0 ? expectedHostSample : 0.0;
        if (const auto samples = position->getTimeInSamples())
            hostSample = static_cast<double>(*samples);
        else if (const auto seconds = position->getTimeInSeconds())
            hostSample = *seconds * sampleRateHz;
        if (!wasPlaying || clipChanged || reset || std::abs(hostSample - expectedHostSample) > 1.0)
            engine.seek(hostSample);
        expectedHostSample = hostSample + buffer.getNumSamples();
    }
    else if (!wasPlaying || clipChanged || reset)
    {
        engine.seek(0.0);
    }
    engine.process(buffer.getArrayOfWritePointers(), buffer.getNumChannels(), buffer.getNumSamples());
    wasPlaying = true;
    const auto positions = engine.getNormalisedPositions();
    for (size_t i = 0; i < positions.size(); ++i)
        playheadPositions[i].store(loopSelection.getStart() + positions[i] * loopSelection.getLength());
}

juce::Range<double> Mode3AudioProcessor::getLoopSelection() const
{
    if (isARAActive())
        return {0.0, 1.0};
    const juce::ScopedLock lock(clipMutex);
    return loopSelection;
}

void Mode3AudioProcessor::setLoopSelection(juce::Range<double> range)
{
    applyLoopSelection(range, nullptr, false);
}

void Mode3AudioProcessor::setLoopSelection(juce::Range<double> range,
                                         const std::shared_ptr<const mode3::Clip>& expectedSource)
{
    applyLoopSelection(range, expectedSource.get(), true);
}

void Mode3AudioProcessor::applyLoopSelection(juce::Range<double> range,
                                           const mode3::Clip* expectedSource, bool checkSource)
{
    if (isARAActive() || audioCapture.isActive() || capturePendingPublication.load())
        return;
    {
        const juce::ScopedLock lock(clipMutex);
        if (clip == nullptr || clip->channels.empty() || (checkSource && clip.get() != expectedSource))
            return;
        const auto selected = sanitiseLoopSelection(range.getStart(), range.getEnd(),
                                                   clip->channels.front().size());
        if (selected == loopSelection)
            return;
        loopSelection = selected;
        resetPreview.store(true);
        for (auto& position : playheadPositions)
            position.store(selected.getStart());
    }
    updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true));
}

void Mode3AudioProcessor::resetLoopSelection()
{
    setLoopSelection({0.0, 1.0});
}

bool Mode3AudioProcessor::canCapture() const
{
    const auto channels = capturePreparedChannels.load();
    return (wrapperType == wrapperType_AudioUnit || wrapperType == wrapperType_VST3) && !isARAActive()
        && capturePreparedRate.load() > 0.0 && channels >= 1 && channels <= 2
        && isRealtime() == Realtime::yes && pendingLoads.load() == 0
        && !audioCapture.isActive() && !capturePendingPublication.load()
        && !offlineRenderer.getState().busy;
}

juce::File Mode3AudioProcessor::getCaptureFolder() const
{
    const juce::ScopedLock lock(clipMutex);
    return captureFolder;
}

void Mode3AudioProcessor::setCaptureFolder(const juce::File& folder)
{
    {
        const juce::ScopedLock lock(clipMutex);
        const auto selected = folder == juce::File{} ? defaultCaptureFolder() : folder;
        if (selected == captureFolder) return;
        captureFolder = selected;
    }
    updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true));
}

mode3::CaptureState Mode3AudioProcessor::getCaptureState() const
{
    auto state = audioCapture.getState();
    if (capturePendingPublication.load() && !state.isActive())
    {
        state.phase = mode3::CaptureState::Phase::finalising;
        state.message = "Finishing capture and loading the new source...";
    }
    else if (!state.isActive() && captureDiscarded.load())
        state.message = "Capture cancelled. Previous source kept.";
    return state;
}

bool Mode3AudioProcessor::startCapture()
{
    if (!canCapture())
    {
        if (!audioCapture.isActive() && !capturePendingPublication.load())
        {
            captureStatusVisible.store(false);
            setStatus((wrapperType != wrapperType_AudioUnit && wrapperType != wrapperType_VST3) || isARAActive()
                ? "Capture needs a regular AU or VST3 instance on a mono or stereo audio track."
                : "Capture is unavailable until audio setup, loading, and rendering have finished.");
        }
        return false;
    }
    stopRenderPreview();
    previewPlaying.store(false);
    const juce::ScopedLock lock(clipMutex);
    captureSourceGeneration = ++loadGeneration;
    captureDiscarded.store(false);
    capturePendingPublication.store(true);
    captureStatusVisible.store(true);
    if (!audioCapture.start(capturePreparedRate.load(), capturePreparedChannels.load(), captureFolder))
    {
        capturePendingPublication.store(false);
        return false;
    }
    startTimer(25);
    return true;
}

void Mode3AudioProcessor::stopCapture()
{
    audioCapture.stop();
    if (capturePendingPublication.load()) startTimer(25);
}

void Mode3AudioProcessor::cancelCapture()
{
    captureDiscarded.store(true);
    audioCapture.cancel();
    // Keep the timer alive to report cancellation after the worker retires PCM.
    if (capturePendingPublication.load()) startTimer(25);
}

void Mode3AudioProcessor::invalidateCapture()
{
    captureDiscarded.store(true);
    audioCapture.cancel();
    const juce::ScopedLock lock(clipMutex);
    captureSourceGeneration = 0;
    capturePendingPublication.store(false);
    captureStatusVisible.store(false);
}

bool Mode3AudioProcessor::synchroniseCaptureCompletion()
{
    const juce::ScopedLock lock(clipMutex);
    if (!capturePendingPublication.load()) return false;
    const auto result = audioCapture.getResult();
    if (result.state.isActive()) return false;
    capturePendingPublication.store(false);
    if (captureDiscarded.load() || captureSourceGeneration != loadGeneration.load() || isARAActive()
        || result.audio == nullptr || result.state.file == juce::File{})
        return false;
    publishClip(result.audio, result.state.file.getFileName(), result.state.file.getFullPathName(),
                captureSourceGeneration, {0.0, 1.0});
    return true;
}

mode3::RenderOptions Mode3AudioProcessor::getRenderOptions() const
{
    const juce::ScopedLock lock(clipMutex);
    return renderOptions;
}

void Mode3AudioProcessor::setRenderOptions(mode3::RenderOptions options)
{
    options = sanitiseRenderOptions(options);
    {
        const juce::ScopedLock lock(clipMutex);
        if (sameRenderOptions(options, renderOptions))
            return;
        renderOptions = options;
        renderMessage.clear();
    }
    updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true));
}

juce::File Mode3AudioProcessor::getRenderFolder() const
{
    const juce::ScopedLock lock(clipMutex);
    return renderFolder;
}

void Mode3AudioProcessor::setRenderFolder(const juce::File& folder)
{
    {
        const juce::ScopedLock lock(clipMutex);
        const auto selected = folder == juce::File{} ? defaultRenderFolder() : folder;
        if (selected == renderFolder)
            return;
        renderFolder = selected;
        renderMessage.clear();
    }
    updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true));
}

mode3::RenderTiming Mode3AudioProcessor::timingForOptions(const mode3::RenderOptions& options) const
{
    mode3::RenderTiming timing{options.manualBpm, options.manualNumerator, options.manualDenominator, false};
    for (;;)
    {
        const auto before = renderTimingVersion.load();
        if ((before & 1U) != 0)
            continue;
        const auto valid = renderHostTimingValid.load();
        const mode3::RenderTiming host{renderHostBpm.load(), renderHostNumerator.load(),
                                      renderHostDenominator.load(), true};
        if (renderTimingVersion.load() != before)
            continue;
        if (valid)
            timing = host;
        return timing;
    }
}

mode3::RenderTiming Mode3AudioProcessor::getRenderTiming() const
{
    return timingForOptions(getRenderOptions());
}

void Mode3AudioProcessor::setRenderMessage(juce::String message)
{
    const juce::ScopedLock lock(clipMutex);
    renderMessage = std::move(message);
}

bool Mode3AudioProcessor::startRender()
{
    if (audioCapture.isActive() || capturePendingPublication.load())
    {
        setRenderMessage("Finish or cancel capture before rendering.");
        return false;
    }
    if (isARAActive())
    {
        setRenderMessage("Load audio in regular AU, VST3, or standalone mode to render a shared loop.");
        return false;
    }
    if (pendingLoads.load() > 0)
    {
        setRenderMessage("Wait for the source audio to finish loading before rendering.");
        return false;
    }
    mode3::RenderSnapshot snapshot;
    mode3::RenderOptions options;
    juce::File folder;
    {
        const juce::ScopedLock lock(clipMutex);
        if (clip == nullptr || clip->channels.empty() || clip->channels.front().empty())
        {
            renderMessage = "Load an audio file before rendering a shared loop.";
            return false;
        }
        snapshot.source = clip;
        const auto duration = static_cast<double>(clip->channels.front().size()) / clip->sampleRate;
        snapshot.sourceStartSeconds = loopSelection.getStart() * duration;
        snapshot.sourceDurationSeconds = loopSelection.getLength() * duration;
        snapshot.sourceName = clipName;
        options = renderOptions;
        folder = renderFolder;
        renderMessage.clear();
    }
    snapshot.voices = readVoiceSettings();
    snapshot.scramble = globalScrambleParams.read();
    snapshot.masterGain = juce::Decibels::decibelsToGain(masterParam->load());
    snapshot.edgeFadeMs = fadeParam->load();
    snapshot.sampleRate = renderSampleRate.load();
    snapshot.timing = timingForOptions(options);
    if (!offlineRenderer.start(std::move(snapshot), options, folder))
        return false;
    startTimer(100);
    return true;
}

void Mode3AudioProcessor::cancelRender()
{
    offlineRenderer.cancel();
}

mode3::RenderState Mode3AudioProcessor::getRenderState() const
{
    auto state = offlineRenderer.getState();
    const juce::ScopedLock lock(clipMutex);
    if (!state.busy && renderMessage.isNotEmpty())
        state.message = renderMessage;
    return state;
}

void Mode3AudioProcessor::timerCallback()
{
    const auto state = offlineRenderer.getState();
    bool changed = synchroniseCaptureCompletion();
    if (!state.busy && state.file != juce::File{})
    {
        const juce::ScopedLock lock(clipMutex);
        const auto path = state.file.getFullPathName();
        if (path != lastRenderPath)
        {
            lastRenderPath = path;
            renderMessage.clear();
            changed = true;
        }
    }
    if (!state.busy && !audioCapture.isActive() && !capturePendingPublication.load())
        stopTimer();
    if (changed)
        updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true));
}

bool Mode3AudioProcessor::isRenderPreviewPlaying() const noexcept
{
    return renderPreviewActive.load() || renderPreviewLoading.load();
}

void Mode3AudioProcessor::stopRenderPreview()
{
    const juce::ScopedLock lock(clipMutex);
    if (renderPreviewLoading.load())
        renderMessage.clear();
    ++renderPreviewGeneration;
    renderPreviewActive.store(false);
    renderPreviewLoading.store(false);
}

bool Mode3AudioProcessor::startRenderPreview()
{
    if (audioCapture.isActive() || capturePendingPublication.load())
    {
        setRenderMessage("Finish or cancel capture before previewing a rendered file.");
        return false;
    }
    if (isARAActive())
    {
        setRenderMessage("Rendered-file preview is available in regular AU, VST3, or standalone mode.");
        return false;
    }
    const auto state = offlineRenderer.getState();
    if (state.busy)
    {
        setRenderMessage("Wait for the render to finish before previewing it.");
        return false;
    }
    if (state.file == juce::File{})
    {
        setRenderMessage("Render a WAV file before starting its preview.");
        return false;
    }
    stopRenderPreview();
    const auto generation = renderPreviewGeneration.load();
    previewPlaying.store(false);
    {
        const juce::ScopedLock lock(clipMutex);
        if (state.audio != nullptr)
        {
            renderPreviewClip = state.audio;
            renderPreviewFile = state.file;
        }
        if (renderPreviewClip != nullptr && renderPreviewFile == state.file)
        {
            renderPreviewCursor = 0.0;
            renderPreviewActive.store(true);
            renderMessage.clear();
            return true;
        }
        renderMessage = "Loading the rendered WAV for preview...";
        renderPreviewLoading.store(true);
    }
    loader.addJob([this, file = state.file, generation]
    {
        const auto fail = [this, generation](const juce::String& message)
        {
            const juce::ScopedLock lock(clipMutex);
            if (generation == renderPreviewGeneration.load() && !shuttingDown.load())
            {
                renderPreviewLoading.store(false);
                renderMessage = message;
            }
        };
        try
        {
            if (generation != renderPreviewGeneration.load() || shuttingDown.load())
                return;
            std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
            if (reader == nullptr)
            {
                fail("The rendered WAV is missing or unreadable. Restore it or render a new file.");
                return;
            }
            if (reader->numChannels < 1 || reader->numChannels > 2 || reader->lengthInSamples < 1
                || !std::isfinite(reader->sampleRate) || reader->sampleRate <= 0.0
                || reader->lengthInSamples > maximumClipBytes / static_cast<int64_t>(sizeof(float) * reader->numChannels))
            {
                fail("The rendered WAV is not a supported mono/stereo file within the 256 MiB preview limit.");
                return;
            }
            auto decoded = std::make_shared<mode3::Clip>();
            decoded->sampleRate = reader->sampleRate;
            decoded->channels.resize(reader->numChannels);
            for (auto& channel : decoded->channels)
                channel.resize(static_cast<size_t>(reader->lengthInSamples));
            juce::AudioBuffer<float> scratch(static_cast<int>(reader->numChannels), 8192);
            for (int64_t start = 0; start < reader->lengthInSamples; start += scratch.getNumSamples())
            {
                if (generation != renderPreviewGeneration.load() || shuttingDown.load())
                    return;
                const auto count = static_cast<int>(std::min<int64_t>(scratch.getNumSamples(), reader->lengthInSamples - start));
                if (!reader->read(&scratch, 0, count, start, true, reader->numChannels > 1))
                {
                    fail("The rendered WAV could not be decoded completely. Render a new file.");
                    return;
                }
                for (size_t channel = 0; channel < decoded->channels.size(); ++channel)
                    std::copy_n(scratch.getReadPointer(static_cast<int>(channel)), count,
                                decoded->channels[channel].data() + start);
            }
            const juce::ScopedLock lock(clipMutex);
            if (generation != renderPreviewGeneration.load() || shuttingDown.load())
                return;
            renderPreviewClip = std::move(decoded);
            renderPreviewFile = file;
            renderPreviewCursor = 0.0;
            renderMessage.clear();
            renderPreviewActive.store(true);
            renderPreviewLoading.store(false);
        }
        catch (...)
        {
            fail("The rendered WAV could not be loaded for preview; available memory may be insufficient.");
        }
    });
    return true;
}

bool Mode3AudioProcessor::processRenderPreview(juce::AudioBuffer<float>& output)
{
    if (!renderPreviewActive.load())
    {
        if (renderPreviewLoading.load())
        {
            output.clear();
            return true;
        }
        return false;
    }
    output.clear();
    if (renderPreviewClip == nullptr || renderPreviewClip->channels.empty()
        || renderPreviewClip->channels.front().empty())
    {
        renderPreviewActive.store(false);
        return true;
    }
    const auto& audio = *renderPreviewClip;
    auto frames = audio.channels.front().size();
    for (const auto& channel : audio.channels)
        frames = std::min(frames, channel.size());
    const auto outputRate = renderSampleRate.load();
    const auto step = audio.sampleRate / outputRate;
    const auto outputFrames = std::ceil(static_cast<double>(frames) * outputRate / audio.sampleRate);
    for (int sample = 0; sample < output.getNumSamples() && renderPreviewCursor < outputFrames; ++sample)
    {
        const auto sourcePosition = std::min(renderPreviewCursor * step, static_cast<double>(frames - 1));
        const auto first = static_cast<size_t>(sourcePosition);
        const auto next = std::min(first + 1, frames - 1);
        const auto fraction = sourcePosition - static_cast<double>(first);
        const auto read = [&](size_t channel)
        {
            const auto a = static_cast<double>(audio.channels[channel][first]);
            const auto b = static_cast<double>(audio.channels[channel][next]);
            const auto value = a + fraction * (b - a);
            return std::isfinite(value) ? static_cast<float>(value) : 0.0f;
        };
        const auto left = read(0);
        const auto right = audio.channels.size() > 1 ? read(1) : left;
        if (output.getNumChannels() == 1)
            output.setSample(0, sample, static_cast<float>((static_cast<double>(left) + right) * 0.5));
        else if (output.getNumChannels() >= 2)
        {
            output.setSample(0, sample, left);
            output.setSample(1, sample, right);
        }
        renderPreviewCursor += 1.0;
    }
    if (renderPreviewCursor >= outputFrames)
        renderPreviewActive.store(false);
    return true;
}

void Mode3AudioProcessor::setPreviewPlaying(bool playing) noexcept
{
    if (playing && !previewPlaying.load())
        resetPreview.store(true);
    previewPlaying.store(playing);
}

void Mode3AudioProcessor::setStatus(juce::String text)
{
    const juce::ScopedLock lock(clipMutex);
    statusText = std::move(text);
}

void Mode3AudioProcessor::publishClip(std::shared_ptr<const mode3::Clip> newClip,
                                    juce::String name, juce::String filePath, uint64_t generation,
                                    juce::Range<double> selection)
{
    const juce::ScopedLock lock(clipMutex);
    if (shuttingDown.load() || generation != loadGeneration.load())
        return;
    clip = std::move(newClip);
    loopSelection = sanitiseLoopSelection(selection.getStart(), selection.getEnd(),
                                          clip->channels.front().size());
    clipName = std::move(name);
    sourcePath = std::move(filePath);
    statusText = "Ready / " + juce::String(clip->channels.front().size() / clip->sampleRate, 2)
               + " s / " + juce::String(clip->sampleRate / 1000.0, 1) + " kHz";
    resetPreview.store(true);
    if (!isARAActive())
        for (auto& position : playheadPositions)
            position.store(loopSelection.getStart());
}

void Mode3AudioProcessor::loadFile(const juce::File& file)
{
    loadFileWithSelection(file, {0.0, 1.0});
}

bool Mode3AudioProcessor::canClearAudio() const
{
    if (isARAActive())
        return false;
    const juce::ScopedLock lock(clipMutex);
    return clip != nullptr || sourcePath.isNotEmpty() || pendingLoads.load() > 0
        || audioCapture.isActive() || capturePendingPublication.load()
        || isPreviewPlaying() || isRenderPreviewPlaying();
}

void Mode3AudioProcessor::clearAudio()
{
    if (isARAActive())
        return; // ARA source audio belongs to the host.
    invalidateCapture();
    stopRenderPreview();
    previewPlaying.store(false);
    {
        const juce::ScopedLock lock(clipMutex);
        // Invalidate asynchronous imports before retiring the current source.
        // The audio callback uses this same lock and never releases source PCM.
        ++loadGeneration;
        engine.setClip(nullptr);
        activeClip = nullptr;
        clip.reset();
        clipName.clear();
        sourcePath.clear();
        loopSelection = {0.0, 1.0};
        renderPreviewClip.reset();
        renderPreviewFile = juce::File{};
        renderPreviewCursor = 0.0;
        resetPreview.store(true);
        for (auto& position : playheadPositions)
            position.store(0.0);
        statusText = "Audio cleared. Load audio or capture a new take.";
    }
    updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true));
}

void Mode3AudioProcessor::loadFileWithSelection(const juce::File& file, juce::Range<double> selection)
{
    invalidateCapture();
    const auto generation = ++loadGeneration;
    setStatus("Loading " + file.getFileName() + "...");
    ++pendingLoads;
    loader.addJob([this, file, generation, selection]
    {
        const LoadCompletion completion{pendingLoads, loadFinished};
        const auto reportError = [this, generation](juce::String message)
        {
            const juce::ScopedLock lock(clipMutex);
            if (generation == loadGeneration.load() && !shuttingDown.load())
                statusText = std::move(message);
        };
        try
        {
            if (generation != loadGeneration.load() || shuttingDown.load())
                return;
            std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
            if (reader == nullptr || reader->lengthInSamples < 1 || reader->sampleRate <= 0.0
                || reader->numChannels < 1 || reader->numChannels > 2)
            {
                reportError("Could not load audio. Choose a readable mono or stereo file.");
                return;
            }
            if (reader->lengthInSamples > maximumClipBytes / static_cast<int64_t>(sizeof(float) * reader->numChannels))
            {
                reportError("File exceeds the starter's 256 MiB decoded-audio limit. Trim it first.");
                return;
            }
            auto decoded = std::make_shared<mode3::Clip>();
            decoded->sampleRate = reader->sampleRate;
            decoded->channels.resize(reader->numChannels);
            for (auto& channel : decoded->channels)
                channel.resize(static_cast<size_t>(reader->lengthInSamples));
            juce::AudioBuffer<float> scratch(static_cast<int>(reader->numChannels), 8192);
            for (int64_t start = 0; start < reader->lengthInSamples; start += scratch.getNumSamples())
            {
                if (shuttingDown.load() || generation != loadGeneration.load())
                    return;
                const auto count = static_cast<int>(std::min<int64_t>(scratch.getNumSamples(), reader->lengthInSamples - start));
                if (!reader->read(&scratch, 0, count, start, true, reader->numChannels > 1))
                {
                    reportError("The audio file could not be decoded completely.");
                    return;
                }
                for (size_t channel = 0; channel < decoded->channels.size(); ++channel)
                    std::copy_n(scratch.getReadPointer(static_cast<int>(channel)), count,
                                decoded->channels[channel].data() + start);
            }
            publishClip(std::move(decoded), file.getFileName(), file.getFullPathName(), generation, selection);
        }
        catch (...)
        {
            reportError("Audio could not be loaded; available memory may be insufficient.");
        }
    });
}

void Mode3AudioProcessor::loadDemo()
{
    loadDemoWithSelection({0.0, 1.0});
}

void Mode3AudioProcessor::loadDemoWithSelection(juce::Range<double> selection)
{
    invalidateCapture();
    const auto generation = ++loadGeneration;
    setStatus("Making demo loop...");
    ++pendingLoads;
    loader.addJob([this, generation, selection]
    {
        const LoadCompletion completion{pendingLoads, loadFinished};
        auto demo = std::make_shared<mode3::Clip>();
        demo->sampleRate = 48000.0;
        demo->channels.resize(1);
        demo->channels[0].resize(192000);
        const std::array<double, 8> notes{{220.0, 261.625565, 329.627557, 391.995436,
                                          440.0, 391.995436, 329.627557, 261.625565}};
        for (size_t i = 0; i < demo->channels[0].size(); ++i)
        {
            const double t = static_cast<double>(i) / demo->sampleRate;
            const double local = std::fmod(t, 0.5);
            const double frequency = notes[static_cast<size_t>(t * 2.0) % notes.size()];
            const double envelope = (1.0 - std::exp(-local * 150.0)) * std::exp(-local * 7.0);
            const double phase = juce::MathConstants<double>::twoPi * frequency * local;
            demo->channels[0][i] = static_cast<float>(0.65 * envelope * (std::sin(phase) + 0.2 * std::sin(phase * 2.0)));
        }
        publishClip(std::move(demo), "Demo / glass arpeggio", ":demo:", generation, selection);
    });
}

std::shared_ptr<const mode3::Clip> Mode3AudioProcessor::getDisplayClip() const
{
    if (auto* renderer = getPlaybackRenderer<Mode3PlaybackRenderer>())
        return renderer->getDisplayClip();
    if (araParameters != nullptr)
        return araParameters->getDisplayClip();
    const juce::ScopedLock lock(clipMutex);
    return clip;
}

std::array<double, 3> Mode3AudioProcessor::getPlayheadPositions() const noexcept
{
    return {{playheadPositions[0].load(), playheadPositions[1].load(), playheadPositions[2].load()}};
}

juce::String Mode3AudioProcessor::getClipName() const
{
    if (isARAActive())
        return "ARA / host audio source";
    const juce::ScopedLock lock(clipMutex);
    return clipName;
}

juce::String Mode3AudioProcessor::getStatusText() const
{
    if (auto* renderer = getPlaybackRenderer<Mode3PlaybackRenderer>())
        return renderer->getStatusText();
    if (araParameters != nullptr)
        return "ARA connected. Controls edit the assigned host regions.";
    if (captureStatusVisible.load())
    {
        const auto capture = getCaptureState();
        if (capture.message.isNotEmpty()) return capture.message;
    }
    const juce::ScopedLock lock(clipMutex);
    return statusText;
}

void Mode3AudioProcessor::getStateInformation(juce::MemoryBlock& data)
{
    synchroniseCaptureCompletion();
    if (araParameters != nullptr)
        araParameters->synchronise();
    auto state = parameters.copyState();
    const auto rendered = offlineRenderer.getState();
    {
        const juce::ScopedLock lock(clipMutex);
        if (!rendered.busy && rendered.file != juce::File{})
            lastRenderPath = rendered.file.getFullPathName();
        state.setProperty("sourcePath", sourcePath, nullptr);
        state.setProperty("loopStart", loopSelection.getStart(), nullptr);
        state.setProperty("loopEnd", loopSelection.getEnd(), nullptr);
        state.setProperty("renderUnit", renderOptions.unit == mode3::RenderOptions::Unit::bars ? "bars" : "seconds", nullptr);
        state.setProperty("renderLength", renderOptions.length, nullptr);
        state.setProperty("renderBoundaryCrossfade", renderOptions.boundaryCrossfade, nullptr);
        state.setProperty("renderCrossfadeMs", renderOptions.crossfadeMs, nullptr);
        state.setProperty("renderManualBpm", renderOptions.manualBpm, nullptr);
        state.setProperty("renderManualNumerator", renderOptions.manualNumerator, nullptr);
        state.setProperty("renderManualDenominator", renderOptions.manualDenominator, nullptr);
        state.setProperty("renderFolder", renderFolder.getFullPathName(), nullptr);
        state.setProperty("renderLastFile", lastRenderPath, nullptr);
        state.setProperty("captureFolder", captureFolder.getFullPathName(), nullptr);
    }
    state.setProperty("version", 8, nullptr);
    if (const auto xml = state.createXml())
        copyXmlToBinary(*xml, data);
}

void Mode3AudioProcessor::setStateInformation(const void* data, int size)
{
    const auto xml = getXmlFromBinary(data, size);
    if (xml == nullptr || !xml->hasTagName(parameters.state.getType()))
        return;
    invalidateCapture();
    auto state = juce::ValueTree::fromXml(*xml);
    const auto savedPath = state.getProperty("sourcePath").toString();
    const auto savedSelection = loopSelectionFromState(state);
    const auto savedRenderOptions = renderOptionsFromState(state);
    const auto savedFolder = state.getProperty("renderFolder").toString();
    const auto savedRenderPath = state.getProperty("renderLastFile").toString();
    const auto savedCaptureFolder = state.getProperty("captureFolder").toString();
    const auto restoredCaptureFolder = juce::File::isAbsolutePath(savedCaptureFolder)
        ? juce::File(savedCaptureFolder) : defaultCaptureFolder();
    const auto restoredFolder = juce::File::isAbsolutePath(savedFolder) ? juce::File(savedFolder) : defaultRenderFolder();
    const auto restoredRender = juce::File::isAbsolutePath(savedRenderPath) ? juce::File(savedRenderPath) : juce::File{};
    // Older presets have no mute nodes. Restore their original audible state
    // even when loading them over a currently muted instance.
    for (int i = 0; i < 3; ++i)
    {
        const auto id = voiceID(i, "mute");
        if (!state.getChildWithProperty("id", id).isValid())
        {
            juce::ValueTree muteState("PARAM");
            muteState.setProperty("id", id, nullptr);
            muteState.setProperty("value", 0.0f, nullptr);
            state.addChild(muteState, -1, nullptr);
        }
    }
    // A preset saved before effects existed must not inherit the current
    // instance's enabled effects when loaded over it.
    for (auto* parameter : getParameters())
    {
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(parameter);
        if (ranged == nullptr)
            continue;
        const auto id = ranged->getParameterID();
        const auto isEffect = id.startsWith("scramble.") || id.contains(".scramble") || id.contains(".filter");
        if (isEffect && !state.getChildWithProperty("id", id).isValid())
        {
            juce::ValueTree effectState("PARAM");
            effectState.setProperty("id", id, nullptr);
            effectState.setProperty("value", ranged->convertFrom0to1(ranged->getDefaultValue()), nullptr);
            state.addChild(effectState, -1, nullptr);
        }
    }
    parameters.replaceState(state);
    stopTimer();
    stopRenderPreview();
    offlineRenderer.restoreFile(restoredRender);
    // Never keep playing the previous preset's source if a restored file is
    // missing or still loading. Retain the saved reference for the next save.
    ++loadGeneration;
    {
        const juce::ScopedLock lock(clipMutex);
        clip.reset();
        clipName.clear();
        sourcePath = savedPath;
        loopSelection = savedSelection;
        renderOptions = savedRenderOptions;
        renderFolder = restoredFolder;
        captureFolder = restoredCaptureFolder;
        lastRenderPath = restoredRender.getFullPathName();
        renderMessage.clear();
        renderPreviewClip.reset();
        renderPreviewFile = juce::File{};
        renderPreviewCursor = 0.0;
        resetPreview.store(true);
    }
    if (savedPath == ":demo:")
        loadDemoWithSelection(savedSelection);
    else if (savedPath.isNotEmpty())
        loadFileWithSelection(juce::File(savedPath), savedSelection);
    else
    {
        ++loadGeneration;
        const juce::ScopedLock lock(clipMutex);
        clip.reset();
        clipName.clear();
        sourcePath.clear();
        loopSelection = {0.0, 1.0};
        statusText = "Load audio, drop a file, or use an ARA host.";
    }
}

juce::AudioProcessorEditor* Mode3AudioProcessor::createEditor()
{
    return new Mode3AudioProcessorEditor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new Mode3AudioProcessor();
}
