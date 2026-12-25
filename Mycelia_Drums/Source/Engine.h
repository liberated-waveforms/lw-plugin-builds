// Mycelia — playback. Every sound is loaded once into a cache that all Mycelia instances share; the
// engine reads the step patterns on the host's clock and plays the hits and the loop slices.
#pragma once
#include "Patterns.h"
#include <map>
#include <limits>

namespace myc {

struct Sample {
    juce::String path;
    juce::AudioBuffer<float> fwd, rev;   // stereo (mono files are copied to both sides); rev = played backwards
    double sr = 44100.0;
    int length = 0;
    std::array<float, 4096> peaks {};    // loudest point of each 1/4096 of the file, 0..1, for drawing
    size_t bytes() const { return (size_t) length * 4 * sizeof(float); }
    // Where a loop really ends: its beats at its tempo, never past the end of the file.
    double loopLength(double bpm, int beats) const {
        if (bpm <= 0.0 || beats <= 0) return (double) length;
        return std::min((double) length, beats * 60.0 / bpm * sr);
    }
};

inline std::shared_ptr<const Sample> loadSample(juce::AudioFormatManager& fm, const juce::String& path) {
    const juce::File f(path);
    if (path.isEmpty() || !f.existsAsFile()) return nullptr;
    std::unique_ptr<juce::AudioFormatReader> r(fm.createReaderFor(f));
    if (r == nullptr || r->sampleRate <= 0.0 || r->lengthInSamples <= 0) return nullptr;
    const int len = (int) std::min<juce::int64>(r->lengthInSamples, (juce::int64) (r->sampleRate * 60.0));
    auto s = std::make_shared<Sample>();
    s->path = path; s->sr = r->sampleRate; s->length = len;
    s->fwd.setSize(2, len);
    s->fwd.clear();
    r->read(&s->fwd, 0, len, 0, true, true);
    s->rev.makeCopyOf(s->fwd);
    s->rev.reverse(0, len);
    float top = 0.0f;
    for (int i = 0; i < 4096; ++i) {
        const int a = (int) ((juce::int64) i * len / 4096);
        const int b = std::min(len, std::max(a + 1, (int) ((juce::int64) (i + 1) * len / 4096)));
        s->peaks[(size_t) i] = s->fwd.getMagnitude(a, b - a);
        top = std::max(top, s->peaks[(size_t) i]);
    }
    if (top > 0.0f) for (auto& p : s->peaks) p /= top;
    return s;
}

// Sounds stay loaded while anything uses them; unused ones are dropped oldest first past 64 MB.
// Only the message thread drops them, so the audio thread never frees memory.
class SampleCache {
public:
    SampleCache() { formats.registerBasicFormats(); }
    std::shared_ptr<const Sample> get(const juce::String& path) {
        if (path.isEmpty()) return nullptr;
        const juce::ScopedLock sl(lock);
        if (auto it = items.find(path); it != items.end()) { it->second.used = ++clock; return it->second.s; }
        auto s = loadSample(formats, path);
        if (s != nullptr) items[path] = { s, ++clock };
        return s;
    }
    void trim(size_t keepUnused = (size_t) 64 << 20) {
        const juce::ScopedLock sl(lock);
        std::vector<std::pair<juce::uint64, juce::String>> unused;
        size_t bytes = 0;
        for (auto& [key, item] : items)
            if (item.s.use_count() == 1) { unused.push_back({ item.used, key }); bytes += item.s->bytes(); }
        std::sort(unused.begin(), unused.end(), [] (const auto& a, const auto& b) { return a.first < b.first; });
        for (auto& u : unused) {
            if (bytes <= keepUnused) break;
            auto it = items.find(u.second);
            bytes -= it->second.s->bytes();
            items.erase(it);
        }
    }
private:
    struct Item { std::shared_ptr<const Sample> s; juce::uint64 used = 0; };
    juce::CriticalSection lock;
    juce::AudioFormatManager formats;
    std::map<juce::String, Item> items;
    juce::uint64 clock = 0;
};

// What the audio thread plays: the patterns plus the sounds they use.
struct EngineState {
    Model model;
    std::array<std::shared_ptr<const Sample>, (size_t) kNumSlots> shot, loop;
};

struct BlockParams {
    std::array<float, (size_t) kNumSlots> gain {};    // 0 when the slot is muted
    std::array<double, (size_t) kNumSlots> pitch {};  // speed factor, 1 = original
    float master = 1.0f;
    int bars = 4;
    bool patterns = true;   // false = MIDI ONLY: the patterns rest and only notes play
};

// A note from the song: C1 (36) plays KICK, C#1 BASS, D1 HATS, D#1 CLAP, E1 PERC, F1 (41) FX.
constexpr int kFirstNote = 36, kMaxNotes = 256;
struct NoteHit { int sample = 0, slot = 0; float gain = 1.0f; };   // sample = offset in the block

struct Voice {
    std::shared_ptr<const Sample> smp;
    const float* src[2] { nullptr, nullptr };
    bool active = false, reversed = false;
    int readPos = 0, srcLen = 0, grace = 0;
    int sliceEnd = std::numeric_limits<int>::max();   // a loop slice fades out just after this point
    double rate = 1.0;
    float gain = 1.0f, inGain = 1.0f, inStep = 1.0f, outGain = 1.0f, outStep = 0.0f;
    juce::uint32 order = 0;
    juce::LagrangeInterpolator interp[2];

    void start(const std::shared_ptr<const Sample>& s, bool rev, int from, int end, double r, float g, int fadeIn, juce::uint32 ord) {
        smp = s;
        const auto& buf = rev ? smp->rev : smp->fwd;
        src[0] = buf.getReadPointer(0); src[1] = buf.getReadPointer(1);
        reversed = rev; srcLen = smp->length; readPos = juce::jlimit(0, srcLen, from); sliceEnd = end;
        grace = (int) (smp->sr * 0.001); rate = r; gain = g;
        inGain = 0.0f; inStep = 1.0f / (float) std::max(1, fadeIn); outGain = 1.0f; outStep = 0.0f;
        interp[0].reset(); interp[1].reset();
        order = ord; active = true;
    }
    void fadeOut(int samples) { if (active) outStep = std::max(outStep, outGain / (float) std::max(1, samples)); }
    void stop() { active = false; smp.reset(); }   // never the last owner: the cache still holds the sound
};

struct SlotPlayer {
    std::array<Voice, 4> voices;
    juce::int64 lastStep = -1;   // the last step that was played, counted from the song's start
    int grid = 0;
    juce::uint32 counter = 0;
    void cutAll(int fade) { for (auto& v : voices) v.fadeOut(fade); }
    Voice* current() {
        Voice* best = nullptr;
        for (auto& v : voices) if (v.active && v.outStep <= 0.0f && (best == nullptr || v.order > best->order)) best = &v;
        return best;
    }
    Voice& grab() {
        for (auto& v : voices) if (!v.active) return v;
        Voice* oldest = &voices[0];
        for (auto& v : voices) if (v.order < oldest->order) oldest = &v;
        return *oldest;
    }
};

class Engine {
public:
    static constexpr int kChunk = 256;
    std::atomic<double> uiPpq { 0.0 };   // for the editor's playhead
    std::atomic<bool> uiPlaying { false };

    void prepare(double sampleRate) {
        hostSr = sampleRate > 0.0 ? sampleRate : 44100.0;
        for (auto& sp : players) { for (auto& v : sp.voices) v.stop(); sp.lastStep = -1; sp.grid = 0; }
        for (auto& g : slotGain) { g.reset(hostSr, 0.02); g.setCurrentAndTargetValue(0.0f); }
        masterGain.reset(hostSr, 0.02); masterGain.setCurrentAndTargetValue(0.0f);
        cutFade = std::max(1, (int) std::lround(0.003 * hostSr));
        sliceFadeIn = std::max(1, (int) std::lround(0.001 * hostSr));
        wasPlaying = false; jumped = true; expectedP0 = 0.0;
    }

    // Message thread: hand the audio thread new patterns and sounds.
    void publish(std::shared_ptr<const EngineState> s) {
        const juce::ScopedLock sl(gcLock);
        graveyard.push_back(s);
        const juce::SpinLock::ScopedLockType l(swapLock);
        incoming = std::move(s);
    }
    // Message thread: free the states the audio thread has let go of.
    void collectGarbage() {
        const juce::ScopedLock sl(gcLock);
        graveyard.erase(std::remove_if(graveyard.begin(), graveyard.end(), [] (const auto& s) { return s.use_count() == 1; }), graveyard.end());
    }

    // notes: the block's note hits from the song, in time order (sample = offset in the block).
    void process(juce::AudioBuffer<float>& out, bool playing, double ppq, double bpm, const BlockParams& p,
                 const NoteHit* notes = nullptr, int numNotes = 0) {
        if (swapLock.tryEnter()) { if (incoming != nullptr) active = std::move(incoming); swapLock.exit(); }
        if (!(bpm > 0.0) || !std::isfinite(bpm) || !std::isfinite(ppq)) playing = false;
        for (int s = 0; s < kNumSlots; ++s) slotGain[(size_t) s].setTargetValue(p.gain[(size_t) s]);
        masterGain.setTargetValue(p.master);
        const int total = out.getNumSamples(), chans = out.getNumChannels();
        const double bps = playing ? bpm / (60.0 * hostSr) : 0.0;   // beats per sample
        int ni = 0;
        for (int start = 0; start < total; start += kChunk) {
            const int n = std::min(kChunk, total - start);
            const double p0 = ppq + start * bps;
            int nj = ni;
            while (nj < numNotes && notes[nj].sample < start + n) ++nj;
            chunk(n, playing, p0, p0 + n * bps, bps, p, notes + ni, nj - ni, start);
            ni = nj;
            if (chans <= 0) continue;
            float* L = out.getWritePointer(0, start);
            float* R = chans > 1 ? out.getWritePointer(1, start) : nullptr;
            for (int i = 0; i < n; ++i) {
                const float g = masterGain.getNextValue();
                if (R != nullptr) { L[i] = mixL[i] * g; R[i] = mixR[i] * g; }
                else L[i] = 0.5f * (mixL[i] + mixR[i]) * g;
            }
            for (int c = 2; c < chans; ++c) out.clear(c, start, n);
        }
        uiPlaying = playing;
        uiPpq = ppq + total * bps;
    }

private:
    void chunk(int n, bool playing, double p0, double p1, double bps, const BlockParams& p, const NoteHit* notes, int numNotes, int base) {
        std::fill(mixL, mixL + n, 0.0f); std::fill(mixR, mixR + n, 0.0f);
        if (playing != wasPlaying) {
            if (!playing) for (auto& sp : players) sp.cutAll(cutFade);   // transport stopped: fade everything
            jumped = true;
            wasPlaying = playing;
        }
        if (playing && std::abs(p0 - expectedP0) > 0.01) jumped = true;   // the host jumped or looped
        expectedP0 = p1;
        const EngineState* st = active.get();
        for (int s = 0; s < kNumSlots; ++s) {
            auto& sp = players[(size_t) s];
            std::fill(slotL, slotL + n, 0.0f); std::fill(slotR, slotR + n, 0.0f);
            // The pattern's steps in this chunk (none while stopped or with MIDI ONLY on), merged in time with the notes.
            bool steps = false;
            juce::int64 k = 0, patLen = 1;
            double stepBeats = 1.0;
            if (playing && st != nullptr) {
                const auto& sm = st->model.slots[(size_t) s];
                const int grid = sm.loopMode ? sm.loop.grid : sm.shot.grid;
                stepBeats = 4.0 / grid;
                const auto first = (juce::int64) std::ceil(p0 / stepBeats - 1e-6);
                if (jumped || grid != sp.grid || !p.patterns) sp.lastStep = first - 1;
                sp.grid = grid;
                patLen = (juce::int64) std::max(1, p.bars) * grid;
                k = std::max(first, sp.lastStep + 1);
                steps = p.patterns;
            }
            int cursor = 0, ni = 0;
            for (;;) {
                while (ni < numNotes && notes[ni].slot != s) ++ni;
                const bool stepDue = steps && (double) k * stepBeats < p1;
                if (!stepDue && ni >= numNotes) break;
                const int stepAt = stepDue ? juce::jlimit(0, n - 1, (int) std::llround(((double) k * stepBeats - p0) / bps)) : n;
                const int noteAt = ni < numNotes ? juce::jlimit(0, n - 1, notes[ni].sample - base) : n;
                const int at = std::min(stepAt, noteAt);
                renderVoices(sp, cursor, at);
                cursor = std::max(cursor, at);
                if (stepDue && stepAt <= noteAt) {
                    trigger(s, sp, *st, (int) (((k % patLen) + patLen) % patLen), p);
                    sp.lastStep = k++;
                } else {
                    if (st != nullptr) noteOn(s, sp, *st, notes[ni].gain, playing, p0 + at * bps, p);
                    ++ni;
                }
            }
            renderVoices(sp, cursor, n);
            auto& g = slotGain[(size_t) s];
            for (int i = 0; i < n; ++i) { const float gk = g.getNextValue(); mixL[i] += slotL[i] * gk; mixR[i] += slotR[i] * gk; }
        }
        jumped = false;
    }

    void trigger(int s, SlotPlayer& sp, const EngineState& st, int step, const BlockParams& p) {
        const auto& sm = st.model.slots[(size_t) s];
        if (!sm.loopMode) {
            const int vel = sm.shot.vel[(size_t) step];
            if (vel == 0) return;                       // an empty step lets the last hit ring
            playShot(s, sp, st, (float) vel / 255.0f, p);
            return;
        }
        const auto& lp = sm.loop;
        const auto& smp = st.loop[(size_t) s];
        if (smp == nullptr || lp.slices() <= 0 || (lp.flags[(size_t) step] & kMute) != 0) { sp.cutAll(cutFade); return; }
        playSlice(sp, smp, lp, step, smp->sr / hostSr * p.pitch[(size_t) s], 1.0f);
    }

    // A note from the song. A SHOT slot plays its hit; a LOOP slot plays the slice of the step the song is
    // nearest to, with that step's reverse and copied slice (also on a muted step). Stopped: the whole loop once.
    void noteOn(int s, SlotPlayer& sp, const EngineState& st, float gain, bool playing, double ppq, const BlockParams& p) {
        const auto& sm = st.model.slots[(size_t) s];
        if (!sm.loopMode) { playShot(s, sp, st, gain, p); return; }
        const auto& lp = sm.loop;
        const auto& smp = st.loop[(size_t) s];
        if (smp == nullptr || lp.slices() <= 0) return;
        const double rate = smp->sr / hostSr * p.pitch[(size_t) s];
        if (!playing) {
            sp.cutAll(cutFade);
            sp.grab().start(smp, false, 0, (int) std::lround(smp->loopLength(lp.bpm, lp.beats)), rate, gain, sliceFadeIn, ++sp.counter);
            return;
        }
        const auto k = (juce::int64) std::llround(ppq * lp.grid / 4.0);
        const auto patLen = (juce::int64) std::max(1, p.bars) * lp.grid;
        playSlice(sp, smp, lp, (int) (((k % patLen) + patLen) % patLen), rate, gain);
    }

    void playShot(int s, SlotPlayer& sp, const EngineState& st, float gain, const BlockParams& p) {
        sp.cutAll(cutFade);
        const auto& smp = st.shot[(size_t) s];
        if (smp == nullptr) return;
        sp.grab().start(smp, false, 0, std::numeric_limits<int>::max(), smp->sr / hostSr * p.pitch[(size_t) s], gain, 8, ++sp.counter);
    }

    void playSlice(SlotPlayer& sp, const std::shared_ptr<const Sample>& smp, const LoopPat& lp, int step, double rate, float gain) {
        const int L = lp.slices();
        const int slice = lp.sliceAt(step);
        const double len = smp->loopLength(lp.bpm, lp.beats);
        const int a = (int) std::lround(slice * len / L);
        const int b = std::max(a + 1, (int) std::lround((slice + 1) * len / L));
        const bool rev = (lp.flags[(size_t) step] & kRev) != 0;
        const int from = rev ? smp->length - b : a, to = rev ? smp->length - a : b;
        // The slice carries straight on from the one playing (the loop's own order at its own tempo):
        // keep that voice running, so the untouched parts of a loop play exactly as recorded.
        if (Voice* cur = sp.current(); cur != nullptr && cur->smp == smp && cur->reversed == rev && std::abs(cur->gain - gain) < 1e-4f
            && std::abs(cur->rate - rate) < 1e-9 && std::abs(cur->readPos - from) <= 4 + (int) std::ceil(rate)) {
            cur->sliceEnd = to;
            return;
        }
        sp.cutAll(cutFade);
        sp.grab().start(smp, rev, from, to, rate, gain, sliceFadeIn, ++sp.counter);
    }

    void renderVoices(SlotPlayer& sp, int from, int to) {
        if (to <= from) return;
        for (auto& v : sp.voices) if (v.active) renderVoice(v, slotL + from, slotR + from, to - from);
    }

    void renderVoice(Voice& v, float* L, float* R, int n) {
        const int avail = v.srcLen - v.readPos;
        if (avail <= 0) { v.stop(); return; }
        const int used = v.interp[0].process(v.rate, v.src[0] + v.readPos, tmpL, n, avail, 0);
        v.interp[1].process(v.rate, v.src[1] + v.readPos, tmpR, n, avail, 0);
        int fadeAt = n;
        if (v.outStep <= 0.0f && v.sliceEnd < std::numeric_limits<int>::max()) {
            const double ahead = (double) ((juce::int64) v.sliceEnd + v.grace - v.readPos) / v.rate;
            fadeAt = ahead <= 0.0 ? 0 : (int) std::min<double>(n, ahead);
        }
        for (int i = 0; i < n; ++i) {
            if (i == fadeAt) v.fadeOut(cutFade);
            float e = v.gain;
            if (v.inGain < 1.0f) { e *= v.inGain; v.inGain = std::min(1.0f, v.inGain + v.inStep); }
            if (v.outStep > 0.0f) {
                v.outGain -= v.outStep;
                if (v.outGain <= 0.0f) { v.stop(); return; }
                e *= v.outGain;
            }
            L[i] += tmpL[i] * e; R[i] += tmpR[i] * e;
        }
        v.readPos += used;
        if (v.readPos >= v.srcLen) v.stop();
    }

    double hostSr = 44100.0;
    int cutFade = 132, sliceFadeIn = 44;
    bool wasPlaying = false, jumped = true;
    double expectedP0 = 0.0;
    std::array<SlotPlayer, (size_t) kNumSlots> players;
    std::array<juce::SmoothedValue<float>, (size_t) kNumSlots> slotGain;
    juce::SmoothedValue<float> masterGain;
    float slotL[kChunk] {}, slotR[kChunk] {}, mixL[kChunk] {}, mixR[kChunk] {}, tmpL[kChunk] {}, tmpR[kChunk] {};

    juce::SpinLock swapLock;
    std::shared_ptr<const EngineState> incoming, active;
    juce::CriticalSection gcLock;
    std::vector<std::shared_ptr<const EngineState>> graveyard;
};

} // namespace myc
