#include "OfflineRender.h"
#include "AudioFileWriter.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace mode3
{
namespace
{
constexpr std::uint64_t maximumRenderBytes = 256 * 1024 * 1024;
constexpr std::uint64_t maximumRenderFrames = maximumRenderBytes / (2 * sizeof(float));
constexpr int renderBlockSize = 4096;
constexpr double pi = 3.14159265358979323846;

bool inRange(double value, double lower, double upper) noexcept
{
    return std::isfinite(value) && value >= lower && value <= upper;
}

bool validScrambler(const ScrambleSettings& settings) noexcept
{
    return inRange(settings.mix, 0.0, 1.0)
        && (settings.slices == 2 || settings.slices == 4 || settings.slices == 8
            || settings.slices == 16 || settings.slices == 32);
}

struct RenderPlan
{
    std::size_t frames{}, crossfadeFrames{}, totalFrames{};
};

juce::String validate(const RenderSnapshot& snapshot, const RenderOptions& options,
                      const juce::File& folder, RenderPlan& plan)
{
    if (snapshot.source == nullptr || snapshot.source->channels.empty()
        || snapshot.source->channels.size() > 2 || snapshot.source->channels.front().empty())
        return "Load a mono or stereo audio file before rendering.";
    const auto& source = *snapshot.source;
    if (!inRange(source.sampleRate, 1.0, 768000.0))
        return "The source sample rate is invalid.";
    const auto sourceFrames = source.channels.front().size();
    for (const auto& channel : source.channels)
        if (channel.size() != sourceFrames)
            return "The source channels have different lengths.";
    if (!std::isfinite(snapshot.sourceStartSeconds) || snapshot.sourceStartSeconds < 0.0
        || !std::isfinite(snapshot.sourceDurationSeconds) || snapshot.sourceDurationSeconds <= 0.0)
        return "Select a non-empty source fragment before rendering.";
    const auto first = std::round(static_cast<long double>(snapshot.sourceStartSeconds) * source.sampleRate);
    const auto count = std::round(static_cast<long double>(snapshot.sourceDurationSeconds) * source.sampleRate);
    if (!std::isfinite(first) || !std::isfinite(count) || first < 0.0L || count < 1.0L
        || first >= static_cast<long double>(sourceFrames)
        || count > static_cast<long double>(sourceFrames) - first)
        return "The selected fragment is outside the source audio.";
    if (!inRange(snapshot.sampleRate, 1.0, 768000.0)
        || std::floor(snapshot.sampleRate) != snapshot.sampleRate)
        return "The output sample rate must be a whole number from 1 to 768000 Hz.";
    if (!inRange(snapshot.masterGain, 0.0, 4.0) || !inRange(snapshot.edgeFadeMs, 0.0, 100.0)
        || !validScrambler(snapshot.scramble))
        return "The output or linked Scrambler settings are invalid.";
    for (const auto& voice : snapshot.voices)
        if (!inRange(voice.speed, 0.0, 16.0) || !inRange(voice.gain, 0.0, 4.0)
            || !inRange(voice.pan, -1.0, 1.0) || !validScrambler(voice.scramble)
            || !inRange(voice.filter.tone, -1.0, 1.0)
            || !inRange(voice.filter.resonance, 0.0, 1.0)
            || !inRange(voice.filter.drive, 0.0, 1.0))
            return "One of the voice settings is invalid.";
    const auto seconds = OfflineRenderer::durationSeconds(options, snapshot.timing);
    if (!std::isfinite(seconds))
        return "Choose a render length of 0.1 to 300 seconds; check the bars, tempo, and time signature.";
    if (options.boundaryCrossfade && !inRange(options.crossfadeMs, 1.0, 200.0))
        return "Choose a boundary crossfade between 1 and 200 ms.";
    const auto frameCount = std::round(static_cast<long double>(seconds) * snapshot.sampleRate);
    if (!std::isfinite(frameCount) || frameCount < 1.0L
        || frameCount > static_cast<long double>(maximumRenderFrames))
        return "The render exceeds the 256 MiB limit. Choose a shorter duration.";
    const auto fadeCount = options.boundaryCrossfade
        ? std::min(std::max(1.0L, std::round(static_cast<long double>(options.crossfadeMs)
                                           * 0.001L * snapshot.sampleRate)), std::floor(frameCount / 2.0L))
        : 0.0L;
    if (frameCount + fadeCount > static_cast<long double>(maximumRenderFrames))
        return "The render and crossfade exceed the 256 MiB limit. Choose a shorter duration.";
    if (folder == juce::File{})
        return "Choose a folder for the rendered WAV.";
    plan.frames = static_cast<std::size_t>(frameCount);
    plan.crossfadeFrames = static_cast<std::size_t>(fadeCount);
    plan.totalFrames = plan.frames + plan.crossfadeFrames;
    return {};
}

struct PartialFile
{
    juce::File file;
    bool owned{false};
    ~PartialFile()
    {
        if (owned)
            file.deleteFile();
    }
};
}

struct OfflineRenderer::Impl
{
    mutable juce::CriticalSection mutex;
    RenderState state;
    std::atomic<std::uint64_t> generation{0};
    std::atomic<bool> shuttingDown{false};
    juce::ThreadPool workers{1};

    ~Impl()
    {
        shuttingDown.store(true);
        ++generation;
        workers.removeAllJobs(true, -1);
    }

    bool cancelled(std::uint64_t job) const noexcept
    {
        return shuttingDown.load() || generation.load() != job;
    }

    void progress(std::uint64_t job, double amount, const juce::String& message)
    {
        const juce::ScopedLock lock(mutex);
        if (cancelled(job))
            return;
        state.progress = std::clamp(amount, 0.0, 1.0);
        state.message = message;
    }

    void fail(std::uint64_t job, juce::String message)
    {
        const juce::ScopedLock lock(mutex);
        if (cancelled(job))
            return;
        state.busy = false;
        state.progress = 0.0;
        state.message = std::move(message);
    }

    void render(std::uint64_t job, const RenderSnapshot& snapshot,
                const RenderPlan& plan, const juce::File& folder)
    {
        try
        {
            if (cancelled(job))
                return;
            // Snapshot metadata is checked on start(); scanning PCM belongs on
            // this worker, never on the message or audio thread.
            for (const auto& channel : snapshot.source->channels)
                for (std::size_t offset = 0; offset < channel.size(); offset += renderBlockSize)
                {
                    if (cancelled(job))
                        return;
                    const auto end = std::min(channel.size(), offset + renderBlockSize);
                    for (auto frame = offset; frame < end; ++frame)
                        if (!std::isfinite(channel[frame]))
                            throw std::runtime_error("The source contains invalid audio samples. Load a clean source file.");
                }
            const auto directoryResult = folder.createDirectory();
            if (directoryResult.failed())
                throw std::runtime_error(("Could not create the render folder: "
                                           + directoryResult.getErrorMessage()).toStdString());
            if (cancelled(job))
                return;

            auto audio = std::make_shared<Clip>();
            audio->sampleRate = snapshot.sampleRate;
            audio->channels.resize(2);
            for (auto& channel : audio->channels)
                channel.resize(plan.totalFrames);
            LoopEngine engine;
            engine.prepare(snapshot.sampleRate);
            engine.setClip(snapshot.source.get(), snapshot.sourceStartSeconds, snapshot.sourceDurationSeconds);
            engine.setParameters(snapshot.voices, snapshot.masterGain, snapshot.edgeFadeMs);
            engine.setGlobalScramble(snapshot.scramble);
            engine.seek(0.0);
            for (std::size_t offset = 0; offset < plan.totalFrames; offset += renderBlockSize)
            {
                if (cancelled(job))
                    return;
                const auto count = static_cast<int>(std::min<std::size_t>(renderBlockSize, plan.totalFrames - offset));
                float* channels[]{audio->channels[0].data() + offset, audio->channels[1].data() + offset};
                engine.process(channels, 2, count);
                progress(job, 0.75 * static_cast<double>(offset + static_cast<std::size_t>(count))
                                  / static_cast<double>(plan.totalFrames), "Rendering the shared loop...");
            }

            if (plan.crossfadeFrames > 0)
                for (auto& channel : audio->channels)
                    for (std::size_t frame = 0; frame < plan.crossfadeFrames; ++frame)
                    {
                        const auto phase = plan.crossfadeFrames > 1
                            ? static_cast<double>(frame) / static_cast<double>(plan.crossfadeFrames - 1) : 0.0;
                        const auto originalWeight = 0.5 - 0.5 * std::cos(pi * phase);
                        const auto continuation = static_cast<double>(channel[plan.frames + frame]);
                        channel[frame] = static_cast<float>(continuation
                            + (static_cast<double>(channel[frame]) - continuation) * originalWeight);
                    }
            for (auto& channel : audio->channels)
                channel.resize(plan.frames);
            if (cancelled(job))
                return;

            auto sourceName = juce::File::createLegalFileName(snapshot.sourceName).trim().substring(0, 48);
            if (sourceName.isEmpty())
                sourceName = "Loop";
            const auto basename = "Mode3-" + sourceName + "-"
                + juce::Time::getCurrentTime().formatted("%Y%m%d-%H%M%S") + "-" + juce::Uuid().toString();
            const auto completedFile = folder.getChildFile(basename + ".wav");
            PartialFile partial{folder.getChildFile(basename + ".wav.part")};
            AudioFileHandle handle(partial.file);
            if (!handle.opened())
                throw std::runtime_error(("Could not create the WAV file: " + handle.errorText()).toStdString());
            partial.owned = true;
            std::unique_ptr<juce::OutputStream> stream = std::make_unique<AudioFileOutputStream>(handle);
            juce::WavAudioFormat wav;
            const auto options = juce::AudioFormatWriterOptions().withSampleRate(snapshot.sampleRate)
                .withChannelLayout(juce::AudioChannelSet::stereo()).withBitsPerSample(32)
                .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);
            auto writer = wav.createWriterFor(stream, options);
            if (writer == nullptr || !handle.good())
                throw std::runtime_error("Could not initialise the floating-point WAV writer.");
            for (std::size_t offset = 0; offset < plan.frames; offset += renderBlockSize)
            {
                if (cancelled(job))
                    return;
                const auto count = static_cast<int>(std::min<std::size_t>(renderBlockSize, plan.frames - offset));
                const float* channels[]{audio->channels[0].data() + offset, audio->channels[1].data() + offset};
                if (!writer->writeFromFloatArrays(channels, 2, count))
                    throw std::runtime_error(handle.good() ? "The WAV writer could not write the rendered audio."
                        : ("Could not write the WAV file: " + handle.errorText()).toStdString());
                progress(job, 0.75 + 0.24 * static_cast<double>(offset + static_cast<std::size_t>(count))
                                         / static_cast<double>(plan.frames), "Saving the rendered WAV...");
            }
            if (!writer->flush())
                throw std::runtime_error("Could not finish the WAV header.");
            writer.reset(); // The writer rewrites its final header on destruction.
            handle.flush();
            handle.close();
            if (!handle.good())
                throw std::runtime_error(("Could not finish saving the WAV file: " + handle.errorText()).toStdString());

            // Generation changes and publication share this lock: a restored
            // session or newer render cannot be replaced by stale completion.
            const juce::ScopedLock lock(mutex);
            if (cancelled(job))
                return;
            const auto published = publishAudioFile(partial.file, completedFile);
            if (published.failed())
                throw std::runtime_error(("Could not publish the completed WAV: "
                                          + published.getErrorMessage()).toStdString());
            partial.owned = false;
            state.file = completedFile;
            state.audio = std::move(audio);
            state.durationSeconds = static_cast<double>(plan.frames) / snapshot.sampleRate;
            state.crossfaded = plan.crossfadeFrames > 0;
            state.busy = false;
            state.progress = 1.0;
            state.message = "Rendered " + juce::String(state.durationSeconds, 2)
                          + " s. Preview it or drag the WAV into your DAW.";
        }
        catch (const std::bad_alloc&)
        {
            fail(job, "Not enough memory to render this length. Choose a shorter duration.");
        }
        catch (const std::exception& error)
        {
            fail(job, juce::String(error.what()));
        }
        catch (...)
        {
            fail(job, "The render could not finish. Try a shorter duration or another folder.");
        }
    }
};

OfflineRenderer::OfflineRenderer() : impl(std::make_unique<Impl>()) {}
OfflineRenderer::~OfflineRenderer() = default;

double OfflineRenderer::durationSeconds(const RenderOptions& options, const RenderTiming& timing) noexcept
{
    const auto invalid = std::numeric_limits<double>::quiet_NaN();
    if (!std::isfinite(options.length) || options.length <= 0.0)
        return invalid;
    long double seconds = options.length;
    switch (options.unit)
    {
        case RenderOptions::Unit::seconds:
            break;
        case RenderOptions::Unit::bars:
            if (!std::isfinite(timing.bpm) || timing.bpm <= 0.0
                || timing.numerator <= 0 || timing.denominator <= 0)
                return invalid;
            seconds = static_cast<long double>(options.length) * timing.numerator * 4.0L
                    / timing.denominator * 60.0L / timing.bpm;
            break;
        default:
            return invalid;
    }
    return std::isfinite(seconds) && seconds >= 0.1L && seconds <= 300.0L
        ? static_cast<double>(seconds) : invalid;
}

bool OfflineRenderer::start(RenderSnapshot snapshot, RenderOptions options, const juce::File& folder)
{
    RenderPlan plan;
    const auto error = validate(snapshot, options, folder, plan);
    if (error.isNotEmpty())
    {
        const juce::ScopedLock lock(impl->mutex);
        impl->state.message = error;
        if (!impl->state.busy)
            impl->state.progress = 0.0;
        return false;
    }
    std::uint64_t job;
    {
        const juce::ScopedLock lock(impl->mutex);
        if (impl->shuttingDown.load())
            return false;
        job = ++impl->generation;
        impl->state.busy = true;
        impl->state.progress = 0.0;
        impl->state.message = "Rendering the shared loop...";
    }
    try
    {
        impl->workers.addJob([implementation = impl.get(), job, capturedSnapshot = std::move(snapshot), plan, folder]
        {
            implementation->render(job, capturedSnapshot, plan, folder);
        });
    }
    catch (...)
    {
        impl->fail(job, "The background render could not start. Try again with a shorter duration.");
        return false;
    }
    return true;
}

void OfflineRenderer::cancel()
{
    const juce::ScopedLock lock(impl->mutex);
    ++impl->generation;
    if (impl->state.busy)
    {
        impl->state.busy = false;
        impl->state.progress = 0.0;
        impl->state.message = impl->state.file == juce::File{}
            ? "Render cancelled."
            : "Render cancelled. Your last completed WAV is still available.";
    }
}

RenderState OfflineRenderer::getState() const
{
    const juce::ScopedLock lock(impl->mutex);
    return impl->state;
}

void OfflineRenderer::restoreFile(const juce::File& file)
{
    const juce::ScopedLock lock(impl->mutex);
    ++impl->generation;
    impl->state.busy = false;
    impl->state.progress = 0.0;
    impl->state.file = file;
    impl->state.audio.reset();
    impl->state.durationSeconds = 0.0;
    impl->state.crossfaded = false;
    impl->state.message = file == juce::File{}
        ? "Choose a length, then render your shared loop."
        : "Saved render selected. Preview it or drag the WAV into your DAW.";
}
}
