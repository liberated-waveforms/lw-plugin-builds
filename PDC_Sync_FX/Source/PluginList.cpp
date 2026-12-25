#include "PluginList.h"

namespace pdcsync
{
std::vector<PluginChoice> findInstalledEffects (juce::AudioPluginFormatManager& formats)
{
    std::vector<PluginChoice> out;
    for (auto* format : formats.getFormats())
    {
        const auto formatName = format->getName();
        const auto ids = format->searchPathsForPlugins (format->getDefaultLocationsToSearch(), true, false);
        for (const auto& id : ids)
        {
            PluginChoice c { formatName, id, {}, {} };
            if (formatName == "VST3")
            {
                const juce::File f (id);
                if (f.getFileNameWithoutExtension().startsWithIgnoreCase ("PDC Sync"))
                    continue;
                c.name = f.getFileNameWithoutExtension();
            }
            else if (formatName == "AudioUnit")
            {
                // "AudioUnit:Effects/aufx,Pdcs,Lwfm": keep effects and MIDI-controlled effects, skip ourselves
                if (! (id.contains ("/aufx,") || id.contains ("/aumf,")) || id.endsWith (",Pdcs,Lwfm"))
                    continue;
                const auto full = format->getNameOfPluginFromIdentifier (id);   // "Maker: Name"
                c.maker = full.upToFirstOccurrenceOf (":", false, false).trim();
                c.name = full.contains (":") ? full.fromFirstOccurrenceOf (":", false, false).trim() : full;
            }
            else
            {
                continue;
            }
            if (c.name.isNotEmpty())
                out.push_back (std::move (c));
        }
    }
    std::sort (out.begin(), out.end(), [] (const auto& a, const auto& b)
               { return a.name.compareNatural (b.name) < 0; });
    return out;
}
}
