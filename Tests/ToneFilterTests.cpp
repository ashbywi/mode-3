#include "Dsp/ToneFilter.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace
{
constexpr double pi = 3.14159265358979323846;
int checks = 0;

void require(bool condition, const std::string& message)
{
    ++checks;
    if (! condition)
    {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

mode3::ToneFilter configured(mode3::FilterSettings settings, double rate = 48000.0)
{
    mode3::ToneFilter filter;
    filter.prepare(rate);
    filter.setParameters(settings);
    filter.reset();
    return filter;
}

double sineGain(mode3::FilterSettings settings, double frequency, double rate = 48000.0)
{
    auto filter = configured(settings, rate);
    double inputEnergy = 0.0, outputEnergy = 0.0;
    for (int i = 0; i < 16000; ++i)
    {
        const auto input = static_cast<float>(0.2 * std::sin(2.0 * pi * frequency * i / rate));
        float left = input, right = input;
        filter.process(left, right);
        if (i >= 4000)
        {
            inputEnergy += input * input;
            outputEnergy += left * left;
        }
    }
    return std::sqrt(outputEnergy / inputEnergy);
}

void exactBypass()
{
    for (const auto settings : { mode3::FilterSettings{},
                                mode3::FilterSettings{false, -1.0f, 1.0f, 1.0f},
                                mode3::FilterSettings{true, 0.0f, 1.0f, 1.0f} })
    {
        auto filter = configured(settings);
        for (int i = 0; i < 4096; ++i)
        {
            const auto originalLeft = static_cast<float>(std::sin(i * 0.17));
            const auto originalRight = i % 2 == 0 ? -0.0f : originalLeft * -0.25f;
            float left = originalLeft, right = originalRight;
            filter.process(left, right);
            require(std::memcmp(&left, &originalLeft, sizeof(float)) == 0
                    && std::memcmp(&right, &originalRight, sizeof(float)) == 0,
                    "disabled or centred filter preserves dry sample bits");
        }
    }
}

void musicalResponse()
{
    const auto lowPassLow = sineGain({true, -1.0f, 0.15f, 0.0f}, 60.0);
    const auto lowPassHigh = sineGain({true, -1.0f, 0.15f, 0.0f}, 6000.0);
    require(lowPassLow > 0.85 && lowPassLow < 1.15, "dark setting retains low-frequency body");
    require(lowPassHigh < lowPassLow * 0.01, "low-pass strongly removes high frequencies");

    const auto highPassLow = sineGain({true, 1.0f, 0.15f, 0.0f}, 100.0);
    const auto highPassHigh = sineGain({true, 1.0f, 0.15f, 0.0f}, 14000.0);
    require(highPassHigh > 0.85 && highPassHigh < 1.15, "high-pass retains high frequencies");
    require(highPassLow < highPassHigh * 0.01, "high-pass strongly removes bass");

    const auto restrained = sineGain({true, -1.0f, 0.0f, 0.0f}, 180.0);
    const auto resonant = sineGain({true, -1.0f, 1.0f, 0.0f}, 180.0);
    require(resonant > restrained * 4.0 && resonant < 4.1,
            "resonance creates a controlled musical peak around cutoff");

    const auto rate48 = sineGain({true, -0.5f, 0.15f, 0.0f}, 1000.0, 48000.0);
    const auto rate96 = sineGain({true, -0.5f, 0.15f, 0.0f}, 1000.0, 96000.0);
    require(std::abs(rate48 - rate96) < 0.03, "cutoff remains musically consistent across sample rates");
}

void stereoAndReset()
{
    auto filter = configured({true, -0.55f, 0.85f, 0.4f});
    std::array<float, 300> first {};
    for (std::size_t i = 0; i < first.size(); ++i)
    {
        float left = i == 0 ? 0.8f : 0.0f, right = 0.0f;
        filter.process(left, right);
        first[i] = left;
        require(right == 0.0f, "left impulse never leaks into independent right state");
    }
    filter.reset();
    for (std::size_t i = 0; i < first.size(); ++i)
    {
        float left = i == 0 ? 0.8f : 0.0f, right = 0.0f;
        filter.process(left, right);
        require(left == first[i], "reset gives identical repeatable impulse response");
    }
    filter.reset();
    for (int i = 0; i < 500; ++i)
    {
        float left = 0.0f, right = 0.0f;
        filter.process(left, right);
        require(left == 0.0f && right == 0.0f, "reset removes previous filter ringing");
    }
}

void drive()
{
    auto clean = configured({true, -0.1f, 0.0f, 0.0f});
    auto warm = configured({true, -0.1f, 0.0f, 1.0f});
    double difference = 0.0;
    float peak = 0.0f;
    for (int i = 0; i < 12000; ++i)
    {
        const auto input = static_cast<float>(0.8 * std::sin(2.0 * pi * 997.0 * i / 48000.0));
        float leftClean = input, rightClean = input, leftWarm = input, rightWarm = input;
        clean.process(leftClean, rightClean);
        warm.process(leftWarm, rightWarm);
        if (i > 1000)
        {
            difference += (leftClean - leftWarm) * (leftClean - leftWarm);
            peak = std::max(peak, std::abs(leftWarm));
        }
        require(leftWarm == rightWarm, "identical stereo inputs have identical saturation");
    }
    require(std::sqrt(difference / 10999.0) > 0.08, "drive audibly reshapes the signal");
    require(peak > 0.3f && peak < 0.65f, "drive compensation restrains saturated peaks");
}

void smoothControls()
{
    auto filter = configured({false, -1.0f, 0.15f, 0.0f});
    filter.setParameters({true, -1.0f, 0.15f, 0.0f});
    float first = 0.5f, right = 0.5f;
    filter.process(first, right);
    require(std::abs(first - 0.5f) < 0.01f, "enabling begins with a smooth dry-to-wet transition");
    for (int i = 1; i < 1000; ++i)
    {
        float left = (i % 2 == 0) ? 0.5f : -0.5f;
        right = left;
        filter.process(left, right);
        if (i == 999)
            require(std::abs(left) < 0.02f, "enabled low-pass settles after smoothing");
    }

    filter.setParameters({false, -1.0f, 0.15f, 0.0f});
    first = right = 0.5f;
    filter.process(first, right);
    require(std::abs(first) < 0.02f, "bypass does not jump instantly back to dry");
    for (int i = 0; i < 1000; ++i)
    {
        float left = (i % 2 == 0) ? 0.5f : -0.5f;
        const float original = left;
        right = -left;
        filter.process(left, right);
        if (i > 500)
            require(left == original && right == -original, "bypass becomes exactly dry after its ramp");
    }

    filter = configured({true, -1.0f, 0.15f, 0.0f});
    for (int i = 0; i < 4000; ++i)
    {
        float left = 0.2f;
        right = left;
        filter.process(left, right);
    }
    filter.setParameters({true, 1.0f, 0.9f, 1.0f});
    first = right = 0.2f;
    filter.process(first, right);
    require(std::abs(first - 0.2f) < 0.025f, "large tone, drive and resonance changes are smoothed");
}

void stability()
{
    const std::array<double, 9> rates {1.0, 100.0, 8000.0, 22050.0, 44100.0,
                                      48000.0, 96000.0, 192000.0, 768000.0};
    for (const auto rate : rates)
    {
        for (const auto tone : {-1.0f, -0.5f, -0.01f, 0.0f, 0.01f, 0.5f, 1.0f})
        {
            auto filter = configured({true, tone, 1.0f, 1.0f}, rate);
            for (int i = 0; i < 5000; ++i)
            {
                float left = static_cast<float>(std::sin(i * 0.67) * 2.0);
                float right = i < 100 ? 1.0f : 0.0f;
                filter.process(left, right);
                require(std::isfinite(left) && std::isfinite(right)
                        && std::abs(left) < 20.0f && std::abs(right) < 20.0f,
                        "extreme cutoff, resonance and sample rate remain bounded");
            }
        }
    }
    auto filter = configured({true, -0.7f, 0.9f, 0.0f});
    for (int i = 0; i < 50000; ++i)
    {
        if (i % 113 == 0)
        {
            const float sign = (i / 113) % 2 == 0 ? 1.0f : -1.0f;
            filter.setParameters({true, sign, 1.0f, (i / 113) % 3 == 0 ? 1.0f : 0.0f});
        }
        float left = static_cast<float>(std::sin(i * 0.27)), right = -left;
        filter.process(left, right);
        require(std::isfinite(left) && std::isfinite(right) && std::abs(left) < 20.0f,
                "repeated modulation through the neutral point stays stable");
    }
    filter.prepare(std::numeric_limits<double>::quiet_NaN());
    filter.setParameters({true, std::numeric_limits<float>::quiet_NaN(),
                          std::numeric_limits<float>::infinity(), -1000.0f});
    filter.reset();
    float left = 0.25f, right = -0.5f;
    filter.process(left, right);
    require(left == 0.25f && right == -0.5f, "invalid settings recover to a safe neutral state");
}
}

int main()
{
    exactBypass();
    musicalResponse();
    stereoAndReset();
    drive();
    smoothControls();
    stability();
    std::cout << "ToneFilter: " << checks << " checks passed\n";
}
