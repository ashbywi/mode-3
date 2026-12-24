#include "Dsp/LoopEngine.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace
{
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

mode3::VoiceSettings oneVoice(double speed = 1.0, bool reverse = false, float pan = 0.0f)
{
    mode3::VoiceSettings result {};
    for (auto& voice : result)
        voice.gain = 0.0f;
    result[0] = { speed, reverse, 1.0f, pan };
    return result;
}

mode3::LoopEngine engineFor(const mode3::Clip& clip, const mode3::VoiceSettings& settings,
                            double outputRate = 8.0, float fadeMs = 0.0f)
{
    mode3::LoopEngine engine;
    engine.prepare(outputRate);
    engine.setParameters(settings, 1.0f, fadeMs);
    engine.setClip(&clip);
    engine.seek(0.0);
    return engine;
}

std::vector<float> renderMono(mode3::LoopEngine& engine, int count)
{
    std::vector<float> output(static_cast<std::size_t>(count), 42.0f);
    float* channel = output.data();
    engine.process(&channel, 1, count);
    return output;
}

void forwardReverseAndInterpolation()
{
    mode3::Clip clip { 8.0, { { 0.0f, 1.0f, 2.0f, 3.0f } } };
    auto forward = engineFor(clip, oneVoice());
    auto values = renderMono(forward, 10);
    for (int i = 0; i < 10; ++i)
        near(values[static_cast<std::size_t>(i)], i % 4, "forward wrap");

    auto reverse = engineFor(clip, oneVoice(1.0, true));
    values = renderMono(reverse, 10);
    for (int i = 0; i < 10; ++i)
        near(values[static_cast<std::size_t>(i)], 3 - i % 4, "reverse starts at the last sample");

    auto fractional = engineFor(clip, oneVoice(0.5));
    values = renderMono(fractional, 9);
    const std::vector<float> expected { 0, 0.5f, 1, 1.5f, 2, 2.5f, 3, 1.5f, 0 };
    for (std::size_t i = 0; i < expected.size(); ++i)
        near(values[i], expected[i], "interpolation includes the wrapping edge");

    auto fractionalReverse = engineFor(clip, oneVoice(0.5, true));
    values = renderMono(fractionalReverse, 9);
    const std::vector<float> reverseExpected { 3, 2.5f, 2, 1.5f, 1, 0.5f, 0, 1.5f, 3 };
    for (std::size_t i = 0; i < reverseExpected.size(); ++i)
        near(values[i], reverseExpected[i], "fractional reverse interpolation");

    auto fast = engineFor(clip, oneVoice(13.0));
    values = renderMono(fast, 8);
    for (int i = 0; i < 8; ++i)
        near(values[static_cast<std::size_t>(i)], i % 4, "multiple loop wraps within a sample");
}

void sampleRatesAndTrim()
{
    mode3::Clip clip { 8.0, { { 0, 1, 2, 3, 4, 5, 6, 7 } } };
    auto slow = engineFor(clip, oneVoice(), 16.0);
    auto values = renderMono(slow, 4);
    for (int i = 0; i < 4; ++i)
        near(values[static_cast<std::size_t>(i)], i * 0.5, "source/output rate conversion");

    auto fast = engineFor(clip, oneVoice(), 4.0);
    values = renderMono(fast, 5);
    for (int i = 0; i < 5; ++i)
        near(values[static_cast<std::size_t>(i)], (i * 2) % 8, "downsampled playback rate");

    auto trimmed = engineFor(clip, oneVoice());
    trimmed.setClip(&clip, 0.25, 0.5);
    values = renderMono(trimmed, 7);
    for (int i = 0; i < 7; ++i)
        near(values[static_cast<std::size_t>(i)], 2 + i % 4, "loop uses trimmed source range");
    trimmed.setClip(&clip, 0.25, 0.5);
    near(renderMono(trimmed, 1).front(), 5.0, "repeated setClip does not reset phase");

    trimmed.setClip(&clip, 100.0, 10.0);
    for (const auto sample : renderMono(trimmed, 8))
        near(sample, 0.0, "out-of-range trim is silent");
    trimmed.setClip(&clip, 0.75, 20.0);
    values = renderMono(trimmed, 5);
    for (int i = 0; i < 5; ++i)
        near(values[static_cast<std::size_t>(i)], 6 + i % 2, "duration clamps to source end");

    mode3::Clip decimalTimeClip { 10.0, { { 0, 1, 2, 3, 4, 5, 6, 7 } } };
    auto decimalTrim = engineFor(decimalTimeClip, oneVoice(), 10.0);
    decimalTrim.setClip(&decimalTimeClip, 0.3, 0.3);
    values = renderMono(decimalTrim, 4);
    for (int i = 0; i < 4; ++i)
        near(values[static_cast<std::size_t>(i)], 3 + i % 3,
             "decimal source times round to the nearest sample");
}

void independentVoicesAndPanning()
{
    mode3::Clip clip { 8.0, { { 0, 1, 2, 3, 4, 5, 6, 7 } } };
    mode3::VoiceSettings settings { {
        { 1.0, false, 0.25f, -1.0f },
        { 2.0, false, 0.5f, 1.0f },
        { 0.5, true, 0.125f, 0.0f }
    } };
    auto engine = engineFor(clip, settings);
    std::vector<float> left(5), right(5);
    float* stereo[] { left.data(), right.data() };
    engine.process(stereo, 2, 5);
    const auto centreGain = std::sqrt(0.5);
    for (int i = 0; i < 5; ++i)
    {
        const auto thirdVoice = (7.0 - i * 0.5) * 0.125 * centreGain;
        near(left[static_cast<std::size_t>(i)], i * 0.25 + thirdVoice, "independent left voice");
        near(right[static_cast<std::size_t>(i)], (i * 2 % 8) * 0.5 + thirdVoice,
             "independent right voice");
    }
    const auto positions = engine.getNormalisedPositions();
    near(positions[0], 5.0 / 8.0, "voice one playhead");
    near(positions[1], 2.0 / 8.0, "voice two playhead");
    near(positions[2], 4.5 / 8.0, "voice three playhead");

    mode3::Clip stereoClip { 8.0, { { 0.25f }, { 0.75f } } };
    auto stereoEngine = engineFor(stereoClip, oneVoice());
    stereoEngine.process(stereo, 2, 5);
    near(left[0], 0.25, "stereo centre preserves left channel");
    near(right[0], 0.75, "stereo centre preserves right channel");
    auto balanceLeft = engineFor(stereoClip, oneVoice(1.0, false, -1.0f));
    balanceLeft.process(stereo, 2, 5);
    near(left[0], 0.25, "stereo balance preserves near channel");
    near(right[0], 0.0, "stereo balance attenuates far channel");
    auto downmix = engineFor(stereoClip, oneVoice());
    near(renderMono(downmix, 1).front(), 0.5, "stereo mono downmix");
}

void blockBoundariesAndSeeking()
{
    mode3::Clip clip { 48000.0, { std::vector<float>(227) } };
    for (std::size_t i = 0; i < clip.channels.front().size(); ++i)
        clip.channels.front()[i] = static_cast<float>(std::sin(i * 0.13));
    mode3::VoiceSettings settings { {
        { 0.5, false, 0.3f, -0.7f }, { 1.5, false, 0.2f, 0.6f }, { 2.0, true, 0.1f, 0.2f }
    } };
    auto whole = engineFor(clip, settings, 44100.0, 1.0f);
    auto segmented = engineFor(clip, settings, 44100.0, 1.0f);
    auto expected = renderMono(whole, 1024);
    std::vector<float> actual(1024);
    const std::vector<int> blocks { 1, 17, 256, 3, 511, 236 };
    int offset = 0;
    for (auto size : blocks)
    {
        float* channel = actual.data() + offset;
        segmented.setParameters(settings, 1.0f, 1.0f);
        segmented.process(&channel, 1, size);
        offset += size;
    }
    for (std::size_t i = 0; i < expected.size(); ++i)
        near(actual[i], expected[i], "render is independent of block boundaries", 1.0e-6);

    auto seeked = engineFor(clip, settings, 44100.0, 1.0f);
    seeked.seek(800.0);
    auto tail = renderMono(seeked, 224);
    for (std::size_t i = 0; i < tail.size(); ++i)
        near(tail[i], expected[i + 800], "transport seek matches uninterrupted playback", 1.0e-5);
    seeked.seek(-1.0e12);
    for (const auto position : seeked.getNormalisedPositions())
        require(position >= 0.0 && position < 1.0, "large negative seek wraps safely");

    settings[0].speed = 3.0;
    settings[0].gain = 0.7f;
    whole.setParameters(settings, 0.3f, 1.0f);
    segmented.setParameters(settings, 0.3f, 1.0f);
    expected = renderMono(whole, 1024);
    offset = 0;
    for (auto size : blocks)
    {
        float* channel = actual.data() + offset;
        segmented.setParameters(settings, 0.3f, 1.0f);
        segmented.process(&channel, 1, size);
        offset += size;
    }
    for (std::size_t i = 0; i < expected.size(); ++i)
        near(actual[i], expected[i], "parameter ramps do not restart each block", 1.0e-6);
}

void fadeAndSmoothing()
{
    mode3::Clip clip { 1000.0, { std::vector<float>(100, 1.0f) } };
    auto engine = engineFor(clip, oneVoice(), 1000.0, 5.0f);
    auto values = renderMono(engine, 101);
    near(values[0], 0.0, "boundary fade begins at zero");
    near(values[1], 0.2, "five millisecond fade ramp");
    near(values[5], 1.0, "fade reaches unity");
    near(values[50], 1.0, "fade preserves loop interior");
    near(values[98], 0.2, "boundary fade approaches zero");
    near(values[99], 0.0, "boundary fade ends at zero");
    near(values[100], 0.0, "fade suppresses wrapping discontinuity");

    auto smoother = engineFor(clip, oneVoice(), 1000.0);
    auto muted = oneVoice();
    muted[0].gain = 0.0f;
    smoother.setParameters(muted, 1.0f, 0.0f);
    values = renderMono(smoother, 6);
    near(values[0], 0.8, "gain change is ramped");
    near(values[3], 0.2, "gain ramp continues");
    near(values[4], 0.0, "gain ramp reaches exact target");
    near(values[5], 0.0, "gain remains muted");
}

void edgeCases()
{
    mode3::Clip empty;
    auto engine = engineFor(empty, oneVoice());
    for (const auto sample : renderMono(engine, 8))
        near(sample, 0.0, "empty clip clears the output");
    mode3::Clip single { 8.0, { { 0.75f } } };
    engine = engineFor(single, oneVoice(0.25, true), 8.0, 5.0f);
    for (const auto sample : renderMono(engine, 8))
        near(sample, 0.75, "single sample clip is usable with fade enabled");
    mode3::Clip mismatched { 8.0, { { 1.0f, 2.0f, 3.0f }, { 0.0f } } };
    engine = engineFor(mismatched, oneVoice());
    for (const auto sample : renderMono(engine, 8))
        near(sample, 0.5, "unequal channel lengths use common available frames");

    mode3::Clip invalid { 8.0, { { std::numeric_limits<float>::quiet_NaN(),
                                         std::numeric_limits<float>::infinity(), 1.0f } } };
    auto settings = oneVoice();
    settings[0].speed = std::numeric_limits<double>::infinity();
    settings[0].pan = std::numeric_limits<float>::quiet_NaN();
    engine = engineFor(invalid, settings);
    for (const auto sample : renderMono(engine, 12))
        require(std::isfinite(sample), "nonfinite PCM and parameters cannot poison output");
    engine.seek(std::numeric_limits<double>::infinity());
    for (const auto position : engine.getNormalisedPositions())
        require(std::isfinite(position), "invalid seek is sanitised");

    float samples[] { 123.0f, 0.25f, 0.25f, 0.25f, 123.0f };
    float* channel = samples + 1;
    engine = engineFor(single, oneVoice());
    engine.process(&channel, 1, 3, true);
    near(samples[0], 123.0, "render leaves leading guard untouched");
    near(samples[4], 123.0, "render leaves trailing guard untouched");
    for (int i = 1; i <= 3; ++i)
        near(samples[i], 1.0, "add mode mixes rather than clearing");
    engine.process(nullptr, 0, 0);
    float* missing[] { nullptr, nullptr };
    engine.process(missing, 2, 8);

    mode3::Clip enormous { 8.0, { { std::numeric_limits<float>::max() } } };
    settings = mode3::VoiceSettings {};
    for (auto& voice : settings)
        voice.gain = 4.0f;
    engine = engineFor(enormous, settings);
    for (const auto sample : renderMono(engine, 4))
        require(std::isfinite(sample), "overflowing mix is kept finite");
}

void pitchRatiosAndSemitoneMode()
{
    near(mode3::pitchRatioForSemitone(12), 2.0, "octave ratio");
    near(mode3::pitchRatioForSemitone(-12), 0.5, "lower octave ratio");
    near(mode3::pitchRatioForSemitone(7), std::pow(2.0, 7.0 / 12.0), "equal-tempered fifth");
    for (const auto semitones : {-23.875, -7.25, -0.125, 0.375, 7.125, 23.875})
    {
        const auto ratio = mode3::pitchRatioForSemitone(semitones);
        near(12.0 * std::log2(ratio), semitones, "fractional semitones produce unquantised pitch ratios", 1.0e-10);
        near(ratio * mode3::pitchRatioForSemitone(-semitones), 1.0,
             "opposite fractional pitches have reciprocal playback rates", 1.0e-10);
    }
    for (const auto semitones : {-21, -14, 14, 21})
    {
        const auto ratio = std::pow(mode3::pitchRatioForSemitone(7), semitones / 7);
        near(mode3::pitchRatioForSemitone(semitones), ratio,
             "stacked fifths multiply the playback ratio");
    }
    near(mode3::pitchRatioForSemitone(-24.0), 0.25, "continuous range lower endpoint");
    near(mode3::pitchRatioForSemitone(24.0), 4.0, "continuous range upper endpoint");
    for (const auto semitoneMode : {false, true})
    {
        near(mode3::effectivePitchSemitones(-25.25, semitoneMode), -24.0, "effective pitch clamps below range");
        near(mode3::effectivePitchSemitones(25.25, semitoneMode), 24.0, "effective pitch clamps above range");
        for (const auto invalid : {std::numeric_limits<double>::quiet_NaN(),
                                   std::numeric_limits<double>::infinity(),
                                   -std::numeric_limits<double>::infinity()})
            near(mode3::effectivePitchSemitones(invalid, semitoneMode), 0.0, "nonfinite pitch safely falls back to unity");
    }
    near(mode3::effectivePitchSemitones(7.125, false), 7.125, "continuous mode preserves fractions near detents");
    near(mode3::effectivePitchSemitones(-7.625, false), -7.625, "continuous mode preserves negative fractions");
    near(mode3::effectivePitchSemitones(7.125, true), 7.0, "semitone mode rounds down to nearest semitone");
    near(mode3::effectivePitchSemitones(-7.625, true), -8.0, "semitone mode rounds negative values to nearest semitone");
    near(mode3::effectivePitchSemitones(0.5, true), 1.0, "positive half-semitone tie rounds away from zero");
    near(mode3::effectivePitchSemitones(-0.5, true), -1.0, "negative half-semitone tie rounds away from zero");
}

mode3::Clip scrambleClip(int length = 8000, double rate = 8000.0)
{
    mode3::Clip clip { rate, { std::vector<float>(static_cast<std::size_t>(length)) } };
    for (int sample = 0; sample < length; ++sample)
        clip.channels[0][static_cast<std::size_t>(sample)] = static_cast<float>(sample) / static_cast<float>(length);
    return clip;
}

void scrambleBypassAndMix()
{
    const auto clip = scrambleClip();
    const auto drySettings = oneVoice(1.25);
    auto dry = engineFor(clip, drySettings, clip.sampleRate);
    auto settings = drySettings;
    settings[0].scramble = { false, 16, true, 59, 0.8f };
    auto bypassed = engineFor(clip, settings, clip.sampleRate);
    settings[0].scramble.enabled = true;
    settings[0].scramble.mix = 0.0f;
    auto zeroMix = engineFor(clip, settings, clip.sampleRate);
    const auto reference = renderMono(dry, 4000);
    const auto bypass = renderMono(bypassed, 4000);
    const auto zero = renderMono(zeroMix, 4000);
    for (std::size_t sample = 0; sample < reference.size(); ++sample)
    {
        near(bypass[sample], reference[sample], "disabled scramble preserves natural playback", 0.0);
        near(zero[sample], reference[sample], "zero scramble mix preserves natural playback", 0.0);
    }

    settings[0].scramble.mix = 1.0f;
    auto wet = engineFor(clip, settings, clip.sampleRate);
    settings[0].scramble.mix = 0.5f;
    auto half = engineFor(clip, settings, clip.sampleRate);
    dry.seek(750.0);
    wet.seek(750.0);
    half.seek(750.0);
    const auto drySamples = renderMono(dry, 500);
    const auto wetSamples = renderMono(wet, 500);
    const auto mixedSamples = renderMono(half, 500);
    for (std::size_t sample = 0; sample < mixedSamples.size(); ++sample)
        near(mixedSamples[sample], 0.5 * (drySamples[sample] + wetSamples[sample]),
             "scramble mix blends natural and jumped playback");

    // Turning the effect off reveals the natural phase that kept advancing.
    settings[0].scramble.enabled = false;
    half.setParameters(settings, 1.0f, 0.0f);
    renderMono(half, 80); // Includes the five-millisecond bypass ramp.
    dry.seek(1330.0);
    const auto recovered = renderMono(half, 100);
    const auto natural = renderMono(dry, 100);
    for (std::size_t sample = 0; sample < recovered.size(); ++sample)
        near(recovered[sample], natural[sample], "bypass returns to the advancing natural timeline");
}

void independentAndGlobalScramble()
{
    const auto clip = scrambleClip();
    mode3::VoiceSettings settings {};
    settings[0].speed = 1.0;
    settings[1].speed = 0.5;
    settings[2].speed = 2.0;
    settings[2].reverse = true;
    for (auto& voice : settings)
        voice.scramble = { true, 8, false, 3, 1.0f };
    auto local = engineFor(clip, settings, clip.sampleRate);
    bool sawDifferentLocalDestinations = false;
    for (int step = 0; step < 8; ++step)
    {
        local.seek(step * 1000.0);
        const auto positions = local.getNormalisedPositions();
        sawDifferentLocalDestinations = sawDifferentLocalDestinations
                                         || positions[0] != positions[1] || positions[1] != positions[2];
    }
    require(sawDifferentLocalDestinations, "independent voices use independent pattern seeds");

    const mode3::ScrambleSettings global { true, 8, false, 31, 1.0f };
    local.setGlobalScramble(global);
    for (int step = 0; step < 8; ++step)
    {
        local.seek(step * 1000.0);
        const auto positions = local.getNormalisedPositions();
        near(positions[0], positions[1], "global mode shares jump destination across different pitches", 0.0);
        near(positions[0], positions[2], "global mode shares jump destination with reverse head", 0.0);
        const auto before = positions[0];
        renderMono(local, 10);
        const auto after = local.getNormalisedPositions();
        const auto wrapNormalised = [](double x) { x = std::fmod(x, 1.0); return x < 0.0 ? x + 1.0 : x; };
        near(after[0], wrapNormalised(before + 10.0 / 8000.0), "global mode preserves forward speed");
        near(after[1], wrapNormalised(before + 5.0 / 8000.0), "global mode preserves half speed");
        near(after[2], wrapNormalised(before - 20.0 / 8000.0), "global mode preserves reverse double speed");
    }

    // Local patterns survive a temporary global override.
    auto independentReference = engineFor(clip, settings, clip.sampleRate);
    local.setGlobalScramble({});
    local.seek(3456.0);
    independentReference.seek(3456.0);
    const auto restored = renderMono(local, 256);
    const auto expected = renderMono(independentReference, 256);
    for (std::size_t sample = 0; sample < restored.size(); ++sample)
        near(restored[sample], expected[sample], "global bypass restores local scramble settings", 1.0e-6);

    auto one = oneVoice();
    one[0].scramble = { true, 8, false, 7, 1.0f };
    auto oneEnabled = engineFor(clip, one, clip.sampleRate);
    oneEnabled.seek(2250.0);
    const auto positions = oneEnabled.getNormalisedPositions();
    near(positions[1], 2250.0 / 8000.0, "scrambling one head leaves the second natural phase alone");
    near(positions[2], 2250.0 / 8000.0, "scrambling one head leaves the third natural phase alone");
}

void scramblePatternEvolutionAndSeeks()
{
    const auto clip = scrambleClip();
    auto settings = oneVoice(1.25, true);
    settings[0].scramble = { true, 8, false, 11, 1.0f };
    auto pattern = engineFor(clip, settings, clip.sampleRate);
    const auto patternSamples = renderMono(pattern, 16000);
    for (std::size_t sample = 0; sample < 8000; ++sample)
        near(patternSamples[sample], patternSamples[sample + 8000],
             "pattern repeats once per neutral loop despite pitch and reverse", 1.0e-6);
    settings[0].scramble.evolve = true;
    auto evolving = engineFor(clip, settings, clip.sampleRate);
    const auto evolvingSamples = renderMono(evolving, 16000);
    bool changed = false;
    for (std::size_t sample = 0; sample < 8000; ++sample)
        changed = changed || std::abs(evolvingSamples[sample] - evolvingSamples[sample + 8000]) > 0.01f;
    require(changed, "evolve mode generates new destinations on later loops");

    // A noninteger grid period exercises boundaries between output samples and
    // seeking into the middle of a reconstructed outgoing/incoming crossfade.
    const auto fractionalClip = scrambleClip(997, 48000.0);
    settings[0].scramble = { true, 8, true, 723, 1.0f };
    auto whole = engineFor(fractionalClip, settings, 44100.0);
    auto split = engineFor(fractionalClip, settings, 44100.0);
    const auto reference = renderMono(whole, 2048);
    std::vector<float> actual(2048);
    int offset = 0;
    for (const auto count : {1, 17, 256, 3, 511, 1260})
    {
        split.setParameters(settings, 1.0f, 0.0f);
        float* channel = actual.data() + offset;
        split.process(&channel, 1, count);
        offset += count;
    }
    for (std::size_t sample = 0; sample < actual.size(); ++sample)
        near(actual[sample], reference[sample], "scramble is invariant to host block size", 1.0e-6);

    for (const auto seekSample : {123, 461, 1000, 1850})
    {
        split.seek(seekSample);
        const auto seeked = renderMono(split, 128);
        for (std::size_t sample = 0; sample < seeked.size(); ++sample)
            near(seeked[sample], reference[static_cast<std::size_t>(seekSample) + sample],
                 "seek reconstructs scrambled phase and jump crossfade", 1.0e-5);
    }
    split.seek(-12345.0);
    whole.seek(-12345.0);
    const auto negative = renderMono(split, 512);
    const auto negativeReference = renderMono(whole, 512);
    for (std::size_t sample = 0; sample < negative.size(); ++sample)
        near(negative[sample], negativeReference[sample], "negative timeline scramble is deterministic", 1.0e-6);
    settings[0].scramble.seed += 1;
    split.setParameters(settings, 1.0f, 0.0f);
    split.seek(0.0);
    const auto reseeded = renderMono(split, 1024);
    bool seedChangedAudio = false;
    for (std::size_t sample = 0; sample < reseeded.size(); ++sample)
        seedChangedAudio = seedChangedAudio || std::abs(reseeded[sample] - reference[sample]) > 0.01f;
    require(seedChangedAudio, "new seed selects a new repeatable arrangement");
}

void scrambleSeamsAndSafety()
{
    auto clip = scrambleClip();
    for (std::size_t sample = 0; sample < clip.channels[0].size(); ++sample)
        clip.channels[0][sample] = static_cast<float>((sample / 1000) % 2);
    auto settings = oneVoice(0.0);
    settings[0].scramble = { true, 8, true, 79, 1.0f };
    auto engine = engineFor(clip, settings, clip.sampleRate);
    const auto samples = renderMono(engine, 16000);
    double largestStep = 0.0;
    for (std::size_t sample = 1; sample < samples.size(); ++sample)
        largestStep = std::max(largestStep, static_cast<double>(std::abs(samples[sample] - samples[sample - 1])));
    require(largestStep > 0.0 && largestStep < 0.06, "jump crossfades soften discontinuous destination changes");

    for (const auto length : {1, 2, 3, 7})
    {
        const auto tiny = scrambleClip(length, 44100.0);
        settings[0].speed = 4.0;
        settings[0].reverse = true;
        settings[0].scramble.slices = 32;
        auto tinyEngine = engineFor(tiny, settings, 48000.0);
        tinyEngine.seek(-1000000.0);
        for (const auto sample : renderMono(tinyEngine, 100))
            require(std::isfinite(sample), "tiny reversed scrambled clips remain finite");
        for (const auto position : tinyEngine.getNormalisedPositions())
            require(std::isfinite(position) && position >= 0.0 && position < 1.0,
                    "tiny scrambled playheads stay in range");
    }
    settings[0].scramble.slices = -123;
    settings[0].scramble.mix = std::numeric_limits<float>::quiet_NaN();
    engine = engineFor(clip, settings, clip.sampleRate);
    engine.seek(std::numeric_limits<double>::max());
    for (const auto sample : renderMono(engine, 100))
        require(std::isfinite(sample), "invalid scramble parameters and extreme seek remain finite");

    mode3::Clip stereo { 8000.0, { std::vector<float>(8000, 0.3f), std::vector<float>(8000, -0.15f) } };
    settings = oneVoice(2.0, true);
    settings[0].scramble = { true, 16, true, 7, 1.0f };
    auto stereoEngine = engineFor(stereo, settings, 8000.0);
    std::vector<float> left(4000), right(4000);
    float* output[] { left.data(), right.data() };
    stereoEngine.process(output, 2, static_cast<int>(left.size()));
    for (std::size_t sample = 0; sample < left.size(); ++sample)
    {
        near(left[sample], 0.3, "scramble crossfade has unity gain for correlated samples");
        near(right[sample], -0.15, "scramble preserves stereo polarity and balance");
    }

    // A filter on a muted head must not alter another head's audio.
    settings = oneVoice();
    auto unaffected = engineFor(clip, settings, clip.sampleRate);
    settings[1].filter = { true, -0.8f, 0.5f, 0.0f };
    auto mutedFilter = engineFor(clip, settings, clip.sampleRate);
    const auto clean = renderMono(unaffected, 1024);
    const auto withMutedFilter = renderMono(mutedFilter, 1024);
    for (std::size_t sample = 0; sample < clean.size(); ++sample)
        near(withMutedFilter[sample], clean[sample], "per-head filter does not process other heads", 0.0);
}
}

int main()
{
    forwardReverseAndInterpolation();
    sampleRatesAndTrim();
    independentVoicesAndPanning();
    blockBoundariesAndSeeking();
    fadeAndSmoothing();
    edgeCases();
    pitchRatiosAndSemitoneMode();
    scrambleBypassAndMix();
    independentAndGlobalScramble();
    scramblePatternEvolutionAndSeeks();
    scrambleSeamsAndSafety();
    std::cout << "LoopEngine: " << checks << " checks passed\n";
}
