#include "LoopEngine.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace mode3
{
namespace
{
constexpr double pi = 3.1415926535897932384626433832795;

double bounded(double value, double low, double high, double fallback) noexcept
{
    return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
}

float finiteSample(float value) noexcept { return std::isfinite(value) ? value : 0.0f; }

float toFloat(double value) noexcept
{
    constexpr auto limit = static_cast<double>(std::numeric_limits<float>::max());
    return static_cast<float>(std::clamp(value, -limit, limit));
}
}

double effectivePitchSemitones(double rawSemitones, bool wholeSemitones) noexcept
{
    const auto semitones = bounded(rawSemitones, -24.0, 24.0, 0.0);
    return wholeSemitones ? std::round(semitones) : semitones;
}

double pitchRatioForSemitone(double semitones) noexcept
{
    return std::exp2(bounded(semitones, -120.0, 120.0, 0.0) / 12.0);
}

void LoopEngine::Ramp::set(double newTarget, int samples, bool snap) noexcept
{
    if (snap)
    {
        value = target = newTarget;
        increment = 0.0;
        remaining = 0;
    }
    else if (newTarget != target)
    {
        target = newTarget;
        remaining = std::max(1, samples);
        increment = (target - value) / remaining;
    }
}

void LoopEngine::Ramp::reset() noexcept
{
    value = target;
    increment = 0.0;
    remaining = 0;
}

double LoopEngine::Ramp::next() noexcept
{
    if (remaining > 0)
    {
        value += increment;
        if (--remaining == 0)
            value = target;
    }
    return value;
}

void LoopEngine::prepare(double outputSampleRate) noexcept
{
    outputRate = bounded(outputSampleRate, 1.0, 768000.0, 44100.0);
    rampLength = std::max(1, static_cast<int>(std::round(outputRate * 0.005)));
    for (auto& filter : filters)
        filter.prepare(outputRate);
    if (!parametersSet)
        setParameters(VoiceSettings {});
    seek(0.0);
}

void LoopEngine::setClip(const Clip* newClip, double sourceStartSeconds,
                         double sourceDurationSeconds) noexcept
{
    std::size_t newStart = 0, newCount = 0, newChannels = 0;
    if (newClip != nullptr && std::isfinite(newClip->sampleRate) && newClip->sampleRate > 0.0
        && !newClip->channels.empty())
    {
        newChannels = std::min<std::size_t>(2, newClip->channels.size());
        auto available = newClip->channels.front().size();
        for (std::size_t channel = 1; channel < newChannels; ++channel)
            available = std::min(available, newClip->channels[channel].size());

        const auto start = std::isfinite(sourceStartSeconds) ? sourceStartSeconds : 0.0;
        const auto frame = std::clamp(static_cast<long double>(start) * newClip->sampleRate,
                                      0.0L, static_cast<long double>(available));
        newStart = static_cast<std::size_t>(std::round(frame));
        const auto remaining = available - newStart;
        newCount = remaining;
        if (std::isfinite(sourceDurationSeconds) && sourceDurationSeconds >= 0.0)
        {
            const auto count = std::clamp(static_cast<long double>(sourceDurationSeconds)
                                             * newClip->sampleRate,
                                         0.0L, static_cast<long double>(remaining));
            newCount = static_cast<std::size_t>(std::round(count));
        }
        else if (!std::isfinite(sourceDurationSeconds))
            newCount = 0;
    }

    if (clip == newClip && startFrame == newStart && frameCount == newCount
        && channelCount == newChannels)
        return;
    clip = newClip;
    startFrame = newStart;
    frameCount = newCount;
    channelCount = newChannels;
    seek(0.0);
}

void LoopEngine::setParameters(const VoiceSettings& settings, float masterGain,
                               float edgeFadeMs) noexcept
{
    for (std::size_t i = 0; i < settings.size(); ++i)
    {
        const auto speed = bounded(std::abs(settings[i].speed), 0.0, 16.0, 1.0);
        rates[i].set(settings[i].reverse ? -speed : speed, rampLength, !parametersSet);
        gains[i].set(bounded(settings[i].gain, 0.0, 4.0, 0.0), rampLength, !parametersSet);
        pans[i].set(bounded(settings[i].pan, -1.0, 1.0, 0.0), rampLength, !parametersSet);
        localScramble[i] = sanitiseScramble(settings[i].scramble);
        filters[i].setParameters(settings[i].filter);
    }
    master.set(bounded(masterGain, 0.0, 4.0, 0.0), rampLength, !parametersSet);
    fadeMilliseconds = bounded(edgeFadeMs, 0.0, 100.0, 5.0);
    updateScrambleTargets(!parametersSet);
    parametersSet = true;
}

ScrambleSettings LoopEngine::sanitiseScramble(ScrambleSettings settings) noexcept
{
    if (settings.slices != 2 && settings.slices != 4 && settings.slices != 8
        && settings.slices != 16 && settings.slices != 32)
        settings.slices = 8;
    settings.mix = static_cast<float>(bounded(settings.mix, 0.0, 1.0, 0.0));
    return settings;
}

ScrambleSettings LoopEngine::effectiveScramble(std::size_t voice) const noexcept
{
    if (globalScramble.enabled)
        return globalScramble;
    auto settings = localScramble[voice];
    // Independent heads differ even with identical user-visible seed values.
    // Global mode deliberately omits this salt, sharing every destination.
    settings.seed ^= static_cast<std::uint32_t>(voice + 1) * 0x9e3779b9u;
    return settings;
}

void LoopEngine::updateScrambleTargets(bool snap) noexcept
{
    for (std::size_t voice = 0; voice < positions.size(); ++voice)
    {
        const auto settings = effectiveScramble(voice);
        scrambleMix[voice].set(settings.enabled ? settings.mix : 0.0, rampLength, snap);
    }
}

void LoopEngine::setGlobalScramble(const ScrambleSettings& settings) noexcept
{
    globalScramble = sanitiseScramble(settings);
    updateScrambleTargets(!parametersSet);
}

LoopEngine::GridPosition LoopEngine::gridPosition(const ScrambleSettings& settings) const noexcept
{
    GridPosition result;
    const auto ratio = framesPerOutputSample();
    if (frameCount == 0 || ratio <= 0.0)
        return result;
    const auto period = static_cast<long double>(frameCount) / ratio / settings.slices;
    if (!std::isfinite(period) || period <= 0.0
        || period > std::numeric_limits<double>::max())
        return result;
    const auto step = std::floor(elapsedSamples / period);
    // Leave room for step - 1 when reconstructing the outgoing crossfade head.
    if (!std::isfinite(step)
        || step <= static_cast<long double>(std::numeric_limits<std::int64_t>::min())
        || step >= static_cast<long double>(std::numeric_limits<std::int64_t>::max()))
        return result;
    result.step = static_cast<std::int64_t>(step);
    result.period = static_cast<double>(period);
    result.age = static_cast<double>(std::clamp(elapsedSamples - step * period, 0.0L, period));
    result.valid = true;
    return result;
}

double LoopEngine::destination(const ScrambleSettings& settings, std::int64_t step) const noexcept
{
    if (!settings.evolve)
    {
        step %= settings.slices;
        if (step < 0)
            step += settings.slices;
    }
    // SplitMix64 has a defined integer result on every supported architecture.
    // Unlike a mutable RNG, it can be evaluated directly after any transport seek.
    auto value = static_cast<std::uint64_t>(step)
                 + static_cast<std::uint64_t>(settings.seed) * 0x9e3779b97f4a7c15ull;
    value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ull;
    value = (value ^ (value >> 27)) * 0x94d049bb133111ebull;
    value ^= value >> 31;
    const auto slice = value % static_cast<std::uint64_t>(settings.slices);
    return static_cast<double>(frameCount) * static_cast<double>(slice) / settings.slices;
}

void LoopEngine::updateScramblePosition(std::size_t voice, double rate) noexcept
{
    auto& state = scrambleStates[voice];
    const auto settings = effectiveScramble(voice);
    const auto grid = gridPosition(settings);
    if (!grid.valid)
    {
        state.position = positions[voice];
        state.outgoingPosition = positions[voice];
        state.initialised = false;
        return;
    }
    const bool changed = state.settings.slices != settings.slices
                         || state.settings.evolve != settings.evolve
                         || state.settings.seed != settings.seed;
    if (state.initialised && !changed && state.step == grid.step)
        return;

    const auto sourceStep = rate * framesPerOutputSample();
    const auto length = static_cast<double>(frameCount);
    const bool continuousBoundary = state.initialised && !changed
                                    && grid.step == state.step + 1;
    if (!state.initialised || (!changed && !continuousBoundary))
    {
        // Reconstruct the previous segment as well as the current one so a seek
        // into the short crossfade matches uninterrupted fixed-parameter audio.
        state.outgoingPosition = wrap(destination(settings, grid.step - 1)
                                      + (grid.period + grid.age) * sourceStep, length);
    }
    else
    {
        // This has already advanced to the current output sample. Retaining it
        // preserves rate ramps through a jump or a live pattern change.
        state.outgoingPosition = state.position;
    }
    state.position = wrap(destination(settings, grid.step) + grid.age * sourceStep, length);
    state.fadeLength = std::min(outputRate * 0.004, grid.period * 0.25);
    state.fadeElapsed = state.initialised && changed ? 0.0 : grid.age;
    state.step = grid.step;
    state.settings = settings;
    state.initialised = true;
}

double LoopEngine::scrambledSample(std::size_t voice, std::size_t channel) const noexcept
{
    const auto& state = scrambleStates[voice];
    const auto current = read(channel, state.position) * fade(state.position);
    if (state.fadeLength <= 0.0 || state.fadeElapsed >= state.fadeLength)
        return current;
    const auto progress = std::clamp(state.fadeElapsed / state.fadeLength, 0.0, 1.0);
    const auto incoming = 0.5 - 0.5 * std::cos(pi * progress);
    const auto outgoing = read(channel, state.outgoingPosition) * fade(state.outgoingPosition);
    return outgoing + (current - outgoing) * incoming;
}

void LoopEngine::snapRamps() noexcept
{
    for (std::size_t i = 0; i < positions.size(); ++i)
    {
        rates[i].reset();
        gains[i].reset();
        pans[i].reset();
        scrambleMix[i].reset();
    }
    master.reset();
}

double LoopEngine::framesPerOutputSample() const noexcept
{
    const auto result = clip != nullptr ? clip->sampleRate / outputRate : 0.0;
    return std::isfinite(result) ? result : 0.0;
}

double LoopEngine::wrap(double position, double length) noexcept
{
    if (length <= 0.0 || !std::isfinite(position))
        return 0.0;
    auto wrapped = std::fmod(position, length);
    if (wrapped < 0.0)
        wrapped += length;
    return wrapped < length ? wrapped : 0.0;
}

void LoopEngine::seek(double elapsedOutputSamples) noexcept
{
    snapRamps();
    if (!std::isfinite(elapsedOutputSamples))
        elapsedOutputSamples = 0.0;
    elapsedSamples = elapsedOutputSamples;
    for (std::size_t i = 0; i < positions.size(); ++i)
    {
        filters[i].reset();
        scrambleStates[i].initialised = false;
        if (frameCount == 0)
        {
            positions[i] = 0.0;
            continue;
        }
        const auto initial = rates[i].target < 0.0 ? static_cast<double>(frameCount - 1) : 0.0;
        const auto offset = static_cast<long double>(elapsedOutputSamples)
                            * rates[i].target * framesPerOutputSample();
        const auto phase = std::fmod(offset + initial, static_cast<long double>(frameCount));
        positions[i] = wrap(static_cast<double>(phase), static_cast<double>(frameCount));
        if (scrambleMix[i].value > 0.0)
            updateScramblePosition(i, rates[i].target);
    }
}

float LoopEngine::read(std::size_t channel, double position) const noexcept
{
    const auto first = static_cast<std::size_t>(position);
    const auto second = (first + 1) % frameCount;
    const auto fraction = position - static_cast<double>(first);
    const auto a = static_cast<double>(finiteSample(clip->channels[channel][startFrame + first]));
    const auto b = static_cast<double>(finiteSample(clip->channels[channel][startFrame + second]));
    return toFloat(a + (b - a) * fraction);
}

double LoopEngine::fade(double position) const noexcept
{
    // A boundary envelope, not overlap-add. Very short loops bypass it so a
    // one- or two-sample source is not turned into permanent silence.
    if (frameCount < 4 || fadeMilliseconds <= 0.0)
        return 1.0;
    const auto last = static_cast<double>(frameCount - 1);
    const auto fadeFrames = std::min(fadeMilliseconds * clip->sampleRate * 0.001,
                                     last * 0.5);
    if (fadeFrames <= 0.0)
        return 1.0;
    return std::clamp(std::min(position, last - position) / fadeFrames, 0.0, 1.0);
}

void LoopEngine::process(float* const* output, int outputChannels, int numSamples,
                         bool add) noexcept
{
    if (output == nullptr || outputChannels <= 0 || numSamples <= 0)
        return;
    if (!add)
        for (int channel = 0; channel < outputChannels; ++channel)
            if (output[channel] != nullptr)
                std::fill_n(output[channel], numSamples, 0.0f);
    if (clip == nullptr || frameCount == 0 || channelCount == 0)
        return;

    const auto length = static_cast<double>(frameCount);
    const auto sourceStep = framesPerOutputSample();
    for (int sample = 0; sample < numSamples; ++sample)
    {
        double left = 0.0, right = 0.0;
        for (std::size_t voice = 0; voice < positions.size(); ++voice)
        {
            const auto rate = rates[voice].next();
            const auto gain = gains[voice].next();
            const auto pan = pans[voice].next();
            const auto mix = scrambleMix[voice].next();
            const auto naturalFade = fade(positions[voice]);
            double sourceLeft = read(0, positions[voice]) * naturalFade;
            double sourceRight = channelCount > 1 ? read(1, positions[voice]) * naturalFade : sourceLeft;
            if (mix > 0.0)
            {
                updateScramblePosition(voice, rate);
                sourceLeft += (scrambledSample(voice, 0) - sourceLeft) * mix;
                sourceRight += (scrambledSample(voice, channelCount > 1 ? 1 : 0) - sourceRight) * mix;
            }
            else
                scrambleStates[voice].initialised = false;
            auto a = toFloat(sourceLeft);
            auto b = toFloat(sourceRight);
            filters[voice].process(a, b);
            if (channelCount == 1)
            {
                if (outputChannels == 1)
                    left += a * gain;
                else
                {
                    const auto angle = (pan + 1.0) * pi * 0.25;
                    left += a * gain * std::cos(angle);
                    right += a * gain * std::sin(angle);
                }
            }
            else
            {
                const auto l = a * gain * (pan <= 0.0 ? 1.0 : std::cos(pan * pi * 0.5));
                const auto r = b * gain * (pan >= 0.0 ? 1.0 : std::cos(-pan * pi * 0.5));
                left += outputChannels == 1 ? (l + r) * 0.5 : l;
                right += r;
            }
            positions[voice] += rate * sourceStep;
            if (!std::isfinite(positions[voice]) || positions[voice] < 0.0 || positions[voice] >= length)
                positions[voice] = wrap(positions[voice], length);
            auto& state = scrambleStates[voice];
            if (state.initialised)
            {
                state.position = wrap(state.position + rate * sourceStep, length);
                state.outgoingPosition = wrap(state.outgoingPosition + rate * sourceStep, length);
                state.fadeElapsed += 1.0;
            }
        }
        const auto level = master.next();
        if (output[0] != nullptr)
            output[0][sample] = toFloat(finiteSample(output[0][sample]) + left * level);
        if (outputChannels > 1 && output[1] != nullptr)
            output[1][sample] = toFloat(finiteSample(output[1][sample]) + right * level);
        elapsedSamples += 1.0L;
    }
}

std::array<double, 3> LoopEngine::getNormalisedPositions() const noexcept
{
    auto result = positions;
    for (std::size_t voice = 0; voice < result.size(); ++voice)
    {
        if (scrambleMix[voice].value > 0.0 && scrambleStates[voice].initialised)
        {
            const auto& state = scrambleStates[voice];
            const auto settings = effectiveScramble(voice);
            const auto grid = gridPosition(settings);
            result[voice] = grid.valid && grid.step != state.step
                ? wrap(destination(settings, grid.step) + grid.age * rates[voice].value * framesPerOutputSample(),
                       static_cast<double>(frameCount))
                : state.position;
        }
        result[voice] = frameCount > 0 ? result[voice] / static_cast<double>(frameCount) : 0.0;
    }
    return result;
}
}
