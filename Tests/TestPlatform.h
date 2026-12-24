#pragma once

#include <JuceHeader.h>
#include <cstdlib>

namespace mode3::test
{
// Exercise the format delivered on each platform while sharing the same
// processor, state, rendering, and ARA integration regression coverage.
#if JUCE_MAC
inline const auto hostedWrapper = std::getenv("MODE3_TEST_VST3") != nullptr
    ? juce::AudioProcessor::wrapperType_VST3
    : juce::AudioProcessor::wrapperType_AudioUnit;
#else
inline constexpr auto hostedWrapper = juce::AudioProcessor::wrapperType_VST3;
#endif
}
