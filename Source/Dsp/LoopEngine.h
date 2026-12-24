#pragma once

#include "ToneFilter.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace mode3
{
// PCM must remain immutable and alive while the engine uses it. The caller owns
// synchronisation between the audio callback and clip/parameter replacement.
struct Clip
{
    double sampleRate = 44100.0;
    std::vector<std::vector<float>> channels;
};

struct ScrambleSettings
{
    bool enabled = false;
    int slices = 8; // 2, 4, 8, 16, or 32 equal divisions of the loop at 1x.
    bool evolve = false; // Pattern repeats each neutral loop; Evolve keeps changing.
    std::uint32_t seed = 1;
    float mix = 1.0f;
};

struct VoiceParameters
{
    double speed = 1.0; // Magnitude, in source-rate multiples. Reverse sets the sign.
    bool reverse = false;
    float gain = 0.33f;
    float pan = 0.0f; // -1 left, 0 centre, +1 right.
    ScrambleSettings scramble {};
    FilterSettings filter {};
};

using VoiceSettings = std::array<VoiceParameters, 3>;

// Pitch is stored continuously; whole-semitone mode changes only playback.
double effectivePitchSemitones(double rawSemitones, bool wholeSemitones) noexcept;
double pitchRatioForSemitone(double semitones) noexcept;

// A small, allocation-free render engine. Linear interpolation is intentionally
// simple: it is NOT an anti-aliasing filter when playing faster than 1x.
class LoopEngine
{
public:
    void prepare(double outputSampleRate) noexcept;
    // Source times are rounded to the nearest source frame and clamped to the
    // available PCM. A negative duration means the remainder of the source.
    void setClip(const Clip*, double sourceStartSeconds = 0.0,
                 double sourceDurationSeconds = -1.0) noexcept;
    void setParameters(const VoiceSettings&, float masterGain = 1.0f,
                       float edgeFadeMs = 5.0f) noexcept;
    // Enabled global scrambling temporarily overrides all three local settings.
    // The clock is the trimmed loop's duration at 1x, independent of pitch.
    void setGlobalScramble(const ScrambleSettings&) noexcept;
    void seek(double elapsedOutputSamples) noexcept;

    // Writes mono or stereo. Channels after the first two are cleared unless
    // add=true. Stereo inputs retain their stereo image with balance controls;
    // mono inputs use equal-power panning. No limiter is applied.
    void process(float* const* output, int outputChannels, int numSamples,
                 bool add = false) noexcept;
    std::array<double, 3> getNormalisedPositions() const noexcept;

private:
    struct Ramp
    {
        double value = 0.0, target = 0.0, increment = 0.0;
        int remaining = 0;
        void set(double newTarget, int samples, bool snap) noexcept;
        void reset() noexcept;
        double next() noexcept;
    };

    struct GridPosition
    {
        std::int64_t step = 0;
        double age = 0.0, period = 1.0;
        bool valid = false;
    };

    struct ScrambleState
    {
        ScrambleSettings settings;
        std::int64_t step = 0;
        double position = 0.0, outgoingPosition = 0.0;
        double fadeElapsed = 0.0, fadeLength = 1.0;
        bool initialised = false;
    };

    static double wrap(double position, double length) noexcept;
    static ScrambleSettings sanitiseScramble(ScrambleSettings) noexcept;
    ScrambleSettings effectiveScramble(std::size_t voice) const noexcept;
    GridPosition gridPosition(const ScrambleSettings&) const noexcept;
    double destination(const ScrambleSettings&, std::int64_t step) const noexcept;
    void updateScrambleTargets(bool snap) noexcept;
    void updateScramblePosition(std::size_t voice, double rate) noexcept;
    double scrambledSample(std::size_t voice, std::size_t channel) const noexcept;
    float read(std::size_t channel, double position) const noexcept;
    double fade(double position) const noexcept;
    double framesPerOutputSample() const noexcept;
    void snapRamps() noexcept;

    const Clip* clip = nullptr;
    std::size_t startFrame = 0, frameCount = 0, channelCount = 0;
    double outputRate = 44100.0, fadeMilliseconds = 5.0;
    int rampLength = 221;
    bool parametersSet = false;
    long double elapsedSamples = 0.0;
    std::array<double, 3> positions {};
    std::array<Ramp, 3> rates {}, gains {}, pans {};
    std::array<Ramp, 3> scrambleMix {};
    std::array<ScrambleSettings, 3> localScramble {};
    ScrambleSettings globalScramble;
    std::array<ScrambleState, 3> scrambleStates {};
    std::array<ToneFilter, 3> filters;
    Ramp master;
};
}
