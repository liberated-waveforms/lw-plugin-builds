// pdc_sync_timed: does a plugin's sound follow the play head position? Those are the plugins PDC Sync can put back
// in time (tempo-synced LFOs, shapers, gates, step effects). An EQ, a compressor or a delay synced only to the tempo
// sounds the same wherever the play head is, so latency in front of it does not matter.
//
// Reads one request on stdin, what the Live extension reads from Live:
//   {"name": "ShaperBox 3", "format": "" | "AudioUnit", "params": [{name, value, min, max}, ...]}
//   ("path": a .vst3 path or AU id instead of the name, for tests; "list": true prints its parameters first)
// Loads the installed plugin with that name (Source/WrapRequest.h: the same match PDC Sync uses), sets those
// parameter values, and renders the same noise with a playing transport at 120 bpm three times: from beat 0, from
// beat 0.37 and from beat 0 again. Output that changes with the start beat while the two beat-0 renders match means
// the plugin follows the play head. Prints one line:
//   PDCSYNC_TIMED {"timed": true | false | null, "detail": "...", "shift": <difference>, "noise": <difference>}
// null: could not tell (not found, silent, or the output changes between identical renders).
// "position": whether the plugin asks the host for the play head position (beat, bar line, sample on the timeline),
// read from the AU host callbacks (an AU pulls these; a VST3 is handed them, so a VST3 is probed through its AU of the
// same name when one is installed): true | false, or null when there is no AU to ask. A plugin whose pattern is in
// its saved state (ShaperBox's drawn shapes) sounds the same here with flat default shapes but still asks for the beat.
#include <AudioToolbox/AudioToolbox.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include "PluginList.h"
#include "WrapRequest.h"
#include <cstdio>
#include <iostream>
#include <iterator>

using namespace juce;

namespace
{
constexpr double rate = 48000.0, bpm = 120.0, seconds = 2.0;
constexpr int block = 512;
constexpr double shiftBeats = 0.37;    // no note value divides it, so a synced cycle never lines up again
constexpr double limit = 1.0e-3;       // a difference above -60 dB of the output counts

struct Head final : AudioPlayHead
{
    int64 sample = 0;
    Optional<PositionInfo> getPosition() const override
    {
        PositionInfo p;
        const double secs = (double) sample / rate, ppq = secs * bpm / 60.0;
        p.setBpm (bpm);
        p.setTimeSignature (TimeSignature { 4, 4 });
        p.setPpqPosition (ppq);
        p.setPpqPositionOfLastBarStart (std::floor (ppq / 4.0) * 4.0);
        p.setBarCount ((int64) std::floor (ppq / 4.0));
        p.setTimeInSeconds (secs);
        p.setTimeInSamples (sample);
        p.setIsPlaying (true);
        return p;
    }
};

// What an AU asked the host for, through our own host callbacks in place of JUCE's (same answers from Head).
struct Asked
{
    int tempo = 0, beat = 0, downbeat = 0, nextBeat = 0, sample = 0, playing = 0;
    bool position() const { return beat + downbeat + nextBeat + sample > 0; }
};
Asked asked;
const Head* current = nullptr;
std::vector<float> input;     // the noise of the last render, one value per sample (the same on every input channel)
int rendered = 1;             // output channels in the last render
double through = -1;          // how far the output is from the input, relative (diagnosing)

OSStatus beatAndTempo (void*, Float64* outBeat, Float64* outTempo)
{
    const auto p = current->getPosition();
    if (outBeat != nullptr) { ++asked.beat; *outBeat = *p->getPpqPosition(); }
    if (outTempo != nullptr) { ++asked.tempo; *outTempo = *p->getBpm(); }
    return noErr;
}

OSStatus musicalTimeLocation (void*, UInt32* outToNextBeat, Float32* outNum, UInt32* outDen, Float64* outDownbeat)
{
    const auto p = current->getPosition();
    const double ppq = *p->getPpqPosition();
    if (outToNextBeat != nullptr) { ++asked.nextBeat; *outToNextBeat = (UInt32) std::llround ((std::ceil (ppq) - ppq) * 60.0 / bpm * rate); }
    if (outNum != nullptr) *outNum = 4;
    if (outDen != nullptr) *outDen = 4;
    if (outDownbeat != nullptr) { ++asked.downbeat; *outDownbeat = *p->getPpqPositionOfLastBarStart(); }
    return noErr;
}

OSStatus transportState (void*, Boolean* outPlaying, Boolean* outChanged, Float64* outSample, Boolean* outCycling,
                         Float64* outCycleStart, Float64* outCycleEnd)
{
    if (outPlaying != nullptr) { ++asked.playing; *outPlaying = true; }
    if (outChanged != nullptr) *outChanged = false;
    if (outSample != nullptr) { ++asked.sample; *outSample = (Float64) current->sample; }
    if (outCycling != nullptr) *outCycling = false;
    if (outCycleStart != nullptr) *outCycleStart = 0;
    if (outCycleEnd != nullptr) *outCycleEnd = 0;
    return noErr;
}

bool listen (AudioPluginInstance& p)
{
    auto* client = p.getAudioUnitClient();
    if (client == nullptr)
        return false;
    HostCallbackInfo info {};
    info.beatAndTempoProc = beatAndTempo;
    info.musicalTimeLocationProc = musicalTimeLocation;
    info.transportStateProc = transportState;
    return AudioUnitSetProperty (client->getAudioUnitHandle(), kAudioUnitProperty_HostCallbacks,
                                 kAudioUnitScope_Global, 0, &info, sizeof (info)) == noErr;
}

std::vector<float> render (AudioPluginInstance& p, double startBeat)
{
    p.releaseResources();
    p.prepareToPlay (rate, block);
    p.reset();
    Head head;
    head.sample = (int64) std::llround (startBeat * 60.0 / bpm * rate);
    p.setPlayHead (&head);
    current = &head;
    listen (p);

    Random noise (1234);
    input.clear();
    const int ins = jmin (2, p.getMainBusNumInputChannels());
    const int outs = jmax (1, p.getMainBusNumOutputChannels());
    juce::AudioBuffer<float> buf (jmax (1, p.getTotalNumInputChannels(), p.getTotalNumOutputChannels()), block);
    MidiBuffer midi;
    std::vector<float> out;
    for (int n = 0; n < (int) (seconds * rate / block); ++n)
    {
        buf.clear();
        for (int s = 0; s < block; ++s)
        {
            const float x = (noise.nextFloat() * 2.0f - 1.0f) * 0.25f;
            input.push_back (x);
            for (int c = 0; c < ins; ++c)
                buf.setSample (c, s, x);
        }
        p.processBlock (buf, midi);
        midi.clear();
        rendered = jmin (outs, buf.getNumChannels());
        for (int c = 0; c < rendered; ++c)
            out.insert (out.end(), buf.getReadPointer (c), buf.getReadPointer (c) + block);
        head.sample += block;
    }
    p.setPlayHead (nullptr);
    current = nullptr;
    return out;
}

double rms (const std::vector<float>& a)
{
    double sum = 0;
    for (auto x : a)
        sum += (double) x * x;
    return a.empty() ? 0.0 : std::sqrt (sum / (double) a.size());
}

double difference (const std::vector<float>& a, const std::vector<float>& b)
{
    double sum = 0;
    for (size_t i = 0; i < jmin (a.size(), b.size()); ++i)
        sum += ((double) a[i] - b[i]) * ((double) a[i] - b[i]);
    return std::sqrt (sum / (double) jmax ((size_t) 1, a.size())) / jmax (1.0e-12, rms (a));
}

/** Each channel of the output equals the input moved by some delay up to 16384 samples (within -40 dB), past the
    first 0.25 s. The latency a plugin reports is not always the delay it applies (ShaperBox), so the delay is the lag
    where channel 0 matches best. */
bool passesThrough (const std::vector<float>& out)
{
    int latency = 0;
    const auto at = [&] (int t) { return out[(size_t) ((t / block) * rendered * block + t % block)]; };
    const int from = (int) (0.25 * rate), window = 4096;
    double best = -1;
    for (int lag = 0; lag <= 16384 && from + lag + window < (int) input.size(); ++lag)
    {
        double d = 0;
        for (int t = from + lag; t < from + lag + window && (best < 0 || d < best); ++t)
            d += (at (t) - input[(size_t) (t - lag)]) * (at (t) - input[(size_t) (t - lag)]);
        if (best < 0 || d < best)
        {
            best = d;
            latency = lag;
        }
    }
    double diff = 0, level = 0;
    const int n = (int) input.size();
    for (int t = (int) (0.25 * rate) + latency; t < n; ++t)
        for (int c = 0; c < rendered; ++c)
        {
            const size_t i = (size_t) ((t / block) * rendered * block + c * block + t % block);
            if (i >= out.size())
                return false;
            const double x = input[(size_t) (t - latency)], y = out[i];
            diff += (y - x) * (y - x);
            level += x * x;
        }
    through = level > 0 ? std::sqrt (diff / level) : -1;
    return level > 0 && through < 1.0e-2;
}

double outputLevel = -1;   // rms of the first render, in the answer for diagnosing
var position;              // asks for the play head position: true, false, or void (no AU to ask)
var passes;                // output equals the input (after the plugin's latency): true / false
String probedWith;         // the AU that was asked, when it is not the plugin itself

int answer (var timed, const String& detail, double shift = -1, double noise = -1)
{
    auto* o = new DynamicObject();
    o->setProperty ("timed", timed);
    o->setProperty ("detail", detail);
    if (shift >= 0)
        o->setProperty ("shift", shift);
    if (noise >= 0)
        o->setProperty ("noise", noise);
    if (outputLevel >= 0)
        o->setProperty ("level", outputLevel);
    o->setProperty ("position", position);
    o->setProperty ("passes", passes);
    if (through >= 0)
        o->setProperty ("through", through);
    // what the extension does: wrap it, wrap it and keep the original turned off (its saved pattern can't be carried
    // over), leave it, or leave it because this could not tell
    const bool kept = ! timed.isVoid() && ! (bool) timed && (bool) passes && (bool) position;
    o->setProperty ("verdict", timed.isBool() && (bool) timed ? "wrap" : kept ? "wrap_keep" : timed.isBool() ? "leave" : "unknown");
    if (kept)
        o->setProperty ("detail", "passes the audio through unchanged with these parameter values but asks Live for the beat: "
                                  "what it does is in its saved state (drawn shapes, steps), which Live does not show extensions");
    if (probedWith.isNotEmpty())
        o->setProperty ("probed", probedWith);
    std::printf ("PDCSYNC_TIMED %s\n", JSON::toString (var (o), true).toRawUTF8());
    std::fflush (stdout);
    return timed.isVoid() ? 1 : 0;
}

/** Bus 0 stereo in and out, other buses off; a plugin that refuses keeps its own layout. */
void stereo (AudioPluginInstance& p)
{
    auto l = p.getBusesLayout();
    for (int b = 0; b < l.inputBuses.size(); ++b)
        l.inputBuses.getReference (b) = b == 0 ? AudioChannelSet::stereo() : AudioChannelSet::disabled();
    for (int b = 0; b < l.outputBuses.size(); ++b)
        l.outputBuses.getReference (b) = b == 0 ? AudioChannelSet::stereo() : AudioChannelSet::disabled();
    p.setBusesLayout (l);
}
}

int main()
{
    ScopedJuceInitialiser_GUI gui;
    const std::string input ((std::istreambuf_iterator<char> (std::cin)), std::istreambuf_iterator<char>());
    const auto request = JSON::parse (String::fromUTF8 (input.c_str()));
    const auto name = request["name"].toString(), path = request["path"].toString();

    AudioPluginFormatManager formats;
    addDefaultFormatsToManager (formats);
    const auto load = [&] (const String& formatName, const String& id, String& error) -> std::unique_ptr<AudioPluginInstance>
    {
        OwnedArray<PluginDescription> found;
        for (auto* f : formats.getFormats())
            if (f->getName() == formatName)
                f->findAllTypesForFile (found, id);
        if (found.isEmpty())
        {
            error = "could not read " + id;
            return nullptr;
        }
        auto p = formats.createPluginInstance (*found.getFirst(), rate, block, error);
        if (p == nullptr)
            error = "did not load: " + error;
        else
        {
            stereo (*p);
            MessageManager::getInstance()->runDispatchLoopUntil (200);     // plugins that finish setting up later
        }
        return p;
    };

    String formatName = path.startsWith ("AudioUnit:") ? "AudioUnit" : "VST3", id = path, auId;
    if (path.isEmpty())
    {
        const auto choices = pdcsync::findInstalledEffects (formats);
        const auto* c = pdcsync::wrap::pickPlugin (choices, name, request["format"].toString());
        if (c == nullptr)
            return answer ({}, "no installed VST3 or AU effect named \"" + name + "\"");
        formatName = c->format;
        id = c->fileOrIdentifier;
        if (formatName != "AudioUnit")      // a VST3 is handed the play head: ask its AU twin what it reads
            if (const auto* au = pdcsync::wrap::pickPlugin (choices, name, "AudioUnit"); au != nullptr && au->format == "AudioUnit")
                auId = au->fileOrIdentifier;
    }
    String error;
    auto plugin = load (formatName, id, error);
    if (plugin == nullptr)
        return answer ({}, error);

    std::vector<pdcsync::wrap::Param> params;
    if (auto* list = request["params"].getArray())
        for (const auto& q : *list)
            params.push_back ({ q["name"].toString(), (double) q["value"], (double) q["min"], (double) q["max"] });
    const int set = pdcsync::wrap::applyParams (*plugin, params);
    if ((bool) request["list"])     // for diagnosing: the plugin's programs and parameters as it shows them
        for (int i = 0; i < plugin->getNumPrograms(); ++i)
            std::printf ("program %d %s\n", i, plugin->getProgramName (i).toRawUTF8());
    if ((bool) request["list"])
        for (auto* q : plugin->getParameters())
            std::printf ("param %d %s = %s (%.4f)\n", q->getParameterIndex(), q->getName (64).toRawUTF8(),
                         q->getCurrentValueAsText().toRawUTF8(), (double) q->getValue());

    asked = {};
    render (*plugin, 0.0);      // a VST3 takes the new parameter values in its next block: let that be this one
    const auto a = render (*plugin, 0.0);
    const auto b = render (*plugin, shiftBeats);
    const auto again = render (*plugin, 0.0);
    plugin->releaseResources();
    if (formatName == "AudioUnit")
        position = asked.position();
    else if (auId.isNotEmpty())
    {
        plugin.reset();
        String auError;
        if (auto au = load ("AudioUnit", auId, auError))
        {
            pdcsync::wrap::applyParams (*au, params);
            asked = {};
            render (*au, 0.0);
            render (*au, shiftBeats);
            au->releaseResources();
            position = asked.position();
            probedWith = au->getName() + " (AU)";
        }
    }
    outputLevel = rms (a);
    passes = passesThrough (a);
    const auto setText = String (set) + " of " + String ((int) params.size()) + " parameter values set";
    if (! (rms (a) > 1.0e-6))
        return answer ({}, "silent with noise going in (" + setText + ")");
    const double shift = difference (a, b), noise = difference (a, again);
    if (! std::isfinite (shift) || ! std::isfinite (noise))
        return answer ({}, "output is not a number", 0, 0);
    if (noise < limit)
        return shift >= limit ? answer (true, "follows the play head (" + setText + ")", shift, noise)
                              : answer (false, "sounds the same wherever the play head is (" + setText + ")", shift, noise);
    if (shift > 4.0 * noise)
        return answer (true, "follows the play head, and also changes on its own (" + setText + ")", shift, noise);
    return answer ({}, "changes on its own between identical renders, so it could not tell (" + setText + ")", shift, noise);
}
