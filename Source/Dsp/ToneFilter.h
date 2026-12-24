#pragma once

#include <array>

namespace mode3
{
struct FilterSettings
{
    bool enabled = false;
    float tone = 0.0f;       // -1: dark low-pass; 0: dry; +1: thin high-pass.
    float resonance = 0.15f; // Maps to Q = 0.5 .. 4.0.
    float drive = 0.0f;     // Compensated soft saturation before the filter.
};

// An original stereo TPT state-variable filter. No allocation, shared audio
// state, or JUCE dependency. Controls settle in 8 ms; centre and disabled modes
// become exactly dry, including when drive is enabled. Nonlinearity is not
// oversampled. This is an analog-inspired effect, not a hardware emulation.
class ToneFilter
{
public:
    void prepare(double sampleRate) noexcept;
    void setParameters(const FilterSettings&) noexcept;
    // Clear filter history and snap controls to their requested values so seeks
    // do not inherit a previous passage's ringing or unfinished automation ramp.
    void reset() noexcept;
    void process(float& left, float& right) noexcept;

private:
    struct Ramp
    {
        double value = 0.0, target = 0.0, increment = 0.0;
        int remaining = 0;
        void set(double, int) noexcept;
        double next() noexcept;
        void snap() noexcept;
    };
    struct State { double first = 0.0, second = 0.0; };
    void updateCoefficients(double tone, double resonance, double drive) noexcept;
    double filterSample(double input, State&) noexcept;

    double sampleRate = 44100.0;
    int smoothingSamples = 353;
    Ramp tone, resonance { 0.15, 0.15, 0.0, 0 }, drive, enabled;
    std::array<State, 2> state {};
    double lastTone = 2.0, lastResonance = -1.0, lastDrive = -1.0;
    double g = 1.0, damping = 1.0, denominator = 1.0;
    double driveGain = 1.0, driveCompensation = 1.0, driveMix = 0.0;
    bool highPass = false;
};
}
