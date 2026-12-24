#include "AudioCapture.h"
#include "AudioFileWriter.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <stdexcept>

namespace mode3
{
namespace
{
using Phase = CaptureState::Phase;
enum class Finish { none, manual, transport, limit, discontinuity };

struct PartialCapture
{
    juce::File file;
    bool owned{false};
    ~PartialCapture() { if (owned) file.deleteFile(); }
};
}

struct AudioCapture::Impl
{
    struct Session
    {
        double sampleRate{};
        int channels{};
        size_t capacity{};
        juce::File folder;
        std::shared_ptr<Clip> audio;
        std::atomic<size_t> frames{0};
        std::atomic<bool> stop{false}, cancelled{false}, configurationChanged{false};
        std::atomic<Finish> finish{Finish::none};
        double expectedSample{}; // Audio callback only.
        bool timelineKnown{false};
    };

    explicit Impl(Limits limitsIn) : limits(limitsIn)
    {
        if (!std::isfinite(limits.maximumSeconds) || limits.maximumSeconds <= 0.0)
            limits.maximumSeconds = 300.0;
        limits.maximumSeconds = std::min(300.0, limits.maximumSeconds);
        limits.maximumBytes = std::clamp<size_t>(limits.maximumBytes, sizeof(float), 256 * 1024 * 1024);
    }
    ~Impl()
    {
        shuttingDown.store(true);
        cancel();
        wake.signal();
        worker.removeAllJobs(true, -1);
    }

    Limits limits;
    mutable juce::CriticalSection mutex;
    std::shared_ptr<Session> session;
    Result result;
    std::atomic<Phase> phase{Phase::idle};
    std::atomic<Session*> realtimeSession{nullptr};
    std::atomic<unsigned int> readers{0};
    std::atomic<bool> shuttingDown{false}, callbackCancelled{false};
    juce::WaitableEvent wake;
    juce::ThreadPool worker{1};

    bool cancelled(const std::shared_ptr<Session>& current) const noexcept
    {
        return shuttingDown.load() || callbackCancelled.load() || current->cancelled.load();
    }
    void requestStop(Session& current, Finish reason) noexcept
    {
        auto expected = Finish::none;
        current.finish.compare_exchange_strong(expected, reason);
        current.stop.store(true);
        phase.store(Phase::finalising);
    }
    void retire(Session* current)
    {
        auto* expected = current;
        realtimeSession.compare_exchange_strong(expected, nullptr);
        // Readers increment before loading the pointer. Once it is detached,
        // this wait covers every callback that could still touch its PCM.
        while (readers.load() != 0)
            juce::Thread::sleep(1);
    }
    void cancel()
    {
        const juce::ScopedLock lock(mutex);
        if (phase.load() == Phase::idle || session == nullptr) return;
        session->cancelled.store(true);
        phase.store(Phase::finalising);
        wake.signal();
    }
    void finishWithoutFile(const std::shared_ptr<Session>& current, juce::String message)
    {
        current->audio.reset(); // Retired first; never release capture PCM in a callback.
        const juce::ScopedLock lock(mutex);
        if (session != current) return;
        result.state.durationSeconds = static_cast<double>(current->frames.load()) / current->sampleRate;
        result.state.message = std::move(message);
        phase.store(Phase::idle);
    }
    void run(const std::shared_ptr<Session>& current)
    {
        try
        {
            if (!cancelled(current) && !current->stop.load())
            {
                current->audio = std::make_shared<Clip>();
                current->audio->sampleRate = current->sampleRate;
                current->audio->channels.resize(static_cast<size_t>(current->channels));
                for (auto& channel : current->audio->channels)
                {
                    if (cancelled(current) || current->stop.load()) break;
                    channel.resize(current->capacity);
                }
                const juce::ScopedLock lock(mutex);
                if (!cancelled(current) && !current->stop.load())
                {
                    realtimeSession.store(current.get());
                    phase.store(Phase::armed);
                }
            }
            while (!cancelled(current) && !current->stop.load())
                wake.wait(10);
            retire(current.get());
            if (cancelled(current))
            {
                finishWithoutFile(current, current->configurationChanged.load()
                    ? "Capture cancelled after an audio setup change. Previous source kept."
                    : "Capture cancelled. Previous source kept.");
                return;
            }
            const auto frames = current->frames.load();
            if (frames == 0)
            {
                finishWithoutFile(current, "No audio captured. Previous source kept.");
                return;
            }
            // The callback no longer accesses this source. Shrinking and writing
            // are worker operations, before the immutable source is published.
            for (auto& channel : current->audio->channels)
            {
                channel.resize(frames);
                channel.shrink_to_fit();
            }
            const auto directory = current->folder.createDirectory();
            if (directory.failed())
                throw std::runtime_error(("Could not create the capture folder: " + directory.getErrorMessage()).toStdString());
            if (cancelled(current))
            {
                finishWithoutFile(current, "Capture cancelled. Previous source kept.");
                return;
            }
            const auto basename = "Mode3-Capture-" + juce::Time::getCurrentTime().formatted("%Y%m%d-%H%M%S")
                                + "-" + juce::Uuid().toString();
            const auto completed = current->folder.getChildFile(basename + ".wav");
            PartialCapture partial{current->folder.getChildFile(basename + ".wav.part")};
            AudioFileHandle handle(partial.file);
            if (!handle.opened())
                throw std::runtime_error(("Could not create the captured WAV: " + handle.errorText()).toStdString());
            partial.owned = true;
            std::unique_ptr<juce::OutputStream> stream = std::make_unique<AudioFileOutputStream>(handle);
            juce::WavAudioFormat wav;
            auto options = juce::AudioFormatWriterOptions().withSampleRate(current->sampleRate)
                .withChannelLayout(current->channels == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo())
                .withBitsPerSample(32).withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);
            auto writer = wav.createWriterFor(stream, options);
            if (writer == nullptr || !handle.good())
                throw std::runtime_error("Could not initialise the captured WAV writer.");
            for (size_t offset = 0; offset < frames; offset += 4096)
            {
                if (cancelled(current))
                {
                    finishWithoutFile(current, "Capture cancelled. Previous source kept.");
                    return;
                }
                const auto count = static_cast<int>(std::min<size_t>(4096, frames - offset));
                const float* channels[]{current->audio->channels[0].data() + offset,
                    current->channels > 1 ? current->audio->channels[1].data() + offset : nullptr};
                if (!writer->writeFromFloatArrays(channels, current->channels, count))
                    throw std::runtime_error("Could not write the captured audio. Previous source kept.");
            }
            if (!writer->flush())
                throw std::runtime_error("Could not finish the captured WAV header.");
            writer.reset();
            handle.flush();
            handle.close();
            if (!handle.good())
                throw std::runtime_error(("Could not finish saving the captured WAV: " + handle.errorText()).toStdString());
            const juce::ScopedLock lock(mutex);
            if (cancelled(current))
            {
                finishWithoutFile(current, "Capture cancelled. Previous source kept.");
                return;
            }
            const auto published = publishAudioFile(partial.file, completed);
            if (published.failed())
                throw std::runtime_error(("Could not publish the captured WAV: " + published.getErrorMessage()).toStdString());
            partial.owned = false;
            result.audio = current->audio;
            current->audio.reset();
            result.state.file = completed;
            result.state.durationSeconds = static_cast<double>(frames) / current->sampleRate;
            const auto reason = current->finish.load();
            result.state.message = "Captured " + juce::String(result.state.durationSeconds, 2) + " s. "
                + (reason == Finish::discontinuity ? "Stopped at a transport jump; the previous passage was kept."
                   : reason == Finish::limit ? "Reached the capture limit."
                   : "Ready to select a shared loop.");
            phase.store(Phase::idle);
        }
        catch (const std::exception& error)
        {
            retire(current.get());
            finishWithoutFile(current, "Capture failed: " + juce::String(error.what()) + " Previous source kept.");
        }
        catch (...)
        {
            retire(current.get());
            finishWithoutFile(current, "Capture failed; memory or storage may be unavailable. Previous source kept.");
        }
    }
};

AudioCapture::AudioCapture() : AudioCapture(Limits{}) {}
AudioCapture::AudioCapture(Limits limits) : impl(std::make_unique<Impl>(limits)) {}
AudioCapture::~AudioCapture() = default;

bool AudioCapture::start(double sampleRate, int channels, const juce::File& folder)
{
    const juce::ScopedLock lock(impl->mutex);
    if (impl->phase.load() != Phase::idle || impl->shuttingDown.load()) return false;
    if (!std::isfinite(sampleRate) || sampleRate < 1.0 || sampleRate > 768000.0
        || !juce::exactlyEqual(std::floor(sampleRate), sampleRate) || channels < 1 || channels > 2
        || folder == juce::File{})
    {
        impl->result.state.message = "Capture requires a valid mono/stereo audio input and save folder.";
        return false;
    }
    const auto durationFrames = static_cast<size_t>(std::floor(impl->limits.maximumSeconds * sampleRate));
    const auto memoryFrames = impl->limits.maximumBytes / (sizeof(float) * static_cast<size_t>(channels));
    const auto capacity = std::min(durationFrames, memoryFrames);
    if (capacity == 0)
    {
        impl->result.state.message = "The capture limit is too small for one audio frame.";
        return false;
    }
    auto current = std::make_shared<Impl::Session>();
    current->sampleRate = sampleRate;
    current->channels = channels;
    current->capacity = capacity;
    current->folder = folder;
    impl->session = current;
    impl->result = {};
    impl->callbackCancelled.store(false);
    impl->result.state.maximumSeconds = static_cast<double>(capacity) / sampleRate;
    impl->phase.store(Phase::preparing);
    try
    {
        impl->worker.addJob([implementation = impl.get(), current] { implementation->run(current); });
    }
    catch (...)
    {
        impl->phase.store(Phase::idle);
        impl->result.state.message = "Could not start capture. Previous source kept.";
        return false;
    }
    return true;
}

void AudioCapture::stop()
{
    const juce::ScopedLock lock(impl->mutex);
    if (impl->phase.load() == Phase::idle || impl->session == nullptr) return;
    impl->requestStop(*impl->session, Finish::manual);
    impl->wake.signal();
}

void AudioCapture::cancel() { impl->cancel(); }
bool AudioCapture::isActive() const noexcept { return impl->phase.load() != Phase::idle; }

AudioCapture::Result AudioCapture::getResult() const
{
    const juce::ScopedLock lock(impl->mutex);
    auto result = impl->result;
    result.state.phase = impl->phase.load();
    if (result.state.isActive() && impl->session != nullptr)
    {
        result.state.durationSeconds = static_cast<double>(impl->session->frames.load()) / impl->session->sampleRate;
        switch (result.state.phase)
        {
            case Phase::preparing: result.state.message = "Preparing capture..."; break;
            case Phase::armed: result.state.message = "Capture armed. Play the passage in your DAW."; break;
            case Phase::recording:
                result.state.message = "Capturing " + juce::String(result.state.durationSeconds, 1) + " / "
                    + juce::String(result.state.maximumSeconds, 1) + " s; playback stays dry.";
                break;
            case Phase::finalising: result.state.message = "Finishing the captured WAV..."; break;
            case Phase::idle: break;
        }
    }
    return result;
}

CaptureState AudioCapture::getState() const { return getResult().state; }

bool AudioCapture::processInput(const float* const* input, int channels, int samples,
                               double sampleRate, bool playing, bool realtime,
                               bool timelineKnown, double timelineSample) noexcept
{
    if (!isActive()) return false;
    struct Reader
    {
        explicit Reader(std::atomic<unsigned int>& valueIn) : value(valueIn) { value.fetch_add(1); }
        ~Reader() { value.fetch_sub(1); }
        std::atomic<unsigned int>& value;
    } reader(impl->readers);
    if (!realtime)
    {
        // This also cancels preparation, before a PCM pointer is published.
        impl->callbackCancelled.store(true);
        auto phase = impl->phase.load();
        if (phase != Phase::idle) impl->phase.compare_exchange_strong(phase, Phase::finalising);
        return true;
    }
    auto* current = impl->realtimeSession.load();
    if (current == nullptr || current->cancelled.load() || current->stop.load()) return true;
    if (channels != current->channels || !juce::exactlyEqual(sampleRate, current->sampleRate))
    {
        current->configurationChanged.store(true);
        current->cancelled.store(true);
        impl->phase.store(Phase::finalising);
        return true;
    }
    if (samples <= 0) return true;
    if (!playing)
    {
        if (current->frames.load() > 0) impl->requestStop(*current, Finish::transport);
        return true;
    }
    auto armed = Phase::armed;
    impl->phase.compare_exchange_strong(armed, Phase::recording);
    if (current->stop.load()) return true;
    const auto recorded = current->frames.load();
    timelineKnown = timelineKnown && std::isfinite(timelineSample);
    if (recorded > 0 && current->timelineKnown && timelineKnown
        && std::abs(timelineSample - current->expectedSample) > 1.0)
    {
        impl->requestStop(*current, Finish::discontinuity);
        return true;
    }
    const auto count = std::min(static_cast<size_t>(samples), current->capacity - recorded);
    for (int channel = 0; channel < channels; ++channel)
        std::copy_n(input[channel], count, current->audio->channels[static_cast<size_t>(channel)].data() + recorded);
    current->frames.store(recorded + count);
    current->timelineKnown = timelineKnown;
    current->expectedSample = timelineSample + static_cast<double>(samples);
    if (recorded + count == current->capacity) impl->requestStop(*current, Finish::limit);
    return true;
}
}
