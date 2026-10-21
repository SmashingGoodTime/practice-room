#pragma once
#include <juce_core/juce_core.h>
namespace pr
{
// An explicit override supports portable installations and isolated test runs.
inline juce::File dataDirectory()
{
    const auto overridePath = juce::SystemStats::getEnvironmentVariable ("PRACTICE_ROOM_DATA", {});
    if (overridePath.isNotEmpty() && juce::File::isAbsolutePath (overridePath))
        return juce::File (overridePath);
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
        .getChildFile ("PracticeRoom");
}
}
