#include "ARAIntegration.h"
#include "ARAParameterBridge.h"

#if JucePlugin_Enable_ARA

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <utility>

namespace
{
// A starter deliberately bounds full-source caching. A production version could
// stream pages instead. This limit is per source, shared by all its regions.
constexpr std::uint64_t maximumSourceBytes = 256ull * 1024ull * 1024ull;
constexpr int maximumArchiveModifications = 8192;
constexpr int maximumParameterCount = 64;
constexpr juce::int64 maximumArchiveBytes = 64 * 1024 * 1024;

// Use a flat, length-bounded encoding of the parameter ValueTree. Generic
// ValueTree binary decoding trusts recursive child counts; this archive only
// needs PARAM nodes containing an id and a raw numeric value.
bool writeBoundedString(juce::OutputStream& stream, const juce::String& value, int maximumLength)
{
    const auto length = value.getNumBytesAsUTF8();
    return length > 0 && length <= static_cast<size_t>(maximumLength)
        && stream.writeInt(static_cast<int>(length)) && stream.write(value.toRawUTF8(), length);
}

bool readBoundedString(juce::InputStream& stream, juce::String& value, int maximumLength)
{
    if (stream.getTotalLength() - stream.getPosition() < 4)
        return false;
    const auto length = stream.readInt();
    if (length <= 0 || length > maximumLength || length > stream.getTotalLength() - stream.getPosition())
        return false;
    juce::MemoryBlock data(static_cast<size_t>(length));
    if (stream.read(data.getData(), length) != length)
        return false;
    const auto* bytes = static_cast<const char*>(data.getData());
    if (! juce::CharPointer_UTF8::isValidString(bytes, length)
        || std::find(bytes, bytes + length, '\0') != bytes + length)
        return false;
    value = juce::String::fromUTF8(bytes, length);
    return true;
}

class Mode3AudioModification final : public juce::ARAAudioModification
{
public:
    Mode3AudioModification(juce::ARAAudioSource* source, ARA::ARAAudioModificationHostRef hostRef,
                           const juce::ARAAudioModification* clone, Mode3DocumentController& owner)
        : ARAAudioModification(source, hostRef, clone), document(owner)
    {
        if (clone != nullptr)
            settings = static_cast<const Mode3AudioModification*>(clone)->settings;
    }

    Mode3DocumentController& document;
    // Access only while the document lock is held. The render callback reads
    // through this pointer without creating or destroying shared owners.
    std::shared_ptr<const Mode3ARAParameterState> settings;
};

class CacheReader final : public juce::ARAAudioSourceReader
{
public:
    CacheReader(juce::ARAAudioSource* source, bool createdDuringEnable)
        : ARAAudioSourceReader(source), skipInitialEnable(createdDuringEnable) {}

    void didEnableAudioSourceSamplesAccess(juce::ARAAudioSource* source, bool enable) override
    {
        // The base constructor already created its host reader when the source
        // was enabled. JUCE notifies model listeners after the specialization,
        // so avoid recreating that same reader while its job starts reading.
        if (enable && std::exchange(skipInitialEnable, false))
            return;
        ARAAudioSourceReader::didEnableAudioSourceSamplesAccess(source, enable);
    }
private:
    bool skipInitialEnable = false;
};

struct SourceCache final : juce::ThreadPoolJob
{
    enum class Status { loading, ready, unsupported, tooLarge, readFailed };

    SourceCache(juce::ARAAudioSource* source, std::uint64_t generationIn, bool createdDuringEnable)
        : ThreadPoolJob("Mode 3 ARA source"),
          reader(std::make_unique<CacheReader>(source, createdDuringEnable)), generation(generationIn) {}

    JobStatus runJob() override
    {
        // reader is constructed/destroyed on the ARA control thread. Retirement
        // joins this job before touching it, including when access is revoked.
        try
        {
            if (reader->numChannels < 1 || reader->numChannels > 2
                || reader->lengthInSamples <= 0 || reader->sampleRate <= 0.0)
                status.store(Status::unsupported, std::memory_order_release);
            else if (static_cast<std::uint64_t>(reader->lengthInSamples)
                     > maximumSourceBytes / (sizeof(float) * reader->numChannels))
                status.store(Status::tooLarge, std::memory_order_release);
            else
            {
                auto result = std::make_shared<mode3::Clip>();
                result->sampleRate = reader->sampleRate;
                result->channels.resize(reader->numChannels);
                for (auto& channel : result->channels)
                    channel.resize(static_cast<std::size_t>(reader->lengthInSamples));

                bool success = true;
                for (juce::int64 start = 0; start < reader->lengthInSamples;)
                {
                    if (shouldExit()) { success = false; break; }
                    const auto count = static_cast<int>(std::min<juce::int64>(16384,
                                                       reader->lengthInSamples - start));
                    float* targets[2] {};
                    for (std::size_t c = 0; c < result->channels.size(); ++c)
                        targets[c] = result->channels[c].data() + start;
                    // JUCE's reader uses a try-lock while an enable notification
                    // swaps its host reader. A brief control-thread transition
                    // must not turn the entire cached source into a permanent
                    // failure. Only this background worker sleeps/retries.
                    bool didRead = false;
                    for (int attempt = 0; attempt < 50 && ! shouldExit(); ++attempt)
                    {
                        if (reader->read(targets, static_cast<int>(result->channels.size()), start, count))
                        {
                            didRead = true;
                            break;
                        }
                        if (! reader->isValid())
                            break;
                        juce::Thread::sleep(2);
                    }
                    if (! didRead)
                    {
                        success = false;
                        break;
                    }
                    start += count;
                }

                if (success && ! shouldExit())
                {
                    clipOwner = std::move(result);
                    // The owner is written once, before publishing, and is only
                    // retired on the control thread under the document lock.
                    published.store(clipOwner.get(), std::memory_order_release);
                    status.store(Status::ready, std::memory_order_release);
                }
                else
                    status.store(Status::readFailed, std::memory_order_release);
            }
        }
        catch (...)
        {
            status.store(Status::readFailed, std::memory_order_release);
        }
        finished.signal();
        return jobHasFinished;
    }

    std::unique_ptr<juce::ARAAudioSourceReader> reader;
    const std::uint64_t generation;
    std::shared_ptr<const mode3::Clip> clipOwner;
    std::atomic<const mode3::Clip*> published { nullptr };
    std::atomic<Status> status { Status::loading };
    juce::WaitableEvent finished { true };
};

// Offline bounces may wait for the control thread or prepared PCM; the realtime
// callback never waits for either. The worker never acquires this lock.
struct RenderReadLock
{
    RenderReadLock(juce::ReadWriteLock& lockIn, bool realtime) : lock(lockIn)
    {
        if (realtime)
            locked = lock.tryEnterRead();
        else
        {
            lock.enterRead();
            locked = true;
        }
    }
    ~RenderReadLock() { if (locked) lock.exitRead(); }
    juce::ReadWriteLock& lock;
    bool locked = false;
};
}

std::shared_ptr<const Mode3ARAParameterState> Mode3ARAParameterState::fromValueTree(const juce::ValueTree& tree)
{
    if (! tree.hasType("Mode3State") || tree.getNumChildren() > maximumParameterCount)
        return {};

    auto state = std::make_shared<Mode3ARAParameterState>();
    state->parameters = juce::ValueTree("Mode3State");
    const auto read = [&](const juce::String& id, float fallback, float minimum, float maximum,
                          bool whole = false)
    {
        const auto node = tree.getChildWithProperty("id", id);
        const auto raw = node.getProperty("value", fallback);
        auto value = (raw.isInt() || raw.isInt64() || raw.isDouble() || raw.isBool())
            ? static_cast<float>(raw) : fallback;
        value = std::isfinite(value) ? juce::jlimit(minimum, maximum, value) : fallback;
        if (whole)
            value = std::round(value);
        juce::ValueTree parameter("PARAM");
        parameter.setProperty("id", id, nullptr);
        parameter.setProperty("value", value, nullptr);
        state->parameters.addChild(parameter, -1, nullptr);
        return value;
    };
    constexpr std::array<float, 3> pitches { 0.0f, -12.0f, 7.0f };
    constexpr std::array<float, 3> pans { -0.55f, 0.0f, 0.55f };
    constexpr std::array<int, 5> divisions { 2, 4, 8, 16, 32 };
    const auto readScramble = [&](const juce::String& prefix, bool linked, float seed)
    {
        const auto id = [&](const char* local, const char* global)
        {
            return prefix + (linked ? global : local);
        };
        mode3::ScrambleSettings settings;
        settings.enabled = read(id("scrambleOn", "link"), 0.0f, 0.0f, 1.0f, true) >= 0.5f;
        settings.mix = read(id("scrambleMix", "mix"), 1.0f, 0.0f, 1.0f);
        settings.slices = divisions[static_cast<size_t>(read(id("scrambleSlices", "slices"), 2.0f, 0.0f, 4.0f, true))];
        settings.evolve = read(id("scrambleEvolve", "evolve"), 0.0f, 0.0f, 1.0f, true) >= 0.5f;
        settings.seed = static_cast<std::uint32_t>(read(id("scrambleSeed", "seed"), seed, 0.0f, 65535.0f, true));
        return settings;
    };
    for (size_t i = 0; i < state->voices.size(); ++i)
    {
        const auto prefix = "v" + juce::String(static_cast<int>(i) + 1) + ".";
        auto& voice = state->voices[i];
        const auto pitch = read(prefix + "pitch", pitches[i], -24.0f, 24.0f);
        const auto semitone = read(prefix + "semitone", 0.0f, 0.0f, 1.0f, true) >= 0.5f;
        voice.speed = mode3::pitchRatioForSemitone(mode3::effectivePitchSemitones(pitch, semitone));
        voice.reverse = read(prefix + "reverse", 0.0f, 0.0f, 1.0f, true) >= 0.5f;
        const auto gain = read(prefix + "gain", -12.0f, -60.0f, 0.0f);
        const auto mute = read(prefix + "mute", 0.0f, 0.0f, 1.0f, true) >= 0.5f;
        voice.gain = mute ? 0.0f : juce::Decibels::decibelsToGain(gain, -60.0f);
        voice.pan = read(prefix + "pan", pans[i], -1.0f, 1.0f);
        voice.scramble = readScramble(prefix, false, static_cast<float>(1001 + i * 997));
        voice.filter = {read(prefix + "filterOn", 0.0f, 0.0f, 1.0f, true) >= 0.5f,
                        read(prefix + "filterTone", 0.0f, -1.0f, 1.0f),
                        read(prefix + "filterResonance", 0.15f, 0.0f, 1.0f),
                        read(prefix + "filterDrive", 0.0f, 0.0f, 1.0f)};
    }
    state->globalScramble = readScramble("scramble.", true, 4242.0f);
    state->master = juce::Decibels::decibelsToGain(read("master", -3.0f, -24.0f, 0.0f));
    state->fadeMs = read("fade", 5.0f, 0.0f, 20.0f);
    return state;
}

class Mode3DocumentController final : public juce::ARADocumentControllerSpecialisation,
                                      private juce::AsyncUpdater
{
public:
    using ARADocumentControllerSpecialisation::ARADocumentControllerSpecialisation;
    ~Mode3DocumentController() override
    {
        cancelPendingUpdate();
        clearCaches();
    }

    juce::ReadWriteLock modelLock;

    SourceCache* findCache(juce::ARAAudioSource* source) const
    {
        const auto found = caches.find(source);
        return found == caches.end() ? nullptr : found->second.get();
    }

private:
    juce::ARAAudioModification* doCreateAudioModification(juce::ARAAudioSource* source,
            ARA::ARAAudioModificationHostRef hostRef,
            const juce::ARAAudioModification* clone) override
    {
        return new Mode3AudioModification(source, hostRef, clone, *this);
    }

    juce::ARAPlaybackRenderer* doCreatePlaybackRenderer() override
    {
        return new Mode3PlaybackRenderer(getDocumentController(), *this);
    }

    // Store raw parameter values on persistent audio modifications. Playback
    // renderer AU instances are transient and may never have an editor/APVTS
    // restore. Host-owned source PCM is still rebuilt from the host on load.
    bool doStoreObjectsToStream(juce::ARAOutputStream& stream,
                               const juce::ARAStoreObjectsFilter* filter) override
    {
        flushMode3ARAParameterChanges(getDocumentController());
        if (filter == nullptr)
            return false;
        const juce::ScopedReadLock lock(modelLock);
        const auto& modifications = filter->getAudioModificationsToStore<Mode3AudioModification>();
        if (modifications.size() > maximumArchiveModifications
            || ! stream.writeInt(2) || ! stream.writeInt(static_cast<int>(modifications.size())))
            return false;
        for (const auto* modification : modifications)
        {
            if (! writeBoundedString(stream, modification->getPersistentID(), 4096))
                return false;
            const auto& settings = modification->settings;
            const auto count = settings != nullptr ? settings->parameters.getNumChildren() : 0;
            if (count > maximumParameterCount || ! stream.writeInt(count))
                return false;
            for (int i = 0; i < count; ++i)
            {
                const auto parameter = settings->parameters.getChild(i);
                if (! writeBoundedString(stream, parameter.getProperty("id").toString(), 64)
                    || ! stream.writeDouble(static_cast<double>(parameter.getProperty("value"))))
                    return false;
            }
            if (stream.getPosition() > maximumArchiveBytes)
                return false;
        }
        return true;
    }

    bool doRestoreObjectsFromStream(juce::ARAInputStream& stream,
                                   const juce::ARARestoreObjectsFilter* filter) override
    {
        if (stream.getTotalLength() < 4 || stream.getTotalLength() > maximumArchiveBytes)
            return false;
        const auto version = stream.readInt();
        if (version == 1)
            return ! stream.failed(); // Older documents stored only this marker.
        if (version != 2 || filter == nullptr || stream.getTotalLength() - stream.getPosition() < 4)
            return false;
        const auto count = stream.readInt();
        if (count < 0 || count > maximumArchiveModifications)
            return false;

        std::vector<std::pair<Mode3AudioModification*, std::shared_ptr<const Mode3ARAParameterState>>> restored;
        std::set<juce::String> modificationIDs;
        for (int i = 0; i < count; ++i)
        {
            juce::String persistentID;
            if (! readBoundedString(stream, persistentID, 4096)
                || ! modificationIDs.insert(persistentID).second
                || stream.getTotalLength() - stream.getPosition() < 4)
                return false;
            const auto parameterCount = stream.readInt();
            if (parameterCount < 0 || parameterCount > maximumParameterCount)
                return false;
            juce::ValueTree values("Mode3State");
            std::set<juce::String> parameterIDs;
            for (int p = 0; p < parameterCount; ++p)
            {
                juce::String id;
                if (! readBoundedString(stream, id, 64) || ! parameterIDs.insert(id).second
                    || stream.getTotalLength() - stream.getPosition() < 8)
                    return false;
                const auto value = stream.readDouble();
                if (! std::isfinite(value))
                    return false;
                juce::ValueTree parameter("PARAM");
                parameter.setProperty("id", id, nullptr);
                parameter.setProperty("value", value, nullptr);
                values.addChild(parameter, -1, nullptr);
            }
            auto* modification = filter->getAudioModificationToRestoreStateWithID<Mode3AudioModification>(
                persistentID.toRawUTF8());
            if (modification != nullptr)
                restored.emplace_back(modification, parameterCount == 0 ? nullptr
                    : Mode3ARAParameterState::fromValueTree(values));
        }
        if (stream.failed() || stream.getPosition() != stream.getTotalLength())
            return false;

        // Apply only after the complete archive has validated, so a truncated
        // record cannot leave half of a document updated.
        const juce::ScopedWriteLock lock(modelLock);
        for (auto& entry : restored)
            setMode3ARAParameters(*entry.first, std::move(entry.second), false);
        return true;
    }

    void willBeginEditing(juce::ARADocument*) override { modelLock.enterWrite(); }
    void didEndEditing(juce::ARADocument*) override
    {
        rebuildPending();
        modelLock.exitWrite();
    }

    void didAddAudioSourceToDocument(juce::ARADocument*, juce::ARAAudioSource* source) override
    {
        schedule(source);
    }

    void willUpdateAudioSourceProperties(juce::ARAAudioSource* source,
                                        juce::ARAAudioSource::PropertiesPtr properties) override
    {
        if (source->getSampleCount() != properties->sampleCount
            || source->getSampleRate() != properties->sampleRate
            || source->getChannelCount() != properties->channelCount)
            retire(source);
    }

    void didUpdateAudioSourceProperties(juce::ARAAudioSource* source) override
    {
        schedule(source);
    }

    void doUpdateAudioSourceContent(juce::ARAAudioSource* source,
                                   juce::ARAContentUpdateScopes flags) override
    {
        if (flags.affectSamples())
        {
            retire(source);
            // Defer creation until all listeners have received this update;
            // otherwise the notification would invalidate the new reader too.
            schedule(source);
        }
    }

    void willEnableAudioSourceSamplesAccess(juce::ARAAudioSource* source, bool enable) override
    {
        if (! enable)
            retire(source);
    }

    void didEnableAudioSourceSamplesAccess(juce::ARAAudioSource* source, bool enable) override
    {
        if (enable)
        {
            schedule(source);
            // This callback can arrive outside an editing transaction. Publish
            // the job now so a subsequent immediate offline bounce can wait for
            // it without relying on a message-loop tick.
            rebuildPending(source);
        }
    }

    void willDeactivateAudioSourceForUndoHistory(juce::ARAAudioSource* source, bool deactivate) override
    {
        if (deactivate)
            retire(source);
    }

    void didDeactivateAudioSourceForUndoHistory(juce::ARAAudioSource* source, bool deactivate) override
    {
        if (! deactivate)
            schedule(source);
    }

    void willDestroyAudioSource(juce::ARAAudioSource* source) override
    {
        retire(source);
    }

    void willDestroyDocument(juce::ARADocument*) override
    {
        cancelPendingUpdate();
        clearCaches();
    }

    void schedule(juce::ARAAudioSource* source)
    {
        const juce::ScopedWriteLock lock(modelLock);
        pending.insert(source);
        triggerAsyncUpdate();
    }

    void retire(juce::ARAAudioSource* source)
    {
        const juce::ScopedWriteLock lock(modelLock);
        pending.erase(source);
        const auto found = caches.find(source);
        if (found != caches.end())
        {
            // ARA callbacks are not realtime; wait until the last host read has
            // finished before allowing sample-access revocation/destruction.
            loader.removeJob(found->second.get(), true, -1);
            caches.erase(found);
        }
    }

    void clearCaches()
    {
        const juce::ScopedWriteLock lock(modelLock);
        pending.clear();
        loader.removeAllJobs(true, -1);
        caches.clear();
    }

    void rebuildPending(juce::ARAAudioSource* enablingSource = nullptr)
    {
        const juce::ScopedWriteLock lock(modelLock);
        for (auto* source : pending)
        {
            if (! source->isSampleAccessEnabled() || source->isDeactivatedForUndoHistory()
                || caches.count(source) != 0)
                continue;
            auto cache = std::make_unique<SourceCache>(source, ++cacheGeneration, source == enablingSource);
            auto* job = cache.get();
            caches.emplace(source, std::move(cache));
            loader.addJob(job, false);
        }
        pending.clear();
    }

    void handleAsyncUpdate() override { rebuildPending(); }

    juce::ThreadPool loader { 1 };
    std::uint64_t cacheGeneration = 0;
    std::map<juce::ARAAudioSource*, std::unique_ptr<SourceCache>> caches;
    std::set<juce::ARAAudioSource*> pending;
};

std::shared_ptr<const Mode3ARAParameterState> getMode3ARAParameters(juce::ARAAudioModification& modification)
{
    auto& model = static_cast<Mode3AudioModification&>(modification);
    const juce::ScopedReadLock lock(model.document.modelLock);
    return model.settings;
}

void setMode3ARAParameters(juce::ARAAudioModification& modification,
                          std::shared_ptr<const Mode3ARAParameterState> settings, bool notifyHost)
{
    auto& model = static_cast<Mode3AudioModification&>(modification);
    const juce::ScopedWriteLock lock(model.document.modelLock);
    if (model.settings == settings
        || (model.settings != nullptr && settings != nullptr
            && model.settings->parameters.isEquivalentTo(settings->parameters)))
        return;
    model.settings = std::move(settings);
    // Hosts may cache rendered ARA audio. Invalidating both the modification
    // and its playback regions tells them to rerender and save these edits.
    const auto scope = juce::ARAContentUpdateScopes::samplesAreAffected();
    model.notifyContentChanged(scope, notifyHost);
    for (auto* region : model.getPlaybackRegions<juce::ARAPlaybackRegion>())
        region->notifyContentChanged(scope, notifyHost);
}

std::shared_ptr<const mode3::Clip> getMode3ARADisplayClip(juce::ARAAudioModification& modification)
{
    auto& model = static_cast<Mode3AudioModification&>(modification);
    const juce::ScopedReadLock lock(model.document.modelLock);
    if (auto* cache = model.document.findCache(model.getAudioSource<juce::ARAAudioSource>()))
        if (cache->published.load(std::memory_order_acquire) != nullptr)
            return cache->clipOwner;
    return {};
}

struct Mode3PlaybackRenderer::RegionState
{
    explicit RegionState(juce::ARAPlaybackRegion* regionIn) : region(regionIn) {}
    juce::ARAPlaybackRegion* region;
    mode3::LoopEngine engine;
    const mode3::Clip* lastClip = nullptr;
    std::uint64_t lastGeneration = 0;
    juce::int64 expectedSample = std::numeric_limits<juce::int64>::min();
    double lastStart = -1.0, lastDuration = -1.0, lastPlaybackStart = -1.0;
};

Mode3PlaybackRenderer::Mode3PlaybackRenderer(ARA::PlugIn::DocumentController* dc,
                                           Mode3DocumentController& documentIn)
    : ARAPlaybackRenderer(dc), document(documentIn) {}

Mode3PlaybackRenderer::~Mode3PlaybackRenderer() = default;

void Mode3PlaybackRenderer::didAddPlaybackRegion(ARA::PlugIn::PlaybackRegion* region) noexcept
{
    ARAPlaybackRenderer::didAddPlaybackRegion(region);
    const juce::ScopedWriteLock lock(document.modelLock);
    auto state = std::make_unique<RegionState>(static_cast<juce::ARAPlaybackRegion*>(region));
    state->engine.prepare(sampleRate);
    regions.push_back(std::move(state));
}

void Mode3PlaybackRenderer::willRemovePlaybackRegion(ARA::PlugIn::PlaybackRegion* region) noexcept
{
    ARAPlaybackRenderer::willRemovePlaybackRegion(region);
    const juce::ScopedWriteLock lock(document.modelLock);
    regions.erase(std::remove_if(regions.begin(), regions.end(),
                    [region](const auto& entry) { return entry->region == region; }), regions.end());
    displaySource.store(nullptr, std::memory_order_relaxed);
}

void Mode3PlaybackRenderer::prepareToPlay(double rate, int maximumBlock, int channels,
                                        juce::AudioProcessor::ProcessingPrecision precision,
                                        AlwaysNonRealtime nonRealtime)
{
    ARAPlaybackRenderer::prepareToPlay(rate, maximumBlock, channels, precision, nonRealtime);
    const juce::ScopedWriteLock lock(document.modelLock);
    sampleRate = rate > 0.0 ? rate : 44100.0;
    for (auto& state : regions)
    {
        // A model update may have retired the previous cache between playback
        // sessions. Detach the non-owning pointer before prepare() seeks it.
        state->engine.setClip(nullptr);
        state->engine.prepare(sampleRate);
        state->lastClip = nullptr;
        state->lastGeneration = 0;
        state->expectedSample = std::numeric_limits<juce::int64>::min();
    }
}

void Mode3PlaybackRenderer::releaseResources()
{
    ARAPlaybackRenderer::releaseResources();
    reset();
}

void Mode3PlaybackRenderer::reset()
{
    ARAPlaybackRenderer::reset();
    const juce::ScopedWriteLock lock(document.modelLock);
    for (auto& state : regions)
        state->expectedSample = std::numeric_limits<juce::int64>::min();
    for (auto& position : positions)
        position.store(0.0, std::memory_order_relaxed);
}

void Mode3PlaybackRenderer::setParameters(const mode3::VoiceSettings& settings,
                                        float masterGain, float edgeFadeMs,
                                        const mode3::ScrambleSettings& scramble) noexcept
{
    parameters = settings;
    master = masterGain;
    fadeMs = edgeFadeMs;
    globalScramble = scramble;
}

bool Mode3PlaybackRenderer::processBlock(juce::AudioBuffer<float>& buffer,
                                       juce::AudioProcessor::Realtime realtime,
                                       const juce::AudioPlayHead::PositionInfo& info) noexcept
{
    buffer.clear();
    const bool isRealtime = realtime == juce::AudioProcessor::Realtime::yes;
    const RenderReadLock lock(document.modelLock, isRealtime);
    if (! lock.locked)
        return true;

    if (! info.getIsPlaying())
    {
        for (auto& state : regions)
            state->expectedSample = std::numeric_limits<juce::int64>::min();
        return true;
    }

    const auto blockStart = info.getTimeInSamples().orFallback(
        static_cast<juce::int64>(std::llround(info.getTimeInSeconds().orFallback(0.0) * sampleRate)));
    const auto blockRange = juce::Range<juce::int64>::withStartAndLength(blockStart, buffer.getNumSamples());
    bool haveDisplay = false;

    for (auto& state : regions)
    {
        auto* region = state->region;
        const auto renderRange = blockRange.getIntersectionWith(
            region->getSampleRange(sampleRate, juce::ARAPlaybackRegion::IncludeHeadAndTail::no));
        if (renderRange.isEmpty())
            continue;

        auto* source = region->getAudioModification()->getAudioSource();
        auto* cache = document.findCache(source);
        if (cache == nullptr)
            continue;
        if (! isRealtime && cache->status.load(std::memory_order_acquire) == SourceCache::Status::loading)
            cache->finished.wait(-1);
        const auto* clip = cache->published.load(std::memory_order_acquire);
        if (clip == nullptr)
            continue;

        const auto start = region->getStartInAudioModificationTime();
        const auto duration = region->getDurationInAudioModificationTime();
        const auto playbackStart = region->getStartInPlaybackTime();
        state->engine.setClip(clip, start, duration);
        const auto* settings = region->getAudioModification<Mode3AudioModification>()->settings.get();
        if (settings != nullptr)
        {
            state->engine.setParameters(settings->voices, settings->master, settings->fadeMs);
            state->engine.setGlobalScramble(settings->globalScramble);
        }
        else
        {
            // Legacy and playback-only hosts can still drive their local AU
            // parameters until an editor publishes persistent ARA state.
            state->engine.setParameters(parameters, master, fadeMs);
            state->engine.setGlobalScramble(globalScramble);
        }
        if (state->lastClip != clip || state->lastGeneration != cache->generation
            || state->lastStart != start || state->lastDuration != duration
            || state->lastPlaybackStart != playbackStart || state->expectedSample != renderRange.getStart())
            state->engine.seek(static_cast<double>(renderRange.getStart()) - playbackStart * sampleRate);

        const auto offset = static_cast<int>(renderRange.getStart() - blockStart);
        const auto count = static_cast<int>(renderRange.getLength());
        float* targets[2] {};
        const int channels = std::min(2, buffer.getNumChannels());
        for (int channel = 0; channel < channels; ++channel)
            targets[channel] = buffer.getWritePointer(channel, offset);
        state->engine.process(targets, channels, count, true);
        state->lastClip = clip;
        state->lastGeneration = cache->generation;
        state->lastStart = start;
        state->lastDuration = duration;
        state->lastPlaybackStart = playbackStart;
        state->expectedSample = renderRange.getEnd();

        if (! haveDisplay)
        {
            const auto phase = state->engine.getNormalisedPositions();
            const auto totalSeconds = static_cast<double>(clip->channels.front().size()) / clip->sampleRate;
            const auto boundedStart = juce::jlimit(0.0, totalSeconds, start);
            const auto boundedDuration = juce::jlimit(0.0, totalSeconds - boundedStart, duration);
            for (std::size_t i = 0; i < positions.size(); ++i)
                positions[i].store((boundedStart + phase[i] * boundedDuration) / totalSeconds,
                                   std::memory_order_relaxed);
            displaySource.store(source, std::memory_order_relaxed);
            haveDisplay = true;
        }
    }
    return true;
}

std::array<double, 3> Mode3PlaybackRenderer::getNormalisedPositions() const noexcept
{
    return { positions[0].load(std::memory_order_relaxed),
             positions[1].load(std::memory_order_relaxed),
             positions[2].load(std::memory_order_relaxed) };
}

std::shared_ptr<const mode3::Clip> Mode3PlaybackRenderer::getDisplayClip() const
{
    const juce::ScopedReadLock lock(document.modelLock);
    if (auto* cache = document.findCache(displaySource.load(std::memory_order_relaxed)))
        if (cache->published.load(std::memory_order_acquire) != nullptr)
            return cache->clipOwner;
    for (const auto& state : regions)
        if (auto* cache = document.findCache(state->region->getAudioModification()->getAudioSource()))
            if (cache->published.load(std::memory_order_acquire) != nullptr)
                return cache->clipOwner;
    return {};
}

juce::String Mode3PlaybackRenderer::getStatusText() const
{
    const juce::ScopedReadLock lock(document.modelLock);
    if (regions.empty())
        return "ARA connected. Press Play in the host to supply regions.";
    for (const auto& state : regions)
    {
        auto* cache = document.findCache(state->region->getAudioModification()->getAudioSource());
        if (cache == nullptr)
            return "ARA is waiting for host sample access.";
        switch (cache->status.load(std::memory_order_acquire))
        {
            case SourceCache::Status::loading: return "Loading ARA audio in the background...";
            case SourceCache::Status::tooLarge: return "ARA source exceeds 256 MiB. Consolidate a shorter region first.";
            case SourceCache::Status::unsupported: return "ARA requires a non-empty mono or stereo audio source.";
            case SourceCache::Status::readFailed: return "The host could not supply this ARA source. Reload the region.";
            case SourceCache::Status::ready: break;
        }
    }
    return "ARA connected. Playback follows the host; the waveform shows the full source.";
}

const ARA::ARAFactory* JUCE_CALLTYPE createARAFactory()
{
    return juce::ARADocumentControllerSpecialisation::createARAFactory<Mode3DocumentController>();
}

#endif
