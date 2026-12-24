#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "PluginProcessor.h"
#include "ARAIntegration.h"
#include "TestPlatform.h"
#include <ARA_Library/Dispatch/ARAHostDispatch.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

const ARA::ARAFactory* JUCE_CALLTYPE createARAFactory();

namespace
{
constexpr double outputRate = 48000.0;
constexpr double sourceRate = 24000.0;
constexpr int blockSize = 128;
int checks = 0;

void require(bool condition, const std::string& message)
{
    ++checks;
    if (!condition)
    {
        std::cerr << "FAIL: " << message << std::endl;
        std::exit(1);
    }
}

void expectNear(double actual, double expected, const std::string& message, double tolerance = 1.0e-5)
{
    require(std::isfinite(actual) && std::abs(actual - expected) <= tolerance,
            message + " (actual " + std::to_string(actual) + ", expected "
            + std::to_string(expected) + ")");
}

void ARA_CALL onARAAssertion(ARA::ARAAssertCategory, const void*, const char* diagnosis)
{
    std::cerr << "ARA validation failed: " << (diagnosis != nullptr ? diagnosis : "unknown") << std::endl;
    // Avoid abort's macOS crash-reporting UI in an automated test process.
    std::_Exit(2);
}

struct SourcePCM
{
    std::array<std::vector<float>, 2> channels;
    SourcePCM()
    {
        for (auto& channel : channels)
            channel.resize(48000);
        for (std::size_t sample = 0; sample < channels[0].size(); ++sample)
        {
            channels[0][sample] = static_cast<float>(0.1 + static_cast<double>(sample) / 100000.0);
            channels[1][sample] = -0.5f * channels[0][sample];
        }
    }
};

class AudioHost final : public ARA::Host::AudioAccessControllerInterface
{
public:
    struct Reader { SourcePCM* pcm; bool doublePrecision; };

    ARA::ARAAudioReaderHostRef createAudioReaderForSource(ARA::ARAAudioSourceHostRef source,
                                                        bool use64BitSamples) noexcept override
    {
        ++readersCreated;
        ++liveReaders;
        return reinterpret_cast<ARA::ARAAudioReaderHostRef>(
            new Reader { reinterpret_cast<SourcePCM*>(source), use64BitSamples });
    }

    bool readAudioSamples(ARA::ARAAudioReaderHostRef readerRef, ARA::ARASamplePosition start,
                          ARA::ARASampleCount count, void* const buffers[]) noexcept override
    {
        auto& reader = *reinterpret_cast<Reader*>(readerRef);
        ++readCalls;
        if (start < 0 || count < 0
            || start + count > static_cast<ARA::ARASampleCount>(reader.pcm->channels[0].size()))
        {
            invalidRead.store(true);
            return false;
        }
        for (std::size_t channel = 0; channel < reader.pcm->channels.size(); ++channel)
        {
            const auto* input = reader.pcm->channels[channel].data() + start;
            if (reader.doublePrecision)
                std::copy_n(input, static_cast<std::size_t>(count), static_cast<double*>(buffers[channel]));
            else
                std::copy_n(input, static_cast<std::size_t>(count), static_cast<float*>(buffers[channel]));
        }
        return true;
    }

    void destroyAudioReader(ARA::ARAAudioReaderHostRef readerRef) noexcept override
    {
        delete reinterpret_cast<Reader*>(readerRef);
        --liveReaders;
    }

    std::atomic<int> readCalls { 0 }, readersCreated { 0 }, liveReaders { 0 };
    std::atomic<bool> invalidRead { false };
};

class ArchiveHost final : public ARA::Host::ArchivingControllerInterface
{
public:
    ARA::ARASize getArchiveSize(ARA::ARAArchiveReaderHostRef) noexcept override { return bytes.size(); }
    bool readBytesFromArchive(ARA::ARAArchiveReaderHostRef, ARA::ARASize position,
                              ARA::ARASize length, ARA::ARAByte buffer[]) noexcept override
    {
        if (position > bytes.size() || length > bytes.size() - position)
            return false;
        std::copy_n(bytes.data() + position, length, buffer);
        return true;
    }
    bool writeBytesToArchive(ARA::ARAArchiveWriterHostRef, ARA::ARASize position,
                             ARA::ARASize length, const ARA::ARAByte buffer[]) noexcept override
    {
        if (position + length > bytes.size())
            bytes.resize(position + length);
        std::copy_n(buffer, length, bytes.data() + position);
        return true;
    }
    void notifyDocumentArchivingProgress(float) noexcept override {}
    void notifyDocumentUnarchivingProgress(float) noexcept override {}
    ARA::ARAPersistentID getDocumentArchiveID(ARA::ARAArchiveReaderHostRef) noexcept override
    {
        return archiveID;
    }

    const char* archiveID = nullptr;
    std::vector<ARA::ARAByte> bytes;
};

class ModelUpdateHost final : public ARA::Host::ModelUpdateControllerInterface
{
public:
    void notifyAudioSourceAnalysisProgress(ARA::ARAAudioSourceHostRef,
                                           ARA::ARAAnalysisProgressState, float) noexcept override {}
    void notifyAudioSourceContentChanged(ARA::ARAAudioSourceHostRef,
                                         const ARA::ARAContentTimeRange*, ARA::ContentUpdateScopes) noexcept override {}
    void notifyAudioModificationContentChanged(ARA::ARAAudioModificationHostRef,
                                               const ARA::ARAContentTimeRange*, ARA::ContentUpdateScopes) noexcept override {}
    void notifyPlaybackRegionContentChanged(ARA::ARAPlaybackRegionHostRef region,
                                            const ARA::ARAContentTimeRange*, ARA::ContentUpdateScopes scopes) noexcept override
    {
        if (scopes.affectSamples())
            changedRegions.push_back(region);
        receivedDuringRender = receivedDuringRender || rendering;
        receivedOffMessageThread = receivedOffMessageThread
            || !juce::MessageManager::getInstance()->isThisTheMessageThread();
    }
    void notifyDocumentDataChanged() noexcept override {}

    std::vector<ARA::ARAPlaybackRegionHostRef> changedRegions;
    bool rendering = false, receivedDuringRender = false, receivedOffMessageThread = false;
};

class FakePlayHead final : public juce::AudioPlayHead
{
public:
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo info;
        info.setTimeInSamples(sample);
        info.setTimeInSeconds(static_cast<double>(sample) / outputRate);
        info.setIsPlaying(playing);
        return info;
    }
    juce::int64 sample = 48000;
    bool playing = true;
};

void setParameter(Mode3AudioProcessor& processor, const juce::String& id, float value)
{
    auto* parameter = processor.parameters.getParameter(id);
    require(parameter != nullptr, "test parameter exists");
    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
}

void render(Mode3AudioProcessor& processor, FakePlayHead& playhead,
            juce::AudioBuffer<float>& buffer, juce::int64 start)
{
    playhead.sample = start;
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
        std::fill_n(buffer.getWritePointer(channel), buffer.getNumSamples(), 0.9f);
    juce::MidiBuffer midi;
    processor.processBlock(buffer, midi);
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
        for (int sample = 0; sample < buffer.getNumSamples(); ++sample)
            require(std::isfinite(buffer.getSample(channel, sample)), "ARA output stays finite");
}

double rampAt(double sourceFrame) { return 0.1 + sourceFrame / 100000.0; }

void checkEffects(Mode3AudioProcessor& processor, FakePlayHead& playhead,
                  juce::AudioBuffer<float>& output, ARA::Host::DocumentController& document,
                  ARA::ARAPlaybackRegionRef region,
                  const ARA::ARAPlaybackRegionProperties& originalRegion)
{
    const auto savedParameters = processor.parameters.copyState();
    const auto maximumDifference = [](const juce::AudioBuffer<float>& a,
                                      const juce::AudioBuffer<float>& b)
    {
        double difference = 0.0;
        for (int channel = 0; channel < a.getNumChannels(); ++channel)
            for (int sample = 0; sample < a.getNumSamples(); ++sample)
                difference = std::max(difference,
                    std::abs(static_cast<double>(a.getSample(channel, sample)) - b.getSample(channel, sample)));
        return difference;
    };
    const auto compareAudio = [&](const juce::AudioBuffer<float>& reference, const char* message)
    {
        expectNear(maximumDifference(output, reference), 0.0, message, 1.0e-7);
    };
    for (int voice = 1; voice < 3; ++voice)
    {
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "gain"), 0.0f);
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "mute"), 1.0f);
    }
    render(processor, playhead, output, 50000);
    const juce::AudioBuffer<float> dry(output);
    setParameter(processor, "v1.scrambleOn", 1.0f);
    setParameter(processor, "v1.scrambleMix", 1.0f);
    setParameter(processor, "v1.scrambleSlices", 2.0f); // Eight divisions.
    setParameter(processor, "v1.scrambleSeed", 17.0f);
    render(processor, playhead, output, 50000);
    require(maximumDifference(output, dry) > 0.005,
            "local Scrambler changes actual ARA audio from the trimmed region");

    // The trimmed loop is 24,000 output samples at 1x, hence its eight-part
    // clock ticks every 3,000 samples even when this head plays at half speed.
    // Subtract the within-step travel from the visible whole-source position:
    // what remains must be one of the trimmed loop's 1,500-source-frame slices.
    setParameter(processor, "v1.pitch", -12.0f);
    render(processor, playhead, output, 48000 + 3000 + 377);
    const auto checkTrimmedGrid = [&](double startSeconds, double durationSeconds)
    {
        const auto position = processor.getPlayheadPositions()[0];
        const auto sourceFrame = position * static_cast<double>(48000);
        const auto slice = (sourceFrame - startSeconds * sourceRate - (377 + blockSize) * 0.25)
                         / (durationSeconds * sourceRate / 8.0);
        expectNear(slice, std::round(slice),
             "ARA Scrambler uses the trimmed loop's neutral clock, independent of pitch", 1.0e-6);
        require(sourceFrame >= startSeconds * sourceRate
                && sourceFrame < (startSeconds + durationSeconds) * sourceRate,
                "scrambled ARA playhead remains inside the source trim");
    };
    checkTrimmedGrid(0.25, 0.5);

    setParameter(processor, "v1.pitch", 0.0f);
    setParameter(processor, "v2.scrambleOn", 1.0f);
    setParameter(processor, "v2.scrambleSlices", 1.0f);
    setParameter(processor, "v2.scrambleSeed", 101.0f);
    setParameter(processor, "v3.scrambleOn", 1.0f);
    setParameter(processor, "v3.scrambleSlices", 3.0f);
    setParameter(processor, "v3.scrambleSeed", 202.0f);
    render(processor, playhead, output, 50000);
    const juce::AudioBuffer<float> localAudio(output);
    const auto localPositions = processor.getPlayheadPositions();
    setParameter(processor, "scramble.link", 1.0f);
    setParameter(processor, "scramble.mix", 1.0f);
    setParameter(processor, "scramble.slices", 2.0f);
    setParameter(processor, "scramble.seed", 4242.0f);
    render(processor, playhead, output, 50000);
    const auto linkedPositions = processor.getPlayheadPositions();
    expectNear(linkedPositions[1], linkedPositions[0], "linked muted second ARA head shares the destination");
    expectNear(linkedPositions[2], linkedPositions[0], "linked muted third ARA head shares the destination");
    render(processor, playhead, output, 50128);
    const auto continuedPositions = processor.getPlayheadPositions();
    for (std::size_t voice = 0; voice < continuedPositions.size(); ++voice)
        expectNear(continuedPositions[voice] - linkedPositions[voice], 64.0 / 48000.0,
             "linked ARA heads continue advancing while muted", 1.0e-9);
    expectNear(processor.parameters.getRawParameterValue("v2.scrambleSeed")->load(), 101.0,
         "linking preserves the second head's saved local pattern");
    expectNear(processor.parameters.getRawParameterValue("v3.scrambleSlices")->load(), 3.0,
         "linking preserves the third head's saved local divisions");
    setParameter(processor, "scramble.link", 0.0f);
    render(processor, playhead, output, 50000);
    compareAudio(localAudio, "unlinking restores local ARA Scrambler audio");
    const auto restoredPositions = processor.getPlayheadPositions();
    for (std::size_t voice = 0; voice < restoredPositions.size(); ++voice)
        expectNear(restoredPositions[voice], localPositions[voice],
             "unlinking restores each ARA head's independent pattern", 1.0e-9);

    for (int voice = 0; voice < 3; ++voice)
        setParameter(processor, Mode3AudioProcessor::voiceID(voice, "scrambleOn"), 0.0f);
    render(processor, playhead, output, 50200);
    const juce::AudioBuffer<float> filterDry(output);
    setParameter(processor, "v1.filterOn", 1.0f);
    setParameter(processor, "v1.filterTone", 0.85f);
    setParameter(processor, "v1.filterResonance", 0.5f);
    setParameter(processor, "v1.filterDrive", 0.4f);
    render(processor, playhead, output, 50200);
    require(maximumDifference(output, filterDry) > 0.02,
            "per-head filter changes actual ARA audio");
    setParameter(processor, "v1.filterOn", 0.0f);
    setParameter(processor, "v2.filterOn", 1.0f);
    setParameter(processor, "v2.filterTone", -0.9f);
    setParameter(processor, "v2.filterResonance", 1.0f);
    setParameter(processor, "v2.filterDrive", 1.0f);
    render(processor, playhead, output, 50200);
    compareAudio(filterDry, "a muted ARA head's filter cannot colour another head");

    setParameter(processor, "v1.scrambleOn", 1.0f);
    setParameter(processor, "v1.filterOn", 1.0f);
    setParameter(processor, "v1.filterTone", -0.75f);
    setParameter(processor, "v1.filterResonance", 0.45f);
    setParameter(processor, "v1.filterDrive", 0.25f);
    render(processor, playhead, output, 50200);
    const juce::AudioBuffer<float> combinedReference(output);
    render(processor, playhead, output, 64000);
    render(processor, playhead, output, 50200);
    compareAudio(combinedReference, "ARA seeks reset filter history and reconstruct Scrambler deterministically");

    auto changedRegion = originalRegion;
    changedRegion.startInModificationTime = 0.875;
    changedRegion.durationInModificationTime = 0.25;
    changedRegion.startInPlaybackTime = 1.1; // Deliberately not aligned to the new grid.
    changedRegion.durationInPlaybackTime = 0.25;
    document.beginEditing();
    document.updatePlaybackRegionProperties(region, &changedRegion);
    document.endEditing();
    setParameter(processor, "v1.pitch", -12.0f);
    setParameter(processor, "v1.filterOn", 0.0f);
    render(processor, playhead, output, 52800 + 1500 + 377);
    checkTrimmedGrid(0.875, 0.25);
    require(output.getSample(0, 0) >= rampAt(21000.0)
            && output.getSample(0, 0) < rampAt(27000.0),
            "ARA trim edits move scrambled audio into the new source range");

    document.beginEditing();
    document.updatePlaybackRegionProperties(region, &originalRegion);
    document.endEditing();
    processor.parameters.replaceState(savedParameters);
    // Re-establish the exact state expected by the following contiguous mute test.
    render(processor, playhead, output, 48000);
    expectNear(output.getSample(0, 0), rampAt(6000.0), "ARA effect checks restore dry parameters and original trim");
}

void checkSplitInstanceParameters(const ARA::ARAFactory* factory)
{
    AudioHost audioHost;
    ArchiveHost archiveHost;
    ModelUpdateHost modelUpdates;
    archiveHost.archiveID = factory->documentArchiveID;
    SourcePCM pcm;
    ARA::Host::DocumentControllerHostInstance host(&audioHost, &archiveHost, nullptr, &modelUpdates);
    ARA::ARADocumentProperties documentProperties {};
    documentProperties.structSize = sizeof(documentProperties);
    documentProperties.name = "Separate editor and playback instances";
    const auto* instance = factory->createDocumentControllerWithDocument(&host, &documentProperties);
    require(instance != nullptr, "split-instance document creates");
    ARA::Host::DocumentController document(instance);

    int contextTag = 1;
    std::array<int, 2> sequenceTags{{2, 3}}, modificationTags{{4, 5}}, regionTags{{6, 7}};
    std::array<ARA::ARARegionSequenceRef, 2> sequences {};
    std::array<ARA::ARAAudioModificationRef, 2> modifications {};
    std::array<ARA::ARAPlaybackRegionRef, 2> regions {};
    document.beginEditing();
    ARA::ARAMusicalContextProperties contextProperties {};
    contextProperties.structSize = sizeof(contextProperties);
    contextProperties.name = "Split-instance timeline";
    const auto context = document.createMusicalContext(
        reinterpret_cast<ARA::ARAMusicalContextHostRef>(&contextTag), &contextProperties);
    ARA::ARAAudioSourceProperties sourceProperties {};
    sourceProperties.structSize = sizeof(sourceProperties);
    sourceProperties.name = "Shared source with independent modifications";
    sourceProperties.persistentID = "split-instance-source";
    sourceProperties.sampleCount = static_cast<ARA::ARASampleCount>(pcm.channels[0].size());
    sourceProperties.sampleRate = sourceRate;
    sourceProperties.channelCount = 2;
    sourceProperties.channelArrangementDataType = ARA::kARAChannelArrangementUndefined;
    const auto source = document.createAudioSource(
        reinterpret_cast<ARA::ARAAudioSourceHostRef>(&pcm), &sourceProperties);
    for (std::size_t track = 0; track < sequences.size(); ++track)
    {
        ARA::ARARegionSequenceProperties sequenceProperties {};
        sequenceProperties.structSize = sizeof(sequenceProperties);
        sequenceProperties.name = track == 0 ? "First track" : "Second track";
        sequenceProperties.musicalContextRef = context;
        sequences[track] = document.createRegionSequence(
            reinterpret_cast<ARA::ARARegionSequenceHostRef>(&sequenceTags[track]), &sequenceProperties);
        ARA::ARAAudioModificationProperties modificationProperties {};
        modificationProperties.structSize = sizeof(modificationProperties);
        modificationProperties.name = sequenceProperties.name;
        modificationProperties.persistentID = track == 0 ? "first-track-modification" : "second-track-modification";
        modifications[track] = document.createAudioModification(source,
            reinterpret_cast<ARA::ARAAudioModificationHostRef>(&modificationTags[track]), &modificationProperties);
        ARA::ARAPlaybackRegionProperties regionProperties {};
        regionProperties.structSize = sizeof(regionProperties);
        regionProperties.transformationFlags = ARA::kARAPlaybackTransformationNoChanges;
        regionProperties.startInModificationTime = 0.25;
        regionProperties.durationInModificationTime = 0.5;
        regionProperties.startInPlaybackTime = 1.0;
        regionProperties.durationInPlaybackTime = 0.5;
        regionProperties.regionSequenceRef = sequences[track];
        regionProperties.name = sequenceProperties.name;
        regions[track] = document.createPlaybackRegion(modifications[track],
            reinterpret_cast<ARA::ARAPlaybackRegionHostRef>(&regionTags[track]), &regionProperties);
        require(sequences[track] != nullptr && modifications[track] != nullptr && regions[track] != nullptr,
                "split-instance track model creates");
    }
    document.endEditing();

    constexpr auto knownRoles = ARA::kARAPlaybackRendererRole | ARA::kARAEditorRendererRole | ARA::kARAEditorViewRole;
    std::array<std::unique_ptr<Mode3AudioProcessor>, 2> editors, players;
    std::array<FakePlayHead, 2> playheads;
    const auto makeProcessor = [&](ARA::ARAPlugInInstanceRoleFlags assignedRoles, FakePlayHead& playhead)
    {
        juce::AudioProcessor::setTypeOfNextNewPlugin(mode3::test::hostedWrapper);
        auto result = std::make_unique<Mode3AudioProcessor>();
        require(result->bindToARA(instance->documentControllerRef, knownRoles, assignedRoles) != nullptr,
                "split-instance processor binds with requested roles");
        result->setPlayHead(&playhead);
        result->setPlayConfigDetails(2, 2, outputRate, blockSize);
        result->setNonRealtime(true);
        return result;
    };
    for (std::size_t track = 0; track < editors.size(); ++track)
    {
        editors[track] = makeProcessor(ARA::kARAEditorRendererRole | ARA::kARAEditorViewRole, playheads[track]);
        editors[track]->getEditorRenderer()->addRegionSequence(sequences[track]);
        editors[track]->prepareToPlay(outputRate, blockSize);
        players[track] = makeProcessor(ARA::kARAPlaybackRendererRole, playheads[track]);
        players[track]->getPlaybackRenderer()->addPlaybackRegion(regions[track]);
        players[track]->prepareToPlay(outputRate, blockSize);
    }
    document.enableAudioSourceSamplesAccess(source, true);
    const auto flushControlChanges = [&]
    {
        // The plugin disables JUCE modal loops, so pump the native control loop
        // directly without changing the production build's compile definitions.
#if JUCE_MAC
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.03, false);
#elif JUCE_LINUX
        juce::Thread::sleep(30);
        juce::Timer::callPendingTimersSynchronously();
#elif JUCE_WINDOWS
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 30.0;
        do
        {
            MSG message{};
            while (::PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
            {
                ::TranslateMessage(&message);
                ::DispatchMessageW(&message);
            }
            juce::Thread::sleep(1);
        } while (juce::Time::getMillisecondCounterHiRes() < deadline);
#endif
        document.notifyModelUpdates();
    };
    juce::AudioBuffer<float> output(2, blockSize), otherOutput(2, blockSize);
    const auto renderTrack = [&](std::size_t track, juce::AudioBuffer<float>& target, juce::int64 start)
    {
        modelUpdates.rendering = true;
        render(*players[track], playheads[track], target, start);
        modelUpdates.rendering = false;
    };
    flushControlChanges();
    renderTrack(0, output, 48000);
    renderTrack(1, otherOutput, 48000);
    require(output.getMagnitude(0, blockSize) > 0.01f, "split-instance playback starts audibly");
    const juce::AudioBuffer<float> otherBaseline(otherOutput);
    for (auto& player : players)
        player->setNonRealtime(false); // PCM is now ready; exercise live rendering.

    modelUpdates.changedRegions.clear();
    for (int voice = 0; voice < 3; ++voice)
        setParameter(*editors[0], Mode3AudioProcessor::voiceID(voice, "mute"), 1.0f);
    flushControlChanges();
    for (int block = 1; block <= 4; ++block)
        renderTrack(0, output, 48000 + block * blockSize);
    expectNear(output.getMagnitude(0, blockSize), 0.0,
         "editor-instance mutes silence its separate live playback instance", 1.0e-7);
    expectNear(players[0]->parameters.getRawParameterValue("v1.mute")->load(), 0.0,
         "transient playback APVTS can retain defaults while rendering edited ARA content");
    const auto firstRegionHostRef = reinterpret_cast<ARA::ARAPlaybackRegionHostRef>(&regionTags[0]);
    const auto secondRegionHostRef = reinterpret_cast<ARA::ARAPlaybackRegionHostRef>(&regionTags[1]);
    require(std::find(modelUpdates.changedRegions.begin(), modelUpdates.changedRegions.end(), firstRegionHostRef)
                != modelUpdates.changedRegions.end(),
            "editor changes invalidate cached rendered audio for the affected region");
    require(std::find(modelUpdates.changedRegions.begin(), modelUpdates.changedRegions.end(), secondRegionHostRef)
                == modelUpdates.changedRegions.end(),
            "editing one track does not invalidate an independent modification on another track");
    renderTrack(1, otherOutput, 48000);
    for (int channel = 0; channel < otherOutput.getNumChannels(); ++channel)
        for (int sample = 0; sample < blockSize; ++sample)
            expectNear(otherOutput.getSample(channel, sample), otherBaseline.getSample(channel, sample),
                 "separate track keeps its original audible settings", 1.0e-7);

    setParameter(*editors[0], "v1.mute", 0.0f);
    setParameter(*editors[0], "v1.pitch", 0.0f);
    setParameter(*editors[0], "v1.gain", 0.0f);
    setParameter(*editors[0], "v1.pan", 0.0f);
    setParameter(*editors[0], "master", 0.0f);
    setParameter(*editors[0], "fade", 0.0f);
    flushControlChanges();
    for (int block = 5; block <= 8; ++block)
        renderTrack(0, output, 48000 + block * blockSize);
    require(output.getMagnitude(0, blockSize) > 0.1f,
            "editor-instance unmute resumes separate live playback");
    setParameter(*editors[0], "v1.pitch", 12.0f);
    flushControlChanges();
    for (int block = 9; block <= 12; ++block)
        renderTrack(0, output, 48000 + block * blockSize);
    expectNear(output.getSample(0, blockSize - 1) - output.getSample(0, 0),
         static_cast<double>(blockSize - 1) / 100000.0,
         "editor pitch change doubles the live playback slope without restarting transport", 1.0e-7);

    setParameter(*editors[0], "v1.filterOn", 1.0f);
    setParameter(*editors[0], "v1.filterTone", 0.85f);
    flushControlChanges();
    for (int block = 13; block <= 28; ++block)
        renderTrack(0, output, 48000 + block * blockSize);
    require(output.getMagnitude(0, blockSize) < 0.01f,
            "editor filter change audibly removes low-frequency content during live playback");

    // Hosts may replace transient render instances without copying any AU state.
    players[0]->releaseResources();
    players[0]->getPlaybackRenderer()->removePlaybackRegion(regions[0]);
    players[0]->setPlayHead(nullptr);
    players[0].reset();
    players[0] = makeProcessor(ARA::kARAPlaybackRendererRole, playheads[0]);
    players[0]->getPlaybackRenderer()->addPlaybackRegion(regions[0]);
    players[0]->prepareToPlay(outputRate, blockSize);
    for (int block = 29; block <= 44; ++block)
        renderTrack(0, output, 48000 + block * blockSize);
    require(output.getMagnitude(0, blockSize) < 0.01f,
            "new transient playback instance retains the edited ARA filter state");

    setParameter(*editors[0], "v1.filterOn", 0.0f);
    flushControlChanges();
    renderTrack(0, output, 50000);
    require(output.getMagnitude(0, blockSize) > 0.1f, "archive fixture starts with audible dry playback");

    // Host automation can arrive off the control thread. Save immediately,
    // with no control-loop tick, so the archive must flush the pending change.
    std::thread automation([&] { setParameter(*editors[0], "v1.mute", 1.0f); });
    automation.join();
    archiveHost.bytes.clear();
    require(document.storeObjectsToArchive(
                reinterpret_cast<ARA::ARAArchiveWriterHostRef>(&archiveHost), nullptr),
            "ARA archive stores an immediate editor change before the timer fires");
    renderTrack(0, output, 51000);
    expectNear(output.getMagnitude(0, blockSize), 0.0,
         "saving flushes the final control change into audible ARA state", 1.0e-7);
    setParameter(*editors[0], "v1.mute", 0.0f);
    flushControlChanges();
    renderTrack(0, output, 50000);
    require(output.getMagnitude(0, blockSize) > 0.1f, "archive restore test changes the current sound first");
    document.beginEditing();
    const auto restored = document.restoreObjectsFromArchive(
        reinterpret_cast<ARA::ARAArchiveReaderHostRef>(&archiveHost), nullptr);
    document.endEditing();
    require(restored, "ARA archive restores edited modification state");
    renderTrack(0, output, 51000);
    expectNear(output.getMagnitude(0, blockSize), 0.0,
         "ARA archive roundtrip restores the saved mute without AU parameter restoration", 1.0e-7);
    flushControlChanges();
    expectNear(editors[0]->parameters.getRawParameterValue("v1.mute")->load(), 1.0,
         "existing editor adopts the restored ARA sound");

    int cloneSequenceTag = 8, cloneModificationTag = 9, cloneRegionTag = 10;
    document.beginEditing();
    ARA::ARARegionSequenceProperties cloneSequenceProperties {};
    cloneSequenceProperties.structSize = sizeof(cloneSequenceProperties);
    cloneSequenceProperties.name = "Independent cloned track";
    cloneSequenceProperties.musicalContextRef = context;
    const auto cloneSequence = document.createRegionSequence(
        reinterpret_cast<ARA::ARARegionSequenceHostRef>(&cloneSequenceTag), &cloneSequenceProperties);
    ARA::ARAAudioModificationProperties cloneProperties {};
    cloneProperties.structSize = sizeof(cloneProperties);
    cloneProperties.name = "Clone of edited modification";
    cloneProperties.persistentID = "cloned-track-modification";
    const auto clone = document.cloneAudioModification(modifications[0],
        reinterpret_cast<ARA::ARAAudioModificationHostRef>(&cloneModificationTag), &cloneProperties);
    ARA::ARAPlaybackRegionProperties cloneRegionProperties {};
    cloneRegionProperties.structSize = sizeof(cloneRegionProperties);
    cloneRegionProperties.transformationFlags = ARA::kARAPlaybackTransformationNoChanges;
    cloneRegionProperties.startInModificationTime = 0.25;
    cloneRegionProperties.durationInModificationTime = 0.5;
    cloneRegionProperties.startInPlaybackTime = 1.0;
    cloneRegionProperties.durationInPlaybackTime = 0.5;
    cloneRegionProperties.regionSequenceRef = cloneSequence;
    const auto cloneRegion = document.createPlaybackRegion(clone,
        reinterpret_cast<ARA::ARAPlaybackRegionHostRef>(&cloneRegionTag), &cloneRegionProperties);
    document.endEditing();
    auto clonePlayer = makeProcessor(ARA::kARAPlaybackRendererRole, playheads[0]);
    clonePlayer->getPlaybackRenderer()->addPlaybackRegion(cloneRegion);
    clonePlayer->prepareToPlay(outputRate, blockSize);
    render(*clonePlayer, playheads[0], output, 50000);
    expectNear(output.getMagnitude(0, blockSize), 0.0, "cloned modification inherits edited mute state", 1.0e-7);
    setParameter(*editors[0], "v1.mute", 0.0f);
    flushControlChanges();
    renderTrack(0, output, 50000);
    require(output.getMagnitude(0, blockSize) > 0.1f, "original modification can change after cloning");
    render(*clonePlayer, playheads[0], output, 50000);
    expectNear(output.getMagnitude(0, blockSize), 0.0,
         "editing original modification leaves its independent clone unchanged", 1.0e-7);
    clonePlayer->releaseResources();
    clonePlayer->getPlaybackRenderer()->removePlaybackRegion(cloneRegion);
    clonePlayer->setPlayHead(nullptr);
    clonePlayer.reset();

    // A host may restore the persistent AU preset before binding it to ARA.
    // Seed a fresh modification from that preset instead of playback defaults.
    int presetModificationTag = 11, presetRegionTag = 12;
    document.beginEditing();
    auto presetProperties = cloneProperties;
    presetProperties.persistentID = "prebind-preset-modification";
    const auto presetModification = document.createAudioModification(source,
        reinterpret_cast<ARA::ARAAudioModificationHostRef>(&presetModificationTag), &presetProperties);
    const auto presetRegion = document.createPlaybackRegion(presetModification,
        reinterpret_cast<ARA::ARAPlaybackRegionHostRef>(&presetRegionTag), &cloneRegionProperties);
    document.endEditing();
    juce::AudioProcessor::setTypeOfNextNewPlugin(mode3::test::hostedWrapper);
    auto presetEditor = std::make_unique<Mode3AudioProcessor>();
    for (int voice = 0; voice < 3; ++voice)
        setParameter(*presetEditor, Mode3AudioProcessor::voiceID(voice, "mute"), 1.0f);
    juce::MemoryBlock savedPreset;
    presetEditor->getStateInformation(savedPreset);
    for (int voice = 0; voice < 3; ++voice)
        setParameter(*presetEditor, Mode3AudioProcessor::voiceID(voice, "mute"), 0.0f);
    presetEditor->setStateInformation(savedPreset.getData(), static_cast<int>(savedPreset.getSize()));
    require(presetEditor->bindToARA(instance->documentControllerRef, knownRoles,
                ARA::kARAEditorRendererRole | ARA::kARAEditorViewRole) != nullptr,
            "editor binds after its AU preset has already been restored");
    presetEditor->getEditorRenderer()->addPlaybackRegion(presetRegion);
    flushControlChanges();
    auto presetPlayer = makeProcessor(ARA::kARAPlaybackRendererRole, playheads[0]);
    presetPlayer->getPlaybackRenderer()->addPlaybackRegion(presetRegion);
    presetPlayer->prepareToPlay(outputRate, blockSize);
    render(*presetPlayer, playheads[0], output, 50000);
    expectNear(output.getMagnitude(0, blockSize), 0.0,
         "pre-bind AU preset seeds a fresh ARA modification for separate playback", 1.0e-7);
    presetPlayer->releaseResources();
    presetPlayer->getPlaybackRenderer()->removePlaybackRegion(presetRegion);
    presetPlayer->setPlayHead(nullptr);
    presetPlayer.reset();
    presetEditor->getEditorRenderer()->removePlaybackRegion(presetRegion);
    presetEditor.reset();
    document.beginEditing();
    document.destroyPlaybackRegion(presetRegion);
    document.destroyAudioModification(presetModification);
    document.destroyPlaybackRegion(cloneRegion);
    document.destroyAudioModification(clone);
    document.destroyRegionSequence(cloneSequence);
    document.endEditing();

    // A view-only instance has no renderer assignments. Its actual open editor
    // must use the host selection, including when reopened on another track.
    setParameter(*editors[0], "v1.mute", 1.0f);
    flushControlChanges();
    auto viewOnly = makeProcessor(ARA::kARAEditorViewRole, playheads[0]);
    std::unique_ptr<juce::AudioProcessorEditor> viewEditor(viewOnly->createEditor());
    const auto selectTrack = [&](std::size_t track)
    {
        ARA::ARAViewSelection selection {};
        selection.structSize = sizeof(selection);
        selection.playbackRegionRefsCount = 1;
        selection.playbackRegionRefs = &regions[track];
        viewOnly->getEditorView()->notifySelection(&selection);
    };
    selectTrack(0);
    flushControlChanges();
    expectNear(viewOnly->parameters.getRawParameterValue("v1.pitch")->load(), 12.0,
         "view-only editor adopts the selected modification's existing pitch");
    expectNear(viewOnly->parameters.getRawParameterValue("v1.mute")->load(), 1.0,
         "view-only editor adopts the selected modification's existing mute");
    selectTrack(1);
    flushControlChanges();
    expectNear(viewOnly->parameters.getRawParameterValue("v1.pitch")->load(), 0.0,
         "selecting an untouched modification displays its default pitch");
    expectNear(viewOnly->parameters.getRawParameterValue("v1.gain")->load(), -12.0,
         "selecting an untouched modification does not retain another track's gain");
    setParameter(*viewOnly, "v1.gain", -6.0f);
    flushControlChanges();
    renderTrack(1, otherOutput, 50000);
    require(otherOutput.getMagnitude(0, blockSize) > 0.01f,
            "view-only selection edits reach their separate playback processor");
    renderTrack(0, output, 50000);
    expectNear(output.getMagnitude(0, blockSize), 0.0,
         "view-only edit of the second track leaves the first track muted", 1.0e-7);

    selectTrack(0);
    flushControlChanges();
    setParameter(*viewOnly, "v1.mute", 0.0f);
    viewEditor.reset(); // No timer tick: closing must preserve the final edit.
    renderTrack(0, output, 51000);
    require(output.getMagnitude(0, blockSize) > 0.1f,
            "closing a view-only editor immediately preserves its final control change");
    viewEditor.reset(viewOnly->createEditor());
    selectTrack(1);
    flushControlChanges();
    expectNear(viewOnly->parameters.getRawParameterValue("v1.gain")->load(), -6.0,
         "reopening a view-only editor adopts the newly selected track's saved settings");
    expectNear(viewOnly->parameters.getRawParameterValue("v1.pitch")->load(), 0.0,
         "reopened view does not leak the previous track's pitch to the new selection");
    viewEditor.reset();
    viewOnly->setPlayHead(nullptr);
    viewOnly.reset();

    require(!modelUpdates.receivedDuringRender && !modelUpdates.receivedOffMessageThread,
            "ARA content notifications stay on the control thread outside audio callbacks");

    for (std::size_t track = 0; track < editors.size(); ++track)
    {
        editors[track]->releaseResources();
        editors[track]->getEditorRenderer()->removeRegionSequence(sequences[track]);
        editors[track]->setPlayHead(nullptr);
        editors[track].reset();
        players[track]->releaseResources();
        players[track]->getPlaybackRenderer()->removePlaybackRegion(regions[track]);
        players[track]->setPlayHead(nullptr);
        players[track].reset();
    }
    document.enableAudioSourceSamplesAccess(source, false);
    document.beginEditing();
    for (std::size_t track = 0; track < regions.size(); ++track)
    {
        document.destroyPlaybackRegion(regions[track]);
        document.destroyAudioModification(modifications[track]);
        document.destroyRegionSequence(sequences[track]);
    }
    document.destroyAudioSource(source);
    document.destroyMusicalContext(context);
    document.endEditing();
    document.destroyDocumentController();
    require(audioHost.liveReaders.load() == 0, "split-instance fixture releases all host readers");
}
}

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;
    ARA::ARAAssertFunction assertionFunction = &onARAAssertion;
    const auto* factory = createARAFactory();
    require(factory != nullptr, "ARA factory is available");
    require(factory->informationURL != nullptr && std::strlen(factory->informationURL) > 0,
            "ARA factory provides its mandatory information URL");
    ARA::ARAInterfaceConfiguration configuration {};
    configuration.structSize = sizeof(configuration);
    configuration.desiredApiGeneration = factory->highestSupportedApiGeneration;
    configuration.assertFunctionAddress = &assertionFunction;
    factory->initializeARAWithConfiguration(&configuration);

    AudioHost audioHost;
    ArchiveHost archiveHost;
    archiveHost.archiveID = factory->documentArchiveID;
    SourcePCM pcm;
    ARA::Host::DocumentControllerHostInstance host(&audioHost, &archiveHost);
    ARA::ARADocumentProperties documentProperties {};
    documentProperties.structSize = sizeof(documentProperties);
    documentProperties.name = "Mode3 integration test";
    const auto* instance = factory->createDocumentControllerWithDocument(&host, &documentProperties);
    require(instance != nullptr, "document controller creates");
    ARA::Host::DocumentController document(instance);

    int contextTag = 1, sequenceTag = 2, modificationTag = 3, regionTag = 4, overlapTag = 5;
    document.beginEditing();
    ARA::ARAMusicalContextProperties contextProperties {};
    contextProperties.structSize = sizeof(contextProperties);
    contextProperties.name = "Test timeline";
    const auto context = document.createMusicalContext(
        reinterpret_cast<ARA::ARAMusicalContextHostRef>(&contextTag), &contextProperties);
    ARA::ARARegionSequenceProperties sequenceProperties {};
    sequenceProperties.structSize = sizeof(sequenceProperties);
    sequenceProperties.name = "Test track";
    sequenceProperties.musicalContextRef = context;
    const auto sequence = document.createRegionSequence(
        reinterpret_cast<ARA::ARARegionSequenceHostRef>(&sequenceTag), &sequenceProperties);
    ARA::ARAAudioSourceProperties sourceProperties {};
    sourceProperties.structSize = sizeof(sourceProperties);
    sourceProperties.name = "Stereo ramp";
    sourceProperties.persistentID = "mode3-test-source";
    sourceProperties.sampleCount = static_cast<ARA::ARASampleCount>(pcm.channels[0].size());
    sourceProperties.sampleRate = sourceRate;
    sourceProperties.channelCount = 2;
    sourceProperties.channelArrangementDataType = ARA::kARAChannelArrangementUndefined;
    const auto source = document.createAudioSource(
        reinterpret_cast<ARA::ARAAudioSourceHostRef>(&pcm), &sourceProperties);
    ARA::ARAAudioModificationProperties modificationProperties {};
    modificationProperties.structSize = sizeof(modificationProperties);
    modificationProperties.name = "Original";
    modificationProperties.persistentID = "mode3-test-modification";
    const auto modification = document.createAudioModification(source,
        reinterpret_cast<ARA::ARAAudioModificationHostRef>(&modificationTag), &modificationProperties);
    ARA::ARAPlaybackRegionProperties regionProperties {};
    regionProperties.structSize = sizeof(regionProperties);
    regionProperties.transformationFlags = ARA::kARAPlaybackTransformationNoChanges;
    regionProperties.startInModificationTime = 0.25;
    regionProperties.durationInModificationTime = 0.5;
    regionProperties.startInPlaybackTime = 1.0;
    regionProperties.durationInPlaybackTime = 0.5;
    regionProperties.regionSequenceRef = sequence;
    regionProperties.name = "Trimmed region";
    const auto region = document.createPlaybackRegion(modification,
        reinterpret_cast<ARA::ARAPlaybackRegionHostRef>(&regionTag), &regionProperties);
    document.endEditing();
    require(context != nullptr && sequence != nullptr && source != nullptr
            && modification != nullptr && region != nullptr, "ARA model graph creates");

    juce::AudioProcessor::setTypeOfNextNewPlugin(mode3::test::hostedWrapper);
    auto processor = std::make_unique<Mode3AudioProcessor>();
    constexpr ARA::ARAPlugInInstanceRoleFlags roles = ARA::kARAPlaybackRendererRole
                                                   | ARA::kARAEditorRendererRole | ARA::kARAEditorViewRole;
    require(processor->bindToARA(instance->documentControllerRef, roles, ARA::kARAPlaybackRendererRole) != nullptr,
            "processor binds to ARA");
    auto* renderer = processor->getPlaybackRenderer<Mode3PlaybackRenderer>();
    require(renderer != nullptr, "actual Mode3 playback renderer creates");
    renderer->addPlaybackRegion(region);
    for (int voice = 0; voice < 3; ++voice)
    {
        setParameter(*processor, Mode3AudioProcessor::voiceID(voice, "pitch"), 0.0f);
        setParameter(*processor, Mode3AudioProcessor::voiceID(voice, "reverse"), 0.0f);
        setParameter(*processor, Mode3AudioProcessor::voiceID(voice, "gain"), voice == 0 ? 0.0f : -60.0f);
        setParameter(*processor, Mode3AudioProcessor::voiceID(voice, "pan"), 0.0f);
    }
    setParameter(*processor, "master", 0.0f);
    setParameter(*processor, "fade", 0.0f);
    FakePlayHead playhead;
    processor->setPlayHead(&playhead);
    processor->setPlayConfigDetails(2, 2, outputRate, blockSize);
    processor->setNonRealtime(true);
    processor->prepareToPlay(outputRate, blockSize);
    // Capture must remain unavailable for an ARA-bound instance even when its
    // audio configuration and realtime mode would otherwise permit recording.
    processor->setNonRealtime(false);
    require(!processor->canCapture(), "ARA-bound processor cannot offer input capture");
    require(!processor->startCapture(), "ARA-bound processor rejects input capture");
    require(!processor->getCaptureState().isActive(), "rejected ARA capture never arms a worker");
    processor->setNonRealtime(true);
    juce::AudioBuffer<float> output(2, blockSize);

    // Enable then render immediately, without any message-loop dispatch. This
    // tests source-reader lifecycle and the offline cache-completion handshake.
    document.enableAudioSourceSamplesAccess(source, true);
    render(*processor, playhead, output, 48000);
    require(audioHost.readCalls.load() > 0, "ARA reads host PCM");
    require(processor->isARAActive(), "processor reports active ARA mode");
    expectNear(output.getSample(0, 0), rampAt(6000.0), "region source trim is respected");
    expectNear(output.getSample(0, 1), rampAt(6000.5), "source/output sample-rate conversion interpolates");
    expectNear(output.getSample(1, 127), -0.5 * rampAt(6063.5), "stereo source image is preserved");

    require(!processor->canClearAudio(), "ARA host audio cannot be cleared from the processor");
    processor->clearAudio();
    render(*processor, playhead, output, 48000);
    expectNear(output.getSample(0, 0), rampAt(6000.0), "clear leaves host-owned ARA audio intact");

    setParameter(*processor, "v1.pitch", 7.125f);
    render(*processor, playhead, output, 48000);
    expectNear(output.getSample(0, 127), rampAt(6000.0 + 63.5 * std::exp2(7.125 / 12.0)),
         "ARA renders fractional pitch without quantisation", 1.0e-7);
    setParameter(*processor, "v1.semitone", 1.0f);
    render(*processor, playhead, output, 48000);
    expectNear(output.getSample(0, 127), rampAt(6000.0 + 63.5 * std::exp2(7.0 / 12.0)),
         "ARA applies semitone mode to effective playback pitch", 1.0e-7);
    setParameter(*processor, "v1.semitone", 0.0f);
    render(*processor, playhead, output, 48000);
    expectNear(output.getSample(0, 127), rampAt(6000.0 + 63.5 * std::exp2(7.125 / 12.0)),
         "ARA returns to fine tuning when semitone mode is disabled", 1.0e-7);
    setParameter(*processor, "v1.pitch", 0.0f);
    render(*processor, playhead, output, 48000);

    checkEffects(*processor, playhead, output, document, region, regionProperties);

    setParameter(*processor, "v1.mute", 1.0f);
    render(*processor, playhead, output, 48128);
    require(output.getSample(0, 0) > 0.0f && output.getSample(0, 0) < rampAt(6064.0),
            "ARA mute starts a smoothed fade");
    render(*processor, playhead, output, 48256);
    expectNear(output.getSample(0, blockSize - 1), 0.0, "ARA head mute reaches silence");
    expectNear(output.getSample(1, blockSize - 1), 0.0, "ARA mute silences both channels");
    setParameter(*processor, "v1.mute", 0.0f);
    render(*processor, playhead, output, 48384);
    render(*processor, playhead, output, 48512);
    expectNear(output.getSample(0, blockSize - 1), rampAt(6319.5),
         "ARA unmute resumes the continuing head at its preserved level");

    render(*processor, playhead, output, 47936);
    for (int sample = 0; sample < 64; ++sample)
        expectNear(output.getSample(0, sample), 0.0, "samples before region are silent");
    expectNear(output.getSample(0, 64), rampAt(6000.0), "partial block begins exactly at region start");
    render(*processor, playhead, output, 71936);
    expectNear(output.getSample(0, 63), 0.5 * (rampAt(17999.0) + rampAt(6000.0)),
         "final fractional sample interpolates across the loop seam");
    for (int sample = 64; sample < blockSize; ++sample)
        expectNear(output.getSample(0, sample), 0.0, "samples after region are silent");
    render(*processor, playhead, output, 10000);
    expectNear(output.getMagnitude(0, blockSize), 0.0, "entirely out-of-region blocks are silent");

    render(*processor, playhead, output, 50200);
    const juce::AudioBuffer<float> seekReference(output);
    render(*processor, playhead, output, 65000);
    render(*processor, playhead, output, 50200);
    for (int channel = 0; channel < 2; ++channel)
        for (int sample = 0; sample < blockSize; ++sample)
            expectNear(output.getSample(channel, sample), seekReference.getSample(channel, sample),
                 "ARA transport seek is deterministic", 1.0e-6);
    playhead.playing = false;
    render(*processor, playhead, output, 50200);
    expectNear(output.getMagnitude(0, blockSize), 0.0, "stopped ARA transport is silent");
    playhead.playing = true;

    document.beginEditing();
    auto overlapProperties = regionProperties;
    overlapProperties.startInModificationTime = 0.75;
    overlapProperties.startInPlaybackTime = 1.25;
    overlapProperties.name = "Overlapping region";
    const auto overlap = document.createPlaybackRegion(modification,
        reinterpret_cast<ARA::ARAPlaybackRegionHostRef>(&overlapTag), &overlapProperties);
    document.endEditing();
    renderer->addPlaybackRegion(overlap);
    render(*processor, playhead, output, 60100);
    expectNear(output.getSample(0, 0), rampAt(12050.0) + rampAt(18050.0), "overlapping regions sum");
    expectNear(output.getSample(1, 0), -0.5 * (rampAt(12050.0) + rampAt(18050.0)),
         "overlapping regions preserve stereo channels");

    // Remove all cached PCM while the renderer retains region objects, then
    // change preparation state. Old non-owning source pointers must be detached.
    document.enableAudioSourceSamplesAccess(source, false);
    require(audioHost.liveReaders.load() == 0, "sample access revocation destroys readers");
    processor->releaseResources();
    processor->prepareToPlay(outputRate, blockSize);
    render(*processor, playhead, output, 50200);
    expectNear(output.getMagnitude(0, blockSize), 0.0, "disabled source is silent after reprepare");
    document.enableAudioSourceSamplesAccess(source, true);
    render(*processor, playhead, output, 50200);
    expectNear(output.getSample(0, 0), rampAt(7100.0), "re-enabled source loads immediately for offline playback");

    // The first offline read has finished, so no worker is reading PCM here.
    // Change samples while keeping source identity and length, then notify ARA.
    const auto previousReaderCount = audioHost.readersCreated.load();
    document.beginEditing();
    std::fill(pcm.channels[0].begin(), pcm.channels[0].end(), 0.4f);
    std::fill(pcm.channels[1].begin(), pcm.channels[1].end(), -0.2f);
    document.updateAudioSourceContent(source, nullptr, ARA::ContentUpdateScopes::everythingIsAffected());
    document.endEditing();
    render(*processor, playhead, output, 50200);
    expectNear(output.getSample(0, 0), 0.4, "source content update replaces cached PCM");
    expectNear(output.getSample(1, 100), -0.2, "updated source preserves second channel");
    require(audioHost.readersCreated.load() > previousReaderCount, "content invalidation rebuilds the host reader");
    require(!audioHost.invalidRead.load(), "host reads stay within source boundaries");

    processor->releaseResources();
    renderer->removePlaybackRegion(overlap);
    renderer->removePlaybackRegion(region);
    processor->setPlayHead(nullptr);
    processor.reset();
    document.enableAudioSourceSamplesAccess(source, false);
    document.beginEditing();
    document.destroyPlaybackRegion(overlap);
    document.destroyPlaybackRegion(region);
    document.destroyAudioModification(modification);
    document.destroyAudioSource(source);
    document.destroyRegionSequence(sequence);
    document.destroyMusicalContext(context);
    document.endEditing();
    document.destroyDocumentController();
    require(audioHost.liveReaders.load() == 0, "all host readers are released at teardown");
    checkSplitInstanceParameters(factory);
    factory->uninitializeARA();
    std::cout << "ARA integration: " << checks << " checks passed" << std::endl;
    return 0;
}
