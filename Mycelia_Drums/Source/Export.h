// Mycelia — the files the drag handles hand to the song: a pattern as a MIDI clip (on the same notes that
// play the rows, C1..B1) or as audio, made offline by an engine of its own (the one in the song is not touched).
#pragma once
#include "Engine.h"

namespace myc {

struct ExportJob {
    Model model;
    std::array<std::shared_ptr<const Sample>, (size_t) kNumSlots> shot, loop;
    std::array<bool, (size_t) kNumSlots> rows {};   // which rows go into the file
    BlockParams params;                             // volume (0 = left out), pitch, master, bars
    double bpm = 145.0, sampleRate = 44100.0;
    juce::String what, style;                       // "Kick" or "Kit"; "Full-On"
};

// ~/Music/Mycelia. The files stay there: the song plays an audio file from where it is.
inline juce::File exportFolder() {
    auto d = juce::File::getSpecialLocation(juce::File::userMusicDirectory).getChildFile("Mycelia");
    d.createDirectory();
    return d;
}

// Mycelia_Kick_Full-On_145bpm_4bars.mid, then _2, _3...: a file the song may already use is never overwritten.
inline juce::File newExportFile(const ExportJob& j, const juce::String& ext) {
    const double b = std::round(j.bpm * 10.0) / 10.0;
    const auto bpmText = std::abs(b - std::round(b)) < 1e-9 ? juce::String((int) std::round(b)) : juce::String(b, 1);
    const int bars = std::max(1, j.params.bars);
    const auto base = juce::File::createLegalFileName("Mycelia_" + j.what + "_" + j.style.replace(" / ", "-").replace(" ", "_")
                                                      + "_" + bpmText + "bpm_" + juce::String(bars) + (bars == 1 ? "bar" : "bars"));
    const auto dir = exportFolder();
    auto f = dir.getChildFile(base + ext);
    for (int i = 2; f.exists(); ++i) f = dir.getChildFile(base + "_" + juce::String(i) + ext);
    return f;
}

// 960 ticks per beat, one step = 3840 / grid ticks. A SHOT row gets a note per hit with its loudness as
// velocity; a LOOP row a note on every step that is not muted (the slice follows the song position, as it
// does for the pattern). The clip is exactly the pattern's length.
inline bool writeMidiFile(const ExportJob& j, const juce::File& f) {
    constexpr int kTicks = 960, kBar = 4 * kTicks;
    const int bars = std::max(1, j.params.bars);
    juce::MidiMessageSequence seq;
    seq.addEvent(juce::MidiMessage::textMetaEvent(3, "Mycelia " + j.what), 0.0);
    seq.addEvent(juce::MidiMessage::tempoMetaEvent((int) std::lround(60000000.0 / j.bpm)), 0.0);
    seq.addEvent(juce::MidiMessage::timeSignatureMetaEvent(4, 4), 0.0);
    for (int s = 0; s < kNumSlots; ++s) {
        const auto& sm = j.model.slots[(size_t) s];
        if (!j.rows[(size_t) s] || (sm.loopMode ? sm.loop.path : sm.shot.path).isEmpty()) continue;
        const int grid = sm.loopMode ? sm.loop.grid : sm.shot.grid;
        const double step = (double) kBar / grid;
        for (int k = 0; k < bars * grid && k < kMaxSteps; ++k) {
            int vel = 0;
            if (sm.loopMode) vel = (sm.loop.flags[(size_t) k] & kMute) != 0 ? 0 : 127;
            else if (const int v = sm.shot.vel[(size_t) k]; v > 0) vel = std::max(1, (int) std::lround(v * 127.0 / 255.0));
            if (vel == 0) continue;
            // Added in step order, so a note-off lands before the next note-on at the same tick.
            seq.addEvent(juce::MidiMessage::noteOn(1, kFirstNote + s, (juce::uint8) vel), k * step);
            seq.addEvent(juce::MidiMessage::noteOff(1, kFirstNote + s), (k + 1) * step);
        }
    }
    seq.addEvent(juce::MidiMessage::endOfTrack(), (double) bars * kBar);
    juce::MidiFile mf;
    mf.setTicksPerQuarterNote(kTicks);
    mf.addTrack(seq);
    bool ok = false;
    {
        juce::FileOutputStream out(f);
        ok = out.openedOk() && mf.writeTo(out);
        if (ok) { out.flush(); ok = out.getStatus().wasOk(); }
    }
    if (!ok) f.deleteFile();
    return ok;
}

// The pattern played twice from the song's start; the file keeps the second time, so it begins with the
// tails of the last hits and loops without a gap. The clock is set so the pattern is exactly the file's
// length (the tempo moves by less than half a sample) and runs a quarter sample late, so the first hit
// lands on the file's first sample and the next round's first hit just past its end. 32-bit float, so a
// loud kit never clips.
inline bool renderWavFile(const ExportJob& j, const juce::File& f) {
    if (!(j.bpm > 0.0) || !(j.sampleRate > 0.0)) return false;
    const double beats = 4.0 * std::max(1, j.params.bars);
    const auto len = (juce::int64) std::llround(beats * 60.0 / j.bpm * j.sampleRate);
    if (len <= 0) return false;
    const double bps = beats / (double) len, bpm = bps * 60.0 * j.sampleRate;

    auto st = std::make_shared<EngineState>();
    st->model = j.model;
    for (size_t s = 0; s < (size_t) kNumSlots; ++s)
        if (j.rows[s]) { st->shot[s] = j.shot[s]; st->loop[s] = j.loop[s]; }
    auto eng = std::make_unique<Engine>();
    eng->prepare(j.sampleRate);
    eng->publish(std::move(st));

    std::unique_ptr<juce::OutputStream> os = std::make_unique<juce::FileOutputStream>(f);
    if (!static_cast<juce::FileOutputStream&>(*os).openedOk()) { os.reset(); f.deleteFile(); return false; }
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor(os, juce::AudioFormatWriterOptions {}.withSampleRate(j.sampleRate).withNumChannels(2)
                                              .withBitsPerSample(32)
                                              .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
    if (writer == nullptr) { os.reset(); f.deleteFile(); return false; }
    constexpr int kBlock = 4096;
    juce::AudioBuffer<float> block(2, kBlock);
    bool ok = true;
    for (juce::int64 at = 0; at < 2 * len && ok; at += kBlock) {
        const int n = (int) std::min<juce::int64>(kBlock, 2 * len - at);
        juce::AudioBuffer<float> part(block.getArrayOfWritePointers(), 2, n);
        eng->process(part, true, ((double) at - 0.25) * bps, bpm, j.params);
        if (at + n > len) {   // the second time round goes into the file
            const int from = (int) std::max<juce::int64>(0, len - at);
            ok = writer->writeFromAudioSampleBuffer(part, from, n - from);
        }
    }
    writer.reset();   // finishes the file
    if (!ok) f.deleteFile();
    return ok;
}

// The file a drag handle hands to the song, or an empty File when its rows have no sounds yet.
inline juce::File makeExportFile(const ExportJob& j, bool audio) {
    bool any = false;
    for (size_t s = 0; s < (size_t) kNumSlots; ++s) {
        const auto& sm = j.model.slots[s];
        any = any || (j.rows[s] && (sm.loopMode ? sm.loop.path : sm.shot.path).isNotEmpty());
    }
    if (!any) return {};
    const auto f = newExportFile(j, audio ? ".wav" : ".mid");
    return (audio ? renderWavFile(j, f) : writeMidiFile(j, f)) ? f : juce::File();
}

} // namespace myc
