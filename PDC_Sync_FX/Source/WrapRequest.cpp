#include "WrapRequest.h"

namespace pdcsync::wrap
{
juce::File folder()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
        .getChildFile ("Application Support/PDC Sync");
}

std::optional<Request> claim (const juce::File& dir, juce::int64 maxAgeMs)
{
    const auto file = dir.getChildFile ("wrap_request.json");
    if (! file.existsAsFile())
        return std::nullopt;
    const auto age = juce::Time::getCurrentTime().toMilliseconds() - file.getLastModificationTime().toMilliseconds();
    if (age > maxAgeMs)
        return std::nullopt;

    const auto taken = dir.getChildFile ("wrap_request.taken." + juce::String (juce::Random::getSystemRandom().nextInt64()) + ".json");
    if (! file.moveFileTo (taken))
        return std::nullopt;    // another PDC Sync was first
    const auto json = juce::JSON::parse (taken.loadFileAsString());
    taken.deleteFile();

    Request r;
    r.id = json["id"].toString();
    r.name = json["name"].toString();
    r.format = json["format"].toString();
    if (r.id.isEmpty() || r.name.isEmpty())
        return std::nullopt;
    if (auto* list = json["params"].getArray())
        for (const auto& p : *list)
            r.params.push_back ({ p["name"].toString(), (double) p["value"], (double) p["min"], (double) p["max"] });
    return r;
}

void writeResult (const juce::File& dir, const juce::String& id, bool ok, const juce::String& message)
{
    auto* obj = new juce::DynamicObject();
    obj->setProperty ("id", id);
    obj->setProperty ("ok", ok);
    obj->setProperty ("message", message);
    dir.createDirectory();
    const auto tmp = dir.getChildFile ("wrap_result.tmp");
    if (tmp.replaceWithText (juce::JSON::toString (juce::var (obj))))
        tmp.moveFileTo (dir.getChildFile ("wrap_result.json"));
}

static juce::String plain (const juce::String& s)
{
    return s.toLowerCase().retainCharacters ("abcdefghijklmnopqrstuvwxyz0123456789");
}

const PluginChoice* pickPlugin (const std::vector<PluginChoice>& choices, const juce::String& name, const juce::String& format)
{
    const juce::StringArray order { format, "VST3", "AudioUnit" };
    for (const auto& same : { std::function<bool (const juce::String&)> ([&] (const juce::String& n) { return n.equalsIgnoreCase (name.trim()); }),
                              std::function<bool (const juce::String&)> ([&] (const juce::String& n) { return plain (n) == plain (name) && plain (n).isNotEmpty(); }) })
        for (const auto& f : order)
        {
            if (f.isEmpty())
                continue;
            for (const auto& c : choices)
                if (c.format == f && same (c.name))
                    return &c;
        }
    return nullptr;
}

int applyParams (juce::AudioProcessor& inner, const std::vector<Param>& params)
{
    const auto& innerParams = inner.getParameters();
    std::vector<bool> used ((size_t) innerParams.size(), false);
    int count = 0;
    for (const auto& p : params)
    {
        if (p.name.isEmpty() || p.name == "Device On" || p.max <= p.min)
            continue;
        for (int i = 0; i < innerParams.size(); ++i)
        {
            if (used[(size_t) i] || innerParams[i]->getName (1024).trim() != p.name.trim())
                continue;
            used[(size_t) i] = true;
            const auto norm = (float) juce::jlimit (0.0, 1.0, (p.value - p.min) / (p.max - p.min));
            if (std::abs (innerParams[i]->getValue() - norm) > 1.0e-6f)
                innerParams[i]->setValueNotifyingHost (norm);   // the slots follow through the listener
            ++count;
            break;
        }
    }
    return count;
}
}
