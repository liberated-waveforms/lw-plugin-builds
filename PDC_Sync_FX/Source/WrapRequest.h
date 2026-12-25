// The hand-off from the Live 13 extension (live_extension/): its "Delay Compensate" entry writes a request with the
// plugin's name and parameter values, then inserts a PDC Sync. The new PDC Sync takes the request, loads that
// plugin inside itself, sets the parameters and writes a result the extension waits for.
#pragma once
#include "PluginList.h"
#include <optional>

namespace pdcsync::wrap
{
struct Param
{
    juce::String name;
    double value = 0, min = 0, max = 1;
};

struct Request
{
    juce::String id;
    juce::String name;      // Live's name for the device: the plugin's name unless it was renamed
    juce::String format;    // "AudioUnit" when Live says it is an AU, else empty
    std::vector<Param> params;
};

/** ~/Library/Application Support/PDC Sync */
juce::File folder();

/** Takes wrap_request.json from the folder when it was written less than maxAgeMs ago. It is renamed first, so
    only one PDC Sync gets it. */
std::optional<Request> claim (const juce::File& dir, juce::int64 maxAgeMs);

/** Writes wrap_result.json (via a temporary file, so the reader never sees half of it). */
void writeResult (const juce::File& dir, const juce::String& id, bool ok, const juce::String& message);

/** The installed plugin with that name: the format asked for first, then VST3, then AU. Compares case-blind,
    then on letters and digits only. nullptr when none matches. */
const PluginChoice* pickPlugin (const std::vector<PluginChoice>&, const juce::String& name, const juce::String& format);

/** Sets each inner parameter whose name matches one in the request (in order, each used once), scaled from Live's
    range to 0..1. "Device On" is skipped. Returns how many were set. */
int applyParams (juce::AudioProcessor& inner, const std::vector<Param>&);
}
