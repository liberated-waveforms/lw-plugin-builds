// The picker's list: VST3 bundles and AU effects on this Mac, found without loading any of them.
#pragma once
#include <juce_audio_processors/juce_audio_processors.h>

namespace pdcsync
{
struct PluginChoice
{
    juce::String format;            // "VST3" or "AudioUnit"
    juce::String fileOrIdentifier;  // bundle path, or the AU identifier string
    juce::String name;              // what the menu shows
    juce::String maker;             // AU manufacturer, empty for VST3 (known only after loading)
};

/** VST3 bundles in the standard folders and AU effects (aufx, aumf) registered with macOS, sorted by name.
    PDC Sync itself is left out. Message thread. */
std::vector<PluginChoice> findInstalledEffects (juce::AudioPluginFormatManager&);
}
