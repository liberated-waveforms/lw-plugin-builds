// pdc_sync_check: offline checks for PDC Sync.
//   pdc_sync_check math
//       the play head math (ShiftedPlayHead.h) on fixed cases
//   pdc_sync_check host <wrapper: .vst3 path or AU id> <inner: .vst3 path or AU id> [offset samples]
//       loads the built wrapper like a DAW does, puts the inner plugin in it through saved state, runs audio with
//       a playing transport at Offset 0 and at the given Offset, and reports what the wrapper did. For an AU
//       wrapper it also turns offline render on and off from a worker thread while the main thread waits, as Live
//       does at a bounce (a VST3 inner plugin that is re-prepared there deadlocks)
//   pdc_sync_check wrap <wrapper> <inner: an installed .vst3 path or AU id>
//       the Live extension's "Delay Compensate" hand-off (Source/WrapRequest.h): writes a wrap request naming the
//       inner plugin with two parameter values, makes a new wrapper, and checks it loads the plugin, sets the values
//       and answers; also that a request naming no installed plugin gets an error and a stale one is left alone
#include <CoreFoundation/CoreFoundation.h>
#include <AudioToolbox/AudioToolbox.h>
#include <thread>
#include <juce_audio_processors/juce_audio_processors.h>
#include "ShiftedPlayHead.h"
#include <cstdio>

using namespace juce;
using Pos = AudioPlayHead::PositionInfo;

static int failures = 0;
static void expect (bool ok, const String& what)
{
    std::printf ("  %s  %s\n", ok ? "ok  " : "FAIL", what.toRawUTF8());
    if (! ok)
        ++failures;
}
static bool near (double a, double b, double tol = 1.0e-9) { return std::abs (a - b) <= tol; }

static Pos makePos (double ppq, double bpm, double sr, int num = 4, int den = 4)
{
    Pos p;
    p.setBpm (bpm);
    p.setTimeSignature (AudioPlayHead::TimeSignature { num, den });
    p.setPpqPosition (ppq);
    const double barLen = num * 4.0 / den;
    p.setPpqPositionOfLastBarStart (std::floor (ppq / barLen) * barLen);
    p.setBarCount ((int64) std::floor (ppq / barLen));
    const double secs = ppq * 60.0 / bpm;
    p.setTimeInSeconds (secs);
    p.setTimeInSamples ((int64) std::llround (secs * sr));
    p.setIsPlaying (true);
    return p;
}

static int runMath()
{
    std::puts ("play head math");
    const double sr = 48000.0;

    {   // 120 bpm: 24000 samples is one beat
        const auto out = pdcsync::shift (makePos (10.0, 120.0, sr), 24000.0, sr);
        expect (near (*out.getPpqPosition(), 9.0), "ppq moves back one beat for 24000 samples at 120 bpm");
        expect (*out.getTimeInSamples() == 240000 - 24000, "timeInSamples moves back by the offset");
        expect (near (*out.getTimeInSeconds(), 5.0 - 0.5), "timeInSeconds moves back by offset / rate");
        expect (near (*out.getPpqPositionOfLastBarStart(), 8.0), "bar start stays 8 inside the same bar");
        expect (*out.getBarCount() == 2, "bar count stays 2");
        expect (near (*out.getBpm(), 120.0) && out.getIsPlaying(), "tempo and isPlaying pass through");
    }
    {   // crossing a bar line
        const auto out = pdcsync::shift (makePos (8.25, 120.0, sr), 24000.0, sr);
        expect (near (*out.getPpqPosition(), 7.25), "ppq 8.25 -> 7.25");
        expect (near (*out.getPpqPositionOfLastBarStart(), 4.0), "bar start moves to the previous bar (4)");
        expect (*out.getBarCount() == 1, "bar count moves to 1");
    }
    {   // 6/8: a bar is 3 quarter notes
        const auto out = pdcsync::shift (makePos (6.5, 90.0, sr, 6, 8), 48000.0, sr);   // 1.5 beats at 90 bpm
        expect (near (*out.getPpqPosition(), 5.0), "6/8 at 90 bpm: 6.5 -> 5.0");
        expect (near (*out.getPpqPositionOfLastBarStart(), 3.0), "6/8 bar start is 3");
    }
    {   // a short offset: 1024 samples at 128 bpm
        const auto out = pdcsync::shift (makePos (16.0, 128.0, sr), 1024.0, sr);
        expect (near (*out.getPpqPosition(), 16.0 - 1024.0 * 128.0 / (60.0 * sr)), "ppq - offset * bpm / (60 * rate)");
        expect (near (*out.getPpqPositionOfLastBarStart(), 12.0), "just before bar 16 the bar start is 12");
    }
    {   // looping: host at the loop start wraps to the loop end
        auto in = makePos (16.0, 120.0, sr);
        in.setIsLooping (true);
        in.setLoopPoints (AudioPlayHead::LoopPoints { 16.0, 32.0 });
        const auto out = pdcsync::shift (in, 12000.0, sr);   // half a beat
        expect (near (*out.getPpqPosition(), 31.5), "loop 16-32: 16.0 back half a beat wraps to 31.5");
        expect (near (*out.getPpqPositionOfLastBarStart(), 28.0), "wrapped bar start is 28");
        expect (near (*out.getTimeInSeconds(), 31.5 * 0.5, 1.0e-9), "time moves with the wrap (15.75 s)");
        expect (*out.getTimeInSamples() == 756000, "samples move with the wrap");
        expect (out.getIsLooping() && near (out.getLoopPoints()->ppqStart, 16.0), "loop points pass through");
    }
    {   // looping, but the host is before the loop: no wrap
        auto in = makePos (15.0, 120.0, sr);
        in.setIsLooping (true);
        in.setLoopPoints (AudioPlayHead::LoopPoints { 16.0, 32.0 });
        expect (near (*pdcsync::shift (in, 12000.0, sr).getPpqPosition(), 14.5), "outside the loop: no wrap");
    }
    {   // before the song start: continuous, negative like a pre-roll
        const auto out = pdcsync::shift (makePos (0.25, 120.0, sr), 24000.0, sr);
        expect (near (*out.getPpqPosition(), -0.75), "0.25 back one beat is -0.75");
        expect (near (*out.getPpqPositionOfLastBarStart(), -4.0), "its bar start is -4");
        expect (*out.getTimeInSamples() == 6000 - 24000, "timeInSamples goes negative too");
    }
    {   // offset 0 and missing fields
        const auto in = makePos (3.0, 120.0, sr);
        expect (near (*pdcsync::shift (in, 0.0, sr).getPpqPosition(), 3.0), "offset 0 changes nothing");
        Pos bare;
        bare.setTimeInSamples (48000);
        const auto out = pdcsync::shift (bare, 480.0, sr);
        expect (*out.getTimeInSamples() == 47520 && ! out.getPpqPosition().hasValue(), "no tempo: only time moves");
    }
    std::printf ("%s (%d failed)\n", failures == 0 ? "all passed" : "FAILED", failures);
    return failures == 0 ? 0 : 1;
}

// == host run ==============================================================================================
struct TestHead final : AudioPlayHead
{
    double sr = 48000.0, bpm = 120.0;
    int64 sample = 0;
    Optional<PositionInfo> getPosition() const override
    {
        const double ppq = (double) sample / sr * bpm / 60.0;
        Pos p;
        p.setBpm (bpm);
        p.setTimeSignature (TimeSignature {});
        p.setTimeInSamples (sample);
        p.setTimeInSeconds ((double) sample / sr);
        p.setPpqPosition (ppq);
        p.setPpqPositionOfLastBarStart (std::floor (ppq / 4.0) * 4.0);
        p.setBarCount ((int64) std::floor (ppq / 4.0));
        p.setIsPlaying (true);
        return p;
    }
};

static std::unique_ptr<PluginDescription> describe (AudioPluginFormatManager& fm, const String& path)
{
    const bool isAu = path.startsWith ("AudioUnit:");
    for (auto* f : fm.getFormats())
    {
        if ((f->getName() == "AudioUnit") != isAu)
            continue;
        OwnedArray<PluginDescription> found;
        f->findAllTypesForFile (found, path);
        if (! found.isEmpty())
            return std::make_unique<PluginDescription> (*found.getFirst());
    }
    return nullptr;
}

// A hosted plugin's state comes wrapped by its format: VST3 as JUCE's VST3PluginState XML (IComponent = the
// plugin's own bytes), AU as a ClassInfo plist (jucePluginState = the plugin's own bytes). These two helpers take
// the wrapper's own PDCSYNC bytes out of, and put them into, that envelope, the way a DAW session would hold them.
static MemoryBlock unwrapState (AudioPluginInstance& p)
{
    MemoryBlock hosted;
    p.getStateInformation (hosted);
    if (p.getPluginDescription().pluginFormatName == "VST3")
    {
        MemoryBlock raw;
        if (auto x = AudioProcessor::getXmlFromBinary (hosted.getData(), (int) hosted.getSize()))
            if (auto* c = x->getChildByName ("IComponent"))
                raw.fromBase64Encoding (c->getAllSubText());
        return raw;
    }
    MemoryBlock raw;
    auto data = CFDataCreate (nullptr, (const UInt8*) hosted.getData(), (CFIndex) hosted.getSize());
    if (auto plist = CFPropertyListCreateWithData (nullptr, data, kCFPropertyListImmutable, nullptr, nullptr))
    {
        if (CFGetTypeID (plist) == CFDictionaryGetTypeID())
            if (auto v = (CFDataRef) CFDictionaryGetValue ((CFDictionaryRef) plist, CFSTR ("jucePluginState")))
                raw.append (CFDataGetBytePtr (v), (size_t) CFDataGetLength (v));
        CFRelease (plist);
    }
    CFRelease (data);
    return raw;
}

static void wrapState (AudioPluginInstance& p, const MemoryBlock& raw)
{
    if (p.getPluginDescription().pluginFormatName == "VST3")
    {
        XmlElement x ("VST3PluginState");
        x.createNewChildElement ("IComponent")->addTextElement (raw.toBase64Encoding());
        MemoryBlock hosted;
        AudioProcessor::copyXmlToBinary (x, hosted);
        p.setStateInformation (hosted.getData(), (int) hosted.getSize());
        return;
    }
    MemoryBlock hosted;
    p.getStateInformation (hosted);
    auto data = CFDataCreate (nullptr, (const UInt8*) hosted.getData(), (CFIndex) hosted.getSize());
    if (auto plist = CFPropertyListCreateWithData (nullptr, data, kCFPropertyListMutableContainers, nullptr, nullptr))
    {
        auto bytes = CFDataCreate (nullptr, (const UInt8*) raw.getData(), (CFIndex) raw.getSize());
        CFDictionarySetValue ((CFMutableDictionaryRef) plist, CFSTR ("jucePluginState"), bytes);
        if (auto out = CFPropertyListCreateData (nullptr, plist, kCFPropertyListBinaryFormat_v1_0, 0, nullptr))
        {
            p.setStateInformation (CFDataGetBytePtr (out), (int) CFDataGetLength (out));
            CFRelease (out);
        }
        CFRelease (bytes);
        CFRelease (plist);
    }
    CFRelease (data);
}

static int paramIndex (AudioPluginInstance& p, const String& name)
{
    for (auto* q : p.getParameters())
        if (q->getName (64) == name)
            return q->getParameterIndex();
    return -1;
}

static std::vector<float> render (AudioPluginInstance& wrapper, int offset, double seconds, double sr, int block,
                                  int64 startSample)
{
    const int i = paramIndex (wrapper, "Offset");
    auto* q = wrapper.getParameters()[i];
    q->setValueNotifyingHost ((float) offset / 48000.0f);

    TestHead head;
    head.sr = sr;
    head.sample = startSample;
    wrapper.setPlayHead (&head);

    std::vector<float> out;
    juce::AudioBuffer<float> buf (jmax (wrapper.getTotalNumInputChannels(), wrapper.getTotalNumOutputChannels()), block);
    MidiBuffer midi;
    for (int n = 0; n < (int) (seconds * sr / block); ++n)
    {
        for (int c = 0; c < buf.getNumChannels(); ++c)
            FloatVectorOperations::fill (buf.getWritePointer (c), 0.5f, block);    // DC in: the output is the shape
        wrapper.processBlock (buf, midi);
        midi.clear();
        for (int s = 0; s < block; ++s)
            out.push_back (buf.getSample (0, s));
        head.sample += block;
    }
    wrapper.setPlayHead (nullptr);
    return out;
}

// Live turns offline render on through the AU property at a bounce, from a thread other than the message thread,
// while the message thread waits for audio. Here the message thread waits the same way: a hang is a deadlock.
static void checkOfflineSwitch (AudioPluginInstance& wrapper, double sr, int block)
{
    auto* client = wrapper.getAudioUnitClient();
    auto* au = client != nullptr ? client->getAudioUnitHandle() : nullptr;
    auto setOffline = [&] (UInt32 on)
    {
        WaitableEvent done;
        OSStatus status = -1;
        std::thread worker ([&] { status = AudioUnitSetProperty (au, kAudioUnitProperty_OfflineRender,
                                                                 kAudioUnitScope_Global, 0, &on, sizeof (on));
                                  done.signal(); });
        const bool returned = done.wait (5000);     // the message thread is not running meanwhile, as in Live
        if (! returned)
        {
            expect (false, "offline render " + String (on ? "on" : "off") + " from a worker thread: hung (deadlock)");
            std::printf ("FAILED (%d failed)\n", failures);
            std::fflush (stdout);
            std::_Exit (1);
        }
        worker.join();
        expect (status == noErr, "offline render " + String (on ? "on" : "off")
                                     + " from a worker thread returns without the message thread (status "
                                     + String ((int) status) + ")");
    };
    // the same stretch rendered realtime, offline and realtime again must match: the inner plugin keeps processing
    const int64 start = (int64) (8 * 24000);
    auto meanDiff = [] (const std::vector<float>& x, const std::vector<float>& y, size_t from)
    {
        double e = 0;
        for (size_t t = from; t < x.size() && t < y.size(); ++t)
            e += std::abs (x[t] - y[t]);
        return e / (double) jmax ((size_t) 1, x.size() - from);
    };
    auto dryDiff = [] (const std::vector<float>& x)
    {
        double e = 0;
        for (auto v : x)
            e += std::abs (v - 0.5f);
        return e / (double) jmax ((size_t) 1, x.size());
    };
    const size_t settle = (size_t) (0.5 * sr);
    const auto ref = render (wrapper, 0, 2.0, sr, block, start);
    setOffline (1);
    const auto offline = render (wrapper, 0, 2.0, sr, block, start);
    setOffline (0);
    const auto back = render (wrapper, 0, 2.0, sr, block, start);
    std::printf ("  info  offline switch: realtime output differs from the dry input by %.4f on average\n", dryDiff (ref));
    if (dryDiff (ref) <= 1.0e-3)
    {
        std::printf ("  info  the inner plugin's default shape is flat: output comparison not possible with this preset\n");
        return;
    }
    expect (meanDiff (offline, ref, settle) < 1.0e-3,
            "offline render: same output as realtime (mean difference " + String (meanDiff (offline, ref, settle), 6) + ")");
    expect (meanDiff (back, ref, settle) < 1.0e-3,
            "back to realtime: same output again (mean difference " + String (meanDiff (back, ref, settle), 6) + ")");
}

static int runHost (const String& wrapperPath, const String& innerPath, int offset)
{
    ScopedJuceInitialiser_GUI gui;
    AudioPluginFormatManager fm;
    addDefaultFormatsToManager (fm);
    const double sr = 48000.0;
    const int block = 512;

    auto wrapperDesc = describe (fm, wrapperPath);
    auto innerDesc = describe (fm, innerPath);
    if (wrapperDesc == nullptr || innerDesc == nullptr)
    {
        std::printf ("could not find %s\n", (wrapperDesc == nullptr ? wrapperPath : innerPath).toRawUTF8());
        return 1;
    }
    std::printf ("wrapper: %s %s (%s)\n", wrapperDesc->name.toRawUTF8(), wrapperDesc->pluginFormatName.toRawUTF8(),
                 wrapperDesc->fileOrIdentifier.toRawUTF8());
    std::printf ("inner:   %s %s, latency per its description n/a\n", innerDesc->name.toRawUTF8(), innerDesc->pluginFormatName.toRawUTF8());

    String err;
    auto wrapper = fm.createPluginInstance (*wrapperDesc, sr, block, err);
    if (wrapper == nullptr)
    {
        std::printf ("wrapper did not load: %s\n", err.toRawUTF8());
        return 1;
    }
    wrapper->setPlayConfigDetails (2, 2, sr, block);
    wrapper->prepareToPlay (sr, block);
    const int nParams = wrapper->getParameters().size();
    expect (nParams == 17 || nParams == 18, "17 parameters, Offset + 16 slots (+ the VST3 bypass): " + String (nParams));
    expect (paramIndex (*wrapper, "Offset") == 0, "Offset is parameter 0");
    expect (wrapper->getParameters()[0]->getText (1024.0f / 48000.0f, 64) == "1024 smp (21.33 ms)",
            "Offset text: " + wrapper->getParameters()[0]->getText (1024.0f / 48000.0f, 64));

    // what a saved Live set holds: the inner plugin's description, no state of its own
    XmlElement root ("PDCSYNC");
    root.setAttribute ("version", 1);
    root.setAttribute ("offset", 0);
    root.createNewChildElement ("INNER")->addChildElement (innerDesc->createXml().release());
    MemoryBlock state;
    AudioProcessor::copyXmlToBinary (root, state);
    wrapState (*wrapper, state);
    for (int k = 0; k < 20; ++k)
        MessageManager::getInstance()->runDispatchLoopUntil (20);

    const auto slot1 = wrapper->getParameters()[1]->getName (64);
    {
        const auto raw = unwrapState (*wrapper);
        auto x = AudioProcessor::getXmlFromBinary (raw.getData(), (int) raw.getSize());
        auto* inner = x != nullptr && x->getChildByName ("INNER") != nullptr ? x->getChildByName ("INNER")->getChildByName ("PLUGIN") : nullptr;
        const auto name = inner != nullptr ? inner->getStringAttribute ("name") : String ("(none)");
        expect (name == innerDesc->name, "inner plugin loaded inside the wrapper: " + name);
    }
    std::printf ("  info  wrapper reports latency %d smp\n", wrapper->getLatencySamples());

    // round trip: the saved state brings back the same plugin and Offset
    wrapper->getParameters()[0]->setValueNotifyingHost (777.0f / 48000.0f);
    const MemoryBlock saved = unwrapState (*wrapper);
    auto xml = AudioProcessor::getXmlFromBinary (saved.getData(), (int) saved.getSize());
    expect (xml != nullptr && xml->getIntAttribute ("offset") == 777, "saved state holds Offset 777");
    expect (xml != nullptr && xml->getChildByName ("INNER") != nullptr
                && xml->getChildByName ("INNER")->getChildByName ("STATE") != nullptr
                && xml->getChildByName ("INNER")->getChildByName ("STATE")->getAllSubText().length() > 0,
            "saved state holds the inner plugin and its state ("
                + String (xml != nullptr && xml->getChildByName ("INNER") != nullptr ? xml->getChildByName ("INNER")->getChildByName ("STATE")->getAllSubText().length() : 0) + " base64 chars)");
    {
        auto second = fm.createPluginInstance (*wrapperDesc, sr, block, err);
        second->setPlayConfigDetails (2, 2, sr, block);
        second->prepareToPlay (sr, block);
        wrapState (*second, saved);
        for (int k = 0; k < 20; ++k)
            MessageManager::getInstance()->runDispatchLoopUntil (20);
        const int restored = roundToInt (second->getParameters()[0]->getValue() * 48000.0f);
        expect (restored == 777, "a second instance restores Offset 777 (got " + String (restored) + ")");
        expect (second->getParameters()[1]->getName (64) == slot1, "and the same inner plugin (slot 1 \"" + second->getParameters()[1]->getName (64) + "\")");
        second->releaseResources();
    }

    if (innerDesc->name == "Playhead Probe")
    {
        expect (wrapper->getLatencySamples() == 256, "wrapper reports the inner plugin's 256-smp latency to the host: "
                                                       + String (wrapper->getLatencySamples()));
        const int64 start = (int64) (8 * 24000);
        for (int d : { 0, offset, 777, 48000 })
        {
            const auto out = render (*wrapper, d, 1.0, sr, block, start);
            // the probe holds channel 0 (ppq) for each block; render keeps channel 0 only, so check ppq per block
            double worst = 0;
            for (size_t k = 0; k + 1 < out.size() / (size_t) block; ++k)
            {
                const double hostPpq = (double) (start + (int64) k * block) / sr * 2.0;    // 120 bpm
                const double want = hostPpq - d * 120.0 / (60.0 * sr);
                worst = jmax (worst, std::abs ((double) out[k * (size_t) block] - want));
            }
            std::printf ("  info  Offset %5d: inner ppq off from host ppq - Offset*bpm/(60*rate) by at most %.2e beats\n", d, worst);
            expect (worst < 1.0e-5, "inner plugin sees the play head moved back " + String (d) + " smp");
        }
            if (wrapperDesc->pluginFormatName == "AudioUnit")
            checkOfflineSwitch (*wrapper, sr, block);
        wrapper->releaseResources();
        std::printf ("%s (%d failed)\n", failures == 0 ? "all passed" : "FAILED", failures);
        return failures == 0 ? 0 : 1;
    }

    // timing: with Offset D the output should be the Offset-0 output, D samples later
    const int64 start = (int64) (8 * 24000);      // bar 3 at 120 bpm
    const auto a = render (*wrapper, 0, 6.0, sr, block, start);
    const auto b = render (*wrapper, offset, 6.0, sr, block, start);
    const auto a2 = render (*wrapper, 0, 6.0, sr, block, start);
    if (auto* dump = std::getenv ("PDC_SYNC_DUMP"))
        for (auto [v, n] : { std::pair { &a, "a" }, std::pair { &b, "b" }, std::pair { &a2, "a2" } })
            File (String (dump) + "_" + n + ".f32").replaceWithData (v->data(), v->size() * sizeof (float));
    bool finite = true;
    float lo = 1e9f, hi = -1e9f;
    for (size_t t = 0; t < a.size(); ++t)
    {
        finite &= std::isfinite (a[t]);
        if (t >= (size_t) (2.0 * sr)) { lo = jmin (lo, a[t]); hi = jmax (hi, a[t]); }
    }
    for (auto v : b) finite &= std::isfinite (v);
    expect (finite, "output is finite");
    std::printf ("  info  Offset-0 output ranges %.4f .. %.4f for a 0.5 DC input (after 2 s)\n", lo, hi);
    if (hi - lo < 1.0e-4f)
    {
        std::puts ("  info  the inner plugin's default shape is flat: timing comparison not possible with this preset");
    }
    else
    {
        auto bestLagOf = [&] (const std::vector<float>& x, int range, double& err)
        {
            const int from = (int) (2.0 * sr), to = (int) a.size();
            int best = 0;
            err = 1e300;
            for (int lag = -range; lag <= range; ++lag)
            {
                double e = 0;
                for (int t = from; t < to; t += 4)
                    e += std::abs (x[(size_t) t] - a[(size_t) (t - lag)]);
                if (e < err) { err = e; best = lag; }
            }
            return best;
        };
        double e0 = 0, e1 = 0;
        const int rep = bestLagOf (a2, 2048, e0);
        std::printf ("  info  repeat at Offset 0: best lag %d, mean error %.6f\n", rep, e0 / ((a.size() - 2.0 * sr) / 4));
        expect (rep == 0 && e0 / ((a.size() - 2.0 * sr) / 4) < 1.0e-3, "the inner plugin repeats itself for the same play head");
        const int bestLag = bestLagOf (b, offset + 2048, e1);
        std::printf ("  info  best match: Offset-%d output = Offset-0 output delayed by %d samples (mean error %.6f)\n",
                     offset, bestLag, e1 / ((a.size() - 2.0 * sr) / 4));
        expect (std::abs (bestLag - offset) <= 2, "the inner plugin's shape moved later by the Offset");
    }
    if (wrapperDesc->pluginFormatName == "AudioUnit")
        checkOfflineSwitch (*wrapper, sr, block);
    wrapper->releaseResources();
    std::printf ("%s (%d failed)\n", failures == 0 ? "all passed" : "FAILED", failures);
    return failures == 0 ? 0 : 1;
}

// -- the Delay Compensate hand-off ---------------------------------------------------------------------------
static File wrapFolder()
{
    return File::getSpecialLocation (File::userApplicationDataDirectory).getChildFile ("Application Support/PDC Sync");
}

static void writeWrapRequest (const String& id, const String& name, const Array<var>& params)
{
    auto* o = new DynamicObject();
    o->setProperty ("id", id);
    o->setProperty ("name", name);
    o->setProperty ("params", params);
    wrapFolder().createDirectory();
    wrapFolder().getChildFile ("wrap_request.json").replaceWithText (JSON::toString (var (o)));
}

static var waitForWrapResult (const String& id, int ms)
{
    const auto file = wrapFolder().getChildFile ("wrap_result.json");
    for (int t = 0; t < ms; t += 50)
    {
        MessageManager::getInstance()->runDispatchLoopUntil (50);
        if (file.existsAsFile())
        {
            auto r = JSON::parse (file.loadFileAsString());
            if (r["id"].toString() == id)
            {
                file.deleteFile();
                return r;
            }
        }
    }
    return {};
}

static int runWrap (const String& wrapperPath, const String& innerPath)
{
    ScopedJuceInitialiser_GUI gui;
    AudioPluginFormatManager fm;
    addDefaultFormatsToManager (fm);
    const double sr = 48000.0;
    const int block = 512;
    auto wrapperDesc = describe (fm, wrapperPath);
    auto innerDesc = describe (fm, innerPath);
    if (wrapperDesc == nullptr || innerDesc == nullptr)
    {
        std::printf ("could not find %s\n", (wrapperDesc == nullptr ? wrapperPath : innerPath).toRawUTF8());
        return 1;
    }
    String err;
    // the inner plugin on its own: its name (what Live calls the device) and two automatable parameters
    auto alone = fm.createPluginInstance (*innerDesc, sr, block, err);
    if (alone == nullptr)
    {
        std::printf ("inner did not load: %s\n", err.toRawUTF8());
        return 1;
    }
    // two continuous ones among the first 16 automatable parameters, the ones a new wrapper puts in its slots
    StringArray names;
    Array<int> slotOf;
    int automatable = 0;
    for (auto* q : alone->getParameters())
    {
        if (! q->isAutomatable())
            continue;
        ++automatable;
        if (automatable <= 16 && names.size() < 2 && ! q->isBoolean() && ! q->isDiscrete()
            && q->getNumSteps() == AudioProcessor::getDefaultNumParameterSteps() && ! names.contains (q->getName (1024)))
        {
            names.add (q->getName (1024));
            slotOf.add (automatable);   // wrapper parameter index: Offset is 0, slot01 is 1
        }
    }
    alone.reset();
    if (names.size() < 2)
    {
        std::printf ("%s has fewer than 2 automatable parameters\n", innerDesc->name.toRawUTF8());
        return 1;
    }
    std::printf ("inner: %s (%s), parameters \"%s\", \"%s\"\n", innerDesc->name.toRawUTF8(),
                 innerDesc->pluginFormatName.toRawUTF8(), names[0].toRawUTF8(), names[1].toRawUTF8());

    auto param = [] (const String& n, double v, double lo, double hi)
    {
        auto* o = new DynamicObject();
        o->setProperty ("name", n); o->setProperty ("value", v); o->setProperty ("min", lo); o->setProperty ("max", hi);
        return var (o);
    };
    auto newWrapper = [&]
    {
        auto w = fm.createPluginInstance (*wrapperDesc, sr, block, err);
        if (w != nullptr)
        {
            w->setPlayConfigDetails (2, 2, sr, block);
            w->prepareToPlay (sr, block);
        }
        return w;
    };
    const auto id = "check-" + String (Random::getSystemRandom().nextInt (1 << 30));
    wrapFolder().getChildFile ("wrap_result.json").deleteFile();

    // 1. a fresh request: the new wrapper takes it
    writeWrapRequest (id, innerDesc->name, { param ("Device On", 1, 0, 1), param (names[0], 0.73, 0, 1), param (names[1], 25, 0, 100) });
    auto w = newWrapper();
    if (w == nullptr)
    {
        std::printf ("wrapper did not load: %s\n", err.toRawUTF8());
        return 1;
    }
    auto r = waitForWrapResult (id, 8000);
    std::printf ("result: %s\n", JSON::toString (r, true).toRawUTF8());
    expect (r["ok"].isBool() && (bool) r["ok"], "the wrapper took the request and loaded " + innerDesc->name);
    expect (! wrapFolder().getChildFile ("wrap_request.json").exists(), "the request is used up");
    expect (r["message"].toString().contains ("2 parameter"), "2 parameter values carried over (Device On skipped)");
    const auto& wp = w->getParameters();
    const int s0 = slotOf[0], s1 = slotOf[1];
    expect (std::abs (wp[s0]->getValue() - 0.73f) < 0.02f, names[0] + " (slot " + String (s0) + ") is 0.73: " + String (wp[s0]->getValue()));
    expect (std::abs (wp[s1]->getValue() - 0.25f) < 0.02f, names[1] + " (slot " + String (s1) + "): 25 of 0..100 became 0.25: " + String (wp[s1]->getValue()));
    w.reset();

    // 2. a plugin that is not installed: an error the extension shows, and the wrapper stays empty
    const auto id2 = id + "-missing";
    writeWrapRequest (id2, "No Such Plugin 9", {});
    w = newWrapper();
    r = waitForWrapResult (id2, 8000);
    expect (r["ok"].isBool() && ! (bool) r["ok"] && r["message"].toString().contains ("No Such Plugin 9"),
            "a missing plugin gets an error: " + r["message"].toString());
    w.reset();

    // 3. a stale request (older than 20 s) is left alone
    const auto id3 = id + "-stale";
    writeWrapRequest (id3, innerDesc->name, {});
    wrapFolder().getChildFile ("wrap_request.json").setLastModificationTime (Time::getCurrentTime() - RelativeTime::seconds (60));
    w = newWrapper();
    r = waitForWrapResult (id3, 4000);
    expect (r.isVoid(), "a stale request gets no answer");
    expect (wrapFolder().getChildFile ("wrap_request.json").exists(), "a stale request is not taken");
    wrapFolder().getChildFile ("wrap_request.json").deleteFile();
    w.reset();

    std::printf (failures == 0 ? "all wrap checks passed\n" : "%d wrap check(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}

int main (int argc, char** argv)
{
    if (argc >= 2 && String (argv[1]) == "math")
        return runMath();
    if (argc >= 4 && String (argv[1]) == "host")
        return runHost (argv[2], argv[3], argc > 4 ? atoi (argv[4]) : 2400);
    if (argc >= 4 && String (argv[1]) == "wrap")
        return runWrap (argv[2], argv[3]);
    std::puts ("usage: pdc_sync_check math | host <wrapper> <inner> [offset] | wrap <wrapper> <inner>");
    return 2;
}
