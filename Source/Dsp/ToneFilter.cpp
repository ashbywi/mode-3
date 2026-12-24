#include "ToneFilter.h"

#include <algorithm>
#include <cmath>

namespace mode3
{
namespace
{
constexpr double pi = 3.1415926535897932384626433832795;

double bounded(double value, double low, double high, double fallback) noexcept
{
    return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
}
}

void ToneFilter::Ramp::set(double newTarget, int length) noexcept
{
    if (newTarget == target)
        return;
    target = newTarget;
    remaining = std::max(1, length);
    increment = (target - value) / remaining;
}

double ToneFilter::Ramp::next() noexcept
{
    if (remaining > 0)
    {
        value += increment;
        if (--remaining == 0)
            value = target;
    }
    return value;
}

void ToneFilter::Ramp::snap() noexcept
{
    value = target;
    remaining = 0;
    increment = 0.0;
}

void ToneFilter::prepare(double rate) noexcept
{
    sampleRate = bounded(rate, 1.0, 768000.0, 44100.0);
    smoothingSamples = std::max(1, static_cast<int>(std::round(sampleRate * 0.008)));
    reset();
}

void ToneFilter::setParameters(const FilterSettings& settings) noexcept
{
    tone.set(bounded(settings.tone, -1.0, 1.0, 0.0), smoothingSamples);
    resonance.set(bounded(settings.resonance, 0.0, 1.0, 0.15), smoothingSamples);
    drive.set(bounded(settings.drive, 0.0, 1.0, 0.0), smoothingSamples);
    enabled.set(settings.enabled ? 1.0 : 0.0, smoothingSamples);
}

void ToneFilter::reset() noexcept
{
    state = {};
    tone.snap();
    resonance.snap();
    drive.snap();
    enabled.snap();
    lastTone = 2.0;
    lastResonance = lastDrive = -1.0;
    updateCoefficients(tone.value, resonance.value, drive.value);
}

void ToneFilter::updateCoefficients(double toneValue, double resonanceValue, double driveValue) noexcept
{
    if (toneValue != lastTone || resonanceValue != lastResonance)
    {
        highPass = toneValue > 0.0;
        double cutoff;
        if (highPass)
        {
            const auto highest = std::min(6000.0, sampleRate * 0.4);
            const auto lowest = std::min(25.0, highest * 0.01);
            cutoff = lowest * std::pow(highest / lowest, toneValue);
        }
        else
        {
            const auto highest = std::min(20000.0, sampleRate * 0.45);
            const auto lowest = std::min(180.0, highest * 0.05);
            cutoff = highest * std::pow(lowest / highest, -toneValue);
        }
        const auto q = 0.5 * std::pow(8.0, resonanceValue);
        damping = 1.0 / q;
        g = std::tan(pi * cutoff / sampleRate);
        denominator = 1.0 / (1.0 + g * (g + damping));
        lastTone = toneValue;
        lastResonance = resonanceValue;
    }
    if (driveValue != lastDrive)
    {
        driveMix = driveValue;
        driveGain = 1.0 + 3.0 * driveValue;
        driveCompensation = 1.0 / std::sqrt(driveGain);
        lastDrive = driveValue;
    }
}

double ToneFilter::filterSample(double input, State& history) noexcept
{
    if (! std::isfinite(input))
        input = 0.0;
    if (driveMix > 0.0)
    {
        const auto saturated = std::tanh(input * driveGain) * driveCompensation;
        input += driveMix * (saturated - input);
    }

    // Solve both trapezoidal integrators together. Using the simultaneous
    // solution keeps high cutoff and resonance stable without extra substeps.
    const auto firstOutput = (history.first + g * (input - history.second)) * denominator;
    const auto lowOutput = history.second + g * firstOutput;
    history.first = 2.0 * firstOutput - history.first;
    history.second = 2.0 * lowOutput - history.second;
    if (std::abs(history.first) < 1.0e-24) history.first = 0.0;
    if (std::abs(history.second) < 1.0e-24) history.second = 0.0;
    const auto output = highPass ? input - damping * firstOutput - lowOutput : lowOutput;
    if (! std::isfinite(output))
    {
        history = {};
        return 0.0;
    }
    return output;
}

void ToneFilter::process(float& left, float& right) noexcept
{
    const auto toneValue = tone.next();
    updateCoefficients(toneValue, resonance.next(), drive.next());
    const auto distance = std::min(1.0, std::abs(toneValue) / 0.08);
    // The smooth neutral transition masks the LP/HP topology switch. It is
    // exactly dry at zero, rather than a nearly-open filter with residual tone.
    const auto wet = enabled.next() * distance * distance * (3.0 - 2.0 * distance);
    if (wet <= 0.0)
    {
        state = {};
        return; // Preserve dry sample bits, including signed zero.
    }
    const auto filteredLeft = filterSample(left, state[0]);
    const auto filteredRight = filterSample(right, state[1]);
    const auto dryLeft = std::isfinite(left) ? static_cast<double>(left) : 0.0;
    const auto dryRight = std::isfinite(right) ? static_cast<double>(right) : 0.0;
    left = static_cast<float>(dryLeft + wet * (filteredLeft - dryLeft));
    right = static_cast<float>(dryRight + wet * (filteredRight - dryRight));
}
}
