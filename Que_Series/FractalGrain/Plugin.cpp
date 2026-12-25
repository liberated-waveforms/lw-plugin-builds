// Fractal Grain: proof of concept for the Spectral Grain 3D idea (IDEA.md), in 2D.
// Plane = the loaded sample's spectrogram (x = time, y = frequency).
// The Julia set (Fractal Filters' formula and constant mapping) is laid over it.
// Playheads move by inverse Julia iteration z -> +/- sqrt(z - c): every step each
// playhead bifurcates into two, so grains branch the way the set branches.
// Grain voice (window, shape curve, volume variation) follows Granulator III's gen~ code.
// This is the copy for the store: the sound code is Development/Spectral_Grain_3D_Synth untouched, only the window is new.
#include "../Shared/QueWindow.h"
#include <juce_dsp/juce_dsp.h>
#include <complex>

using namespace juce;
using cd = std::complex<double>;

namespace col
{
    const Colour black (0xff000000), bone (0xfff5f5dc), purple (0xffb612e5), lime (0xffa3ff12);
}

static const StringArray scaleNames { "None", "Chrom", "Maj", "Min", "PMaj", "PMin", "Whole", "Dim",
                                      "4", "5", "6", "7", "8", "9", "10", "11", "Oct" };
// What the playheads do at the end of the tree: start over, turn around, or stop there.
static const StringArray playModeNames { "Loop", "Bounce", "Once" };

//==============================================================================
static AudioProcessorValueTreeState::ParameterLayout makeLayout()
{
    std::vector<std::unique_ptr<RangedAudioParameter>> p;
    auto f = [&] (const char* id, const char* name, float lo, float hi, float def, float centre = -1.f, float step = 0.f)
    {
        NormalisableRange<float> r (lo, hi, step);
        if (centre > 0.f) r.setSkewForCentre (centre);
        p.push_back (std::make_unique<AudioParameterFloat> (ParameterID { id, 1 }, name, r, def));
    };
    // Grain engine (Granulator III ranges)
    f ("position", "Position", 0, 100, 50);
    f ("size", "Grain Size", 2, 2000, 250, 200);
    f ("shape", "Shape", 0, 100, 50);
    f ("density", "Density", 2, 20, 4);
    f ("heads", "Max Playheads", 1, 64, 16, -1, 1);
    f ("transpose", "Transpose", -24, 24, 0, -1, 1);
    f ("volume", "Volume", -60, 6, -12);
    f ("volvar", "Volume Variation", 0, 24, 0);
    f ("spread", "Stereo Spread", 0, 100, 50);
    f ("voices", "Voices", 1, 8, 4, -1, 1);
    f ("travel", "Step Time", 0, 4000, 250, 400);   // ms the playheads take per bifurcation; 0 = only Position moves them
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { "reverse", 1 }, "Reverse", false));
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { "playmode", 1 }, "Playback", playModeNames, 0));
    // Julia plane (Fractal Filters mapping)
    f ("ja", "Julia A", -1, 1, -0.95f);
    f ("jb", "Julia B", -1, 1, 0.01f);
    f ("zoom", "Zoom", 0.1f, 4, 0.33f, 0.6f);
    f ("xoff", "X Offset", -1.5f, 1.5f, 0);
    f ("yoff", "Y Offset", -1.5f, 1.5f, 0);
    f ("iter", "Iterations", 5, 100, 30, -1, 1);
    f ("lownote", "Low Freq", 0, 135, 24, -1, 1);
    f ("highnote", "High Freq", 0, 135, 120, -1, 1);
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { "scale", 1 }, "Scale", scaleNames, 0));
    f ("tonic", "Tonic", 0, 11, 0, -1, 1);
    f ("q", "Band Q", 7, 4000, 23.6f, 60);
    f ("fmix", "Band Mix", 0, 100, 100);
    f ("wet", "Band Gain", -70, 30, 6);
    // Amp envelope
    f ("att", "Attack", 0, 5000, 5, 300);
    f ("dec", "Decay", 0, 5000, 300, 500);
    f ("sus", "Sustain", 0, 1, 1);
    f ("rel", "Release", 0, 10000, 600, 800);
    return { p.begin(), p.end() };
}

//==============================================================================
struct SampleData
{
    AudioBuffer<float> audio;
    double sr = 44100.0;
    static constexpr int fftOrder = 11, fftSize = 1 << fftOrder, bins = fftSize / 2 + 1;
    int cols = 0;
    std::vector<float> mag;   // cols * bins, normalised log magnitude 0..1
    String path;
};

// Fractal Filters: jsA = sign*|A|^4, jsB = sign*|B|^0.4; window width = 1/zoom.
struct Plane
{
    double w, loX, loY; cd c;
    // The fractal is fixed on the spectrogram: x = time across the plane.
    double timeOf (double re) const { return (re - loX) / w; }
    double reOf (double t) const { return loX + t * w; }
    static Plane from (AudioProcessorValueTreeState& s)
    {
        auto v = [&] (const char* id) { return (double) s.getRawParameterValue (id)->load(); };
        Plane p;
        p.w = 1.0 / v ("zoom");
        p.loX = -p.w * 0.5 + v ("xoff");
        p.loY = -p.w * 0.5 + v ("yoff");
        const double a = v ("ja"), b = v ("jb");
        p.c = { (a < 0 ? -1.0 : 1.0) * std::pow (std::abs (a), 4.0), (b < 0 ? -1.0 : 1.0) * std::pow (std::abs (b), 0.4) };
        return p;
    }
};

// Fractal Filters quantiser: Maj/Min/PMaj/PMin from a table, equal intervals = scale - 4, tonic after.
static double quantise (double note, int scale, int tonic)
{
    static const std::vector<int> sets[4] = { { 0, 2, 4, 5, 7, 9, 11 }, { 0, 2, 3, 5, 7, 8, 10 }, { 0, 2, 4, 7, 9 }, { 0, 3, 5, 7, 10 } };
    if (scale == 0) return note;
    if (scale == 1) return std::round (note) + tonic;
    if (scale >= 2 && scale <= 5)
    {
        const double oct = std::floor (note / 12.0), pc = note - oct * 12.0;
        double best = 0, bd = 1e9;
        for (int d : sets[scale - 2]) for (int o = 0; o <= 1; ++o)
            if (std::abs (pc - (d + 12 * o)) < bd) { bd = std::abs (pc - (d + 12 * o)); best = d + 12 * o; }
        return oct * 12.0 + best + tonic;
    }
    const int interv = scale - 4;
    return std::round (note / interv) * interv + tonic;
}

//==============================================================================
class FractalGrainProcessor : public AudioProcessor
{
public:
    static constexpr int gridN = 48, pathSteps = 14, segPts = 17;
    static constexpr int maxHeads = 64, maxGrains = 768, maxVoices = 8, maxShown = 512;

    FractalGrainProcessor()
        : AudioProcessor (BusesProperties().withOutput ("Output", AudioChannelSet::stereo(), true)),
          apvts (*this, nullptr, "PARAMS", makeLayout())
    {
        formats.registerBasicFormats();
    }

    const String getName() const override { return "Fractal Grain"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 2.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const String getProgramName (int) override { return {}; }
    void changeProgramName (int, const String&) override {}
    bool hasEditor() const override { return true; }
    AudioProcessorEditor* createEditor() override;

    bool isBusesLayoutSupported (const BusesLayout& l) const override
    {
        return l.getMainOutputChannelSet() == AudioChannelSet::stereo();
    }

    void prepareToPlay (double sr, int) override
    {
        hostSr = sr;
        for (auto& v : voices) { v.env.setSampleRate (sr); v.active = false; }
        for (auto& g : grains) g.active = false;
    }
    void releaseResources() override {}

    //--------------------------------------------------------------------------
    bool loadSample (const File& file)
    {
        std::unique_ptr<AudioFormatReader> r (formats.createReaderFor (file));
        if (r == nullptr || r->lengthInSamples < 16) return false;
        auto d = std::make_shared<SampleData>();
        const int len = (int) std::min<int64> (r->lengthInSamples, (int64) (r->sampleRate * 600));
        d->audio.setSize (2, len);
        r->read (&d->audio, 0, len, 0, true, true);
        if (r->numChannels == 1) d->audio.copyFrom (1, 0, d->audio, 0, 0, len);
        d->sr = r->sampleRate;
        d->path = file.getFullPathName();
        computeSpectrogram (*d);
        {
            const SpinLock::ScopedLockType l (sampleLock);
            previous = sample;
            sample = d;
        }
        sampleVersion++;
        return true;
    }

    std::shared_ptr<SampleData> getSample() { const SpinLock::ScopedLockType l (sampleLock); return sample; }

    //--------------------------------------------------------------------------
    void processBlock (AudioBuffer<float>& buffer, MidiBuffer& midi) override
    {
        ScopedNoDenormals nd;
        buffer.clear();
        std::shared_ptr<SampleData> s;
        {
            const SpinLock::ScopedTryLockType l (sampleLock);
            if (l.isLocked()) s = sample;
        }
        readParams();
        int pos = 0;
        for (const auto meta : midi)
        {
            render (buffer, s.get(), pos, meta.samplePosition);
            pos = meta.samplePosition;
            handleMidi (meta.getMessage());
        }
        render (buffer, s.get(), pos, buffer.getNumSamples());
        publishHeads();
    }

    //--------------------------------------------------------------------------
    void getStateInformation (MemoryBlock& dest) override
    {
        auto state = apvts.copyState();
        if (auto s = getSample()) state.setProperty ("samplePath", s->path, nullptr);
        if (auto xml = state.createXml()) copyXmlToBinary (*xml, dest);
    }
    void setStateInformation (const void* data, int size) override
    {
        if (auto xml = getXmlFromBinary (data, size))
        {
            auto state = ValueTree::fromXml (*xml);
            apvts.replaceState (state);
            const String path = state.getProperty ("samplePath").toString();
            if (path.isNotEmpty()) MessageManager::callAsync ([this, path] { loadSample (File (path)); });
        }
    }

    AudioProcessorValueTreeState apvts;
    std::atomic<int> sampleVersion { 0 };
    std::array<std::atomic<float>, maxShown * 2> shownHeads {};
    std::atomic<int> numShown { 0 };

private:
    // Scratch for buildPath (audio thread only).
    std::vector<cd> chainCur = std::vector<cd> ((size_t) maxHeads * (pathSteps + 2));
    std::vector<cd> chainNext = std::vector<cd> ((size_t) maxHeads * (pathSteps + 2));
    std::vector<cd> candPoly = std::vector<cd> ((size_t) maxHeads * 2 * segPts);
    std::vector<cd> candChain = std::vector<cd> ((size_t) maxHeads * 2 * (pathSteps + 2));
    std::array<float, maxHeads * 2> candScore {};
    std::array<int, maxHeads * 2> candCell {}, candParent {};
    struct Voice
    {
        bool active = false;
        int note = -1;
        float vel = 1.f, envVal = 0.f;
        ADSR env;
        double countdown = 0, ratio = 1;
        // The note's bifurcation tree: pathSteps levels; every node is a curve (segPts points)
        // from its parent's pinch point to its own, and remembers its parent one level up.
        std::vector<cd> pathPoly = std::vector<cd> ((size_t) pathSteps * maxHeads * segPts);
        std::vector<uint8> pathParent = std::vector<uint8> ((size_t) pathSteps * maxHeads);
        std::array<int, pathSteps> pathCount {};
        double sinceBuild = 1.0e9;
        double travel = 0, posSm = -1, lastU = 0;
        int64 seed = 1;
        bool pathDirty = false;   // same random choices every time this note's path is regrown
        int dir = 1;
        uint64 age = 0;
        std::array<cd, maxHeads> heads {};
        int numHeads = 0;
        // Modified inverse iteration: how often each cell of the plane has been visited this note.
        std::array<uint16, gridN * gridN> visits {};
    };
    struct Grain
    {
        bool active = false;
        int voice = 0;
        double pos = 0, rate = 1, phase = 0, inc = 0;
        float amp = 0, gl = 0, gr = 0;
        double b0 = 0, b2 = 0, a1 = 0, a2 = 0;
        double z[2][2] {};
    };

    // Granulator III window: sin(pi * phase^k), k = (s*9.9/(10-9s) + 0.1)^1.5, s = Shape/100.
    void rebuildWindow (float shape)
    {
        if (shape == windowShape) return;
        windowShape = shape;
        const double s = shape / 100.0;
        const double t = s * 9.9 / (10.0 - 9.0 * s);
        const double k = std::pow (t + 0.1, 1.5);
        for (int i = 0; i <= windowSize; ++i)
            window[(size_t) i] = (float) jmax (0.0, std::sin (MathConstants<double>::pi * std::pow (i / (double) windowSize, k)));
    }

    void readParams()
    {
        auto v = [&] (const char* id) { return apvts.getRawParameterValue (id)->load(); };
        pr.position = v ("position") / 100.f;
        pr.sizeMs = v ("size");
        pr.density = v ("density");
        pr.heads = (int) v ("heads");
        pr.transpose = v ("transpose");
        pr.volume = Decibels::decibelsToGain (v ("volume"));
        pr.volvar = v ("volvar");
        pr.spread = v ("spread") / 100.f;
        pr.voices = (int) v ("voices");
        pr.reverse = v ("reverse") > 0.5f;
        pr.travelMs = v ("travel");
        pr.playMode = (int) v ("playmode");
        pr.low = v ("lownote");
        pr.high = v ("highnote");
        pr.scale = (int) v ("scale");
        pr.tonic = (int) v ("tonic");
        pr.q = v ("q");
        pr.fmix = v ("fmix") / 100.f;
        pr.wet = Decibels::decibelsToGain (v ("wet"));
        const Plane np = Plane::from (apvts);
        // Fractal knobs moved (or the playhead cap): regrow the held notes' paths so they follow live.
        if (np.c != plane.c || np.w != plane.w || np.loX != plane.loX || np.loY != plane.loY || pr.heads != lastHeads)
            for (auto& vc : voices) vc.pathDirty = true;
        lastHeads = pr.heads;
        plane = np;
        rebuildWindow (v ("shape"));
        ADSR::Parameters ap { v ("att") / 1000.f, v ("dec") / 1000.f, v ("sus"), v ("rel") / 1000.f };
        for (auto& vc : voices) vc.env.setParameters (ap);
    }

    void handleMidi (const MidiMessage& m)
    {
        if (m.isNoteOn())
        {
            Voice* target = nullptr;
            for (int i = 0; i < pr.voices; ++i) if (! voices[(size_t) i].active) { target = &voices[(size_t) i]; break; }
            if (target == nullptr)
            {
                target = &voices[0];
                for (int i = 0; i < pr.voices; ++i) if (voices[(size_t) i].age < target->age) target = &voices[(size_t) i];
            }
            target->active = true;
            target->note = m.getNoteNumber();
            target->vel = m.getFloatVelocity();
            target->age = ++ageCounter;
            target->countdown = 0;
            target->travel = 0;
            target->posSm = -1;
            target->dir = 1;
            target->seed = rng.nextInt64();
            buildPath (*target);
            target->env.reset();
            target->env.noteOn();
        }
        else if (m.isNoteOff())
        {
            for (auto& vc : voices) if (vc.active && vc.note == m.getNoteNumber()) vc.env.noteOff();
        }
        else if (m.isAllNotesOff() || m.isAllSoundOff())
        {
            for (auto& vc : voices) vc.env.noteOff();
        }
    }

    // The bifurcation tree. The fractal first pinches in two at the critical point 0; the two
    // halves pinch again at the preimages of 0 (+/- sqrt(-c)), and so on: the pinch points are the
    // iterated preimages of 0. A node at depth L is reached by pulling the base curve 0 -> +/-q
    // (q = sqrt(-c)) back through its parent's L inverse branches z -> +/- sqrt(z - c), choosing at
    // every point the branch nearest the previous point, so each node is a continuous curve that
    // starts where its parent ended and bends along the arms of the set (pullback of the spine,
    // as in Hubbard-tree constructions). Past the head cap, the children landing in the
    // least-visited cells of the plane survive.
    void buildPath (Voice& vc)
    {
        vc.visits.fill (0);
        vc.pathDirty = false;
        vc.sinceBuild = 0;
        Random jitter (vc.seed);
        const int cap = jlimit (2, maxHeads, pr.heads);
        cd q = std::sqrt (-plane.c);
        if (std::abs (q) < 1.0e-3) q = { 0.5, 0.0 };
        constexpr int CL = pathSteps + 2;
        auto cellOf = [&] (cd z)
        {
            const double rx = (z.real() - plane.loX) / plane.w, fy = (z.imag() - plane.loY) / plane.w;
            if (rx < 0 || rx >= 1 || fy < 0 || fy >= 1) return -1;
            return (int) (fy * gridN) * gridN + (int) (rx * gridN);
        };
        // chain[j] = where the node's curve starts after j inverse steps; chain[0] = 0.
        int n = 1;
        chainCur[0] = 0;
        for (int L = 0; L < pathSteps; ++L)
        {
            int m = 0;
            for (int h = 0; h < n; ++h)
            {
                const cd* ch = &chainCur[(size_t) h * CL];
                for (const double b : { 1.0, -1.0 })
                {
                    cd* poly = &candPoly[(size_t) m * segPts];
                    cd* nch = &candChain[(size_t) m * CL];
                    for (int i = 0; i < segPts; ++i) poly[i] = q * (b * i / (segPts - 1));
                    nch[0] = 0;
                    nch[1] = poly[segPts - 1];
                    for (int j = 1; j <= L; ++j)
                    {
                        cd prev = ch[j];
                        for (int i = 0; i < segPts; ++i)
                        {
                            cd r = std::sqrt (poly[i] - plane.c);
                            if (std::abs (-r - prev) < std::abs (r - prev)) r = -r;
                            poly[i] = prev = r;
                        }
                        nch[j + 1] = poly[segPts - 1];
                    }
                    const int cell = cellOf (poly[segPts - 1]);
                    candCell[(size_t) m] = cell;
                    candScore[(size_t) m] = (cell < 0 ? 1.0e6f : (float) vc.visits[(size_t) cell]) + jitter.nextFloat() * 0.3f;
                    candParent[(size_t) m] = h;
                    ++m;
                }
            }
            // Every parent keeps its better child; leftover slots go to the best of the others.
            int pick[maxHeads * 2], np = 0;
            if (m <= cap) for (int i = 0; i < m; ++i) pick[np++] = i;
            else
            {
                int rest[maxHeads * 2], nr = 0;
                for (int i = 0; i < m; i += 2)
                {
                    const bool second = candScore[(size_t) i + 1] < candScore[(size_t) i];
                    pick[np++] = i + (second ? 1 : 0);
                    rest[nr++] = i + (second ? 0 : 1);
                }
                std::sort (rest, rest + nr, [&] (int x, int y) { return candScore[(size_t) x] < candScore[(size_t) y]; });
                for (int i = 0; i < nr && np < cap; ++i) pick[np++] = rest[i];
            }
            for (int i = 0; i < np; ++i)
            {
                const int ci = pick[i];
                std::copy_n (&candPoly[(size_t) ci * segPts], segPts, &vc.pathPoly[((size_t) L * maxHeads + (size_t) i) * segPts]);
                std::copy_n (&candChain[(size_t) ci * CL], CL, &chainNext[(size_t) i * CL]);
                vc.pathParent[(size_t) L * maxHeads + (size_t) i] = (uint8) candParent[(size_t) ci];
                if (candCell[(size_t) ci] >= 0)
                {
                    auto& v = vc.visits[(size_t) candCell[(size_t) ci]];
                    if (v < 65535) ++v;
                }
            }
            vc.pathCount[(size_t) L] = np;
            std::swap (chainCur, chainNext);
            n = np;
        }
    }

    // Move along the path (Step Time + Position) and lay a grain at every playhead. Each playhead
    // glides from its parent to itself, so sideways motion plays the sample forwards or backwards
    // and vertical motion sweeps the band through the spectrum.
    void advanceVoice (int vi, const SampleData* s, double grainEvery)
    {
        auto& vc = voices[(size_t) vi];
        vc.sinceBuild += 1.0;
        if (vc.pathDirty && vc.sinceBuild > hostSr * 0.02) buildPath (vc);   // regrow at most every 20 ms
        const double S = pathSteps;
        if (vc.posSm < 0) vc.posSm = pr.position;
        vc.posSm += (pr.position - vc.posSm) * 0.0005;
        if (pr.travelMs > 0.5f) vc.travel += 1.0 / (pr.travelMs * 0.001 * hostSr);
        // Loop: wrap back to the centre. Bounce: run back down the same branches (the way back
        // plays reversed). Once: stop at the tips and go quiet.
        const double raw = vc.posSm * S + vc.travel, endU = S - 1.0e-9;
        double u;
        bool ended = false;
        if (pr.playMode == 1)
        {
            u = std::fmod (raw, 2.0 * S);
            if (u < 0) u += 2.0 * S;
            if (u >= S) u = 2.0 * S - u;
        }
        else if (pr.playMode == 2)
        {
            u = jmax (0.0, raw);
            ended = u >= endU;
        }
        else
        {
            u = std::fmod (raw, S);
            if (u < 0) u += S;
        }
        u = jmin (u, endU);
        double du = u - vc.lastU;
        if (pr.playMode == 0) { if (du > S * 0.5) du -= S; else if (du < -S * 0.5) du += S; }
        if (du > 1e-9) vc.dir = 1; else if (du < -1e-9) vc.dir = -1;
        vc.lastU = u;

        // Playheads ride their node's curve: level k, fraction fr of the way to the next pinch.
        const int k = jlimit (0, pathSteps - 1, (int) u);
        const double x = (u - k) * (segPts - 1);
        const int i0 = jlimit (0, segPts - 2, (int) x);
        const double t = x - i0;
        const int n = vc.pathCount[(size_t) k];
        vc.numHeads = n;
        const bool lay = s != nullptr && ! ended && (vc.countdown -= 1.0) <= 0.0;
        if (lay) vc.countdown += grainEvery;
        for (int h = 0; h < n; ++h)
        {
            const cd* p = &vc.pathPoly[((size_t) k * maxHeads + (size_t) h) * segPts];
            const cd z = p[i0] + (p[i0 + 1] - p[i0]) * t;
            vc.heads[(size_t) h] = z;
            if (lay)
            {
                const double dx = (p[i0 + 1].real() - p[i0].real()) * vc.dir;
                spawnGrain (vi, z, *s, n, dx < 0 ? -1.0 : 1.0);
            }
        }
    }

    void spawnGrain (int vi, cd z, const SampleData& s, int siblings, double direction)
    {
        const double rx = (z.real() - plane.loX) / plane.w;
        const double fy = (z.imag() - plane.loY) / plane.w;
        if (rx < 0 || rx > 1 || fy < 0 || fy > 1) return;
        const double tx = plane.timeOf (z.real());   // playhead outside the visible plane: silent
        Grain* g = nullptr;
        for (auto& gg : grains) if (! gg.active) { g = &gg; break; }
        if (g == nullptr) return;

        auto& vc = voices[(size_t) vi];
        const double len = s.audio.getNumSamples();
        const double grainLen = jmax (8.0, pr.sizeMs * 0.001 * hostSr);
        g->active = true;
        g->voice = vi;
        g->rate = vc.ratio * (s.sr / hostSr) * direction * (pr.reverse ? -1.0 : 1.0);
        g->pos = tx * (len - 1);
        g->phase = 0;
        g->inc = 1.0 / grainLen;
        // Granulator III volume variation: random dB offset per grain.
        const float vv = pr.volvar * (rng.nextFloat() * 2.f - 1.f);
        g->amp = (float) (pr.volume * vc.vel * Decibels::decibelsToGain (vv) / std::sqrt ((double) siblings * pr.density * 0.5 + 1.0));
        const float pan = 0.5f + (rng.nextFloat() - 0.5f) * pr.spread;
        g->gl = std::cos (pan * MathConstants<float>::halfPi);
        g->gr = std::sin (pan * MathConstants<float>::halfPi);
        // Band at the playhead's height (Fractal Filters note range + quantiser), moved with the grain's pitch.
        const double note = quantise (pr.low + fy * (pr.high - pr.low), pr.scale, pr.tonic);
        const double f = jlimit (20.0, hostSr * 0.45, 440.0 * std::pow (2.0, (note - 69.0) / 12.0) * vc.ratio);
        const double w0 = MathConstants<double>::twoPi * f / hostSr, alpha = std::sin (w0) / (2.0 * pr.q), a0 = 1.0 + alpha;
        g->b0 = alpha / a0; g->b2 = -alpha / a0; g->a1 = -2.0 * std::cos (w0) / a0; g->a2 = (1.0 - alpha) / a0;
        std::memset (g->z, 0, sizeof (g->z));
    }

    void render (AudioBuffer<float>& out, const SampleData* s, int start, int end)
    {
        if (end <= start) return;
        auto* L = out.getWritePointer (0);
        auto* R = out.getWritePointer (1);
        const double grainLen = jmax (8.0, pr.sizeMs * 0.001 * hostSr);
        const double grainEvery = grainLen / jmax (1.f, pr.density);
        for (int i = start; i < end; ++i)
        {
            for (int vi = 0; vi < maxVoices; ++vi)
            {
                auto& vc = voices[(size_t) vi];
                if (! vc.active) continue;
                vc.envVal = vc.env.getNextSample();
                if (! vc.env.isActive()) { vc.active = false; continue; }
                vc.ratio = std::pow (2.0, (vc.note - 60 + pr.transpose) / 12.0);
                advanceVoice (vi, s, grainEvery);
            }
            if (s == nullptr) continue;
            const float* dl = s->audio.getReadPointer (0);
            const float* dr = s->audio.getReadPointer (1);
            const int len = s->audio.getNumSamples();
            double sl = 0, sr = 0;
            for (auto& g : grains)
            {
                if (! g.active) continue;
                const int ip = (int) std::floor (g.pos);
                double xl = 0, xr = 0;
                if (ip >= 0 && ip + 1 < len)
                {
                    const double fr = g.pos - ip;
                    xl = dl[ip] + fr * (dl[ip + 1] - dl[ip]);
                    xr = dr[ip] + fr * (dr[ip + 1] - dr[ip]);
                }
                const double wpos = g.phase * windowSize;
                const int wi = (int) wpos;
                const double win = window[(size_t) wi] + (wpos - wi) * (window[(size_t) wi + 1] - window[(size_t) wi]);
                const double a = win * g.amp * voices[(size_t) g.voice].envVal;
                xl *= a; xr *= a;
                const double yl = g.b0 * xl + g.z[0][0];
                g.z[0][0] = -g.a1 * yl + g.z[0][1];
                g.z[0][1] = g.b2 * xl - g.a2 * yl;
                const double yr = g.b0 * xr + g.z[1][0];
                g.z[1][0] = -g.a1 * yr + g.z[1][1];
                g.z[1][1] = g.b2 * xr - g.a2 * yr;
                sl += g.gl * (xl * (1.0 - pr.fmix) + yl * pr.fmix * pr.wet);
                sr += g.gr * (xr * (1.0 - pr.fmix) + yr * pr.fmix * pr.wet);
                g.pos += g.rate;
                g.phase += g.inc;
                if (g.phase >= 1.0) g.active = false;
            }
            L[i] += (float) sl;
            R[i] += (float) sr;
        }
    }

    void publishHeads()
    {
        int n = 0;
        for (auto& vc : voices)
            if (vc.active)
                for (int h = 0; h < vc.numHeads && n < maxShown; ++h, ++n)
                {
                    shownHeads[(size_t) n * 2].store ((float) plane.timeOf (vc.heads[(size_t) h].real()));
                    shownHeads[(size_t) n * 2 + 1].store ((float) ((vc.heads[(size_t) h].imag() - plane.loY) / plane.w));
                }
        numShown.store (n);
    }

    static void computeSpectrogram (SampleData& d)
    {
        const int len = d.audio.getNumSamples();
        d.cols = jlimit (1, 800, len / 256);
        d.mag.assign ((size_t) d.cols * SampleData::bins, 0.f);
        dsp::FFT fft (SampleData::fftOrder);
        dsp::WindowingFunction<float> win (SampleData::fftSize, dsp::WindowingFunction<float>::hann);
        std::vector<float> buf (SampleData::fftSize * 2);
        float peak = 1e-9f;
        for (int c = 0; c < d.cols; ++c)
        {
            const int centre = (int) ((c + 0.5) / d.cols * len);
            std::fill (buf.begin(), buf.end(), 0.f);
            for (int i = 0; i < SampleData::fftSize; ++i)
            {
                const int idx = centre - SampleData::fftSize / 2 + i;
                if (idx >= 0 && idx < len) buf[(size_t) i] = 0.5f * (d.audio.getSample (0, idx) + d.audio.getSample (1, idx));
            }
            win.multiplyWithWindowingTable (buf.data(), SampleData::fftSize);
            fft.performFrequencyOnlyForwardTransform (buf.data());
            for (int b = 0; b < SampleData::bins; ++b)
            {
                const float m = std::log10 (1.f + 100.f * buf[(size_t) b]);
                d.mag[(size_t) c * SampleData::bins + b] = m;
                peak = jmax (peak, m);
            }
        }
        for (auto& m : d.mag) m /= peak;
    }

    struct Params
    {
        float position = .5f, sizeMs = 250, density = 4, transpose = 0, volume = .25f, volvar = 0, spread = .5f;
        float low = 24, high = 120, q = 23.6f, fmix = 1, wet = 2;
        int heads = 16, voices = 4, scale = 0, tonic = 0;
        float travelMs = 250;
        int playMode = 0;   // 0 Loop, 1 Bounce, 2 Once
        bool reverse = false;
    } pr;
    int lastHeads = -1;

    static constexpr int windowSize = 1024;
    std::array<float, windowSize + 2> window {};
    float windowShape = -1.f;

    Plane plane {};
    double hostSr = 44100.0;
    std::array<Voice, maxVoices> voices;
    std::array<Grain, maxGrains> grains;
    uint64 ageCounter = 0;
    Random rng;

    AudioFormatManager formats;
    SpinLock sampleLock;
    std::shared_ptr<SampleData> sample, previous;
};

//==============================================================================
// The plane: spectrogram, Julia set on top, playheads as dots.
class PlaneView : public Component, public FileDragAndDropTarget, private Timer
{
public:
    explicit PlaneView (FractalGrainProcessor& p) : proc (p) { startTimerHz (30); }

    bool isInterestedInFileDrag (const StringArray&) override { return true; }
    void filesDropped (const StringArray& files, int, int) override
    {
        if (! files.isEmpty()) { proc.loadSample (File (files[0])); }
    }

    void paint (Graphics& g) override
    {
        g.fillAll (col::black);
        g.drawImage (image, getLocalBounds().toFloat());
        const int n = proc.numShown.load();
        g.setColour (col::lime);
        const float W = (float) getWidth(), H = (float) getHeight();
        for (int i = 0; i < n; ++i)
        {
            const float x = proc.shownHeads[(size_t) i * 2].load() * W;
            const float y = (1.f - proc.shownHeads[(size_t) i * 2 + 1].load()) * H;
            g.fillEllipse (x - 3.f, y - 3.f, 6.f, 6.f);
        }
        if (proc.getSample() == nullptr)
        {
            g.setColour (col::bone);
            g.setFont (que::mono (13.f, 0.04f));
            g.drawText ("IT IS EMPTY. DROP A SOUND IN.", getLocalBounds(), Justification::centred);
        }
        g.setColour (que::edge);
        g.drawRect (getLocalBounds());
    }

private:
    void timerCallback() override
    {
        auto& s = proc.apvts;
        auto v = [&] (const char* id) { return s.getRawParameterValue (id)->load(); };
        const String key = String (proc.sampleVersion.load()) + "|" + String (v ("ja")) + String (v ("jb")) + String (v ("zoom"))
                           + String (v ("xoff")) + String (v ("position")) + String (v ("yoff")) + String (v ("iter")) + String (v ("lownote"))
                           + String (v ("highnote")) + String (getWidth()) + String (getHeight());
        if (key != lastKey) { lastKey = key; renderImage(); }
        repaint();
    }

    void renderImage()
    {
        const int W = jmax (1, getWidth() / 2), H = jmax (1, getHeight() / 2);
        image = Image (Image::RGB, W, H, true);
        const Plane pl = Plane::from (proc.apvts);
        const int maxIter = (int) proc.apvts.getRawParameterValue ("iter")->load();
        const double low = proc.apvts.getRawParameterValue ("lownote")->load();
        const double high = proc.apvts.getRawParameterValue ("highnote")->load();
        auto s = proc.getSample();
        for (int y = 0; y < H; ++y)
        {
            const double fy = 1.0 - (y + 0.5) / H;
            const double im = pl.loY + fy * pl.w;
            int bin = -1;
            if (s != nullptr)
            {
                const double hz = 440.0 * std::pow (2.0, (low + fy * (high - low) - 69.0) / 12.0);
                bin = (int) std::round (hz / s->sr * SampleData::fftSize);
                if (bin >= SampleData::bins) bin = -1;
            }
            for (int x = 0; x < W; ++x)
            {
                const double tx = (x + 0.5) / W;
                // Fractal Filters cell: escape count n, value sqrt(n / maxIter), 0 inside the set.
                double a = pl.reOf (tx), b = im;
                int n = 0;
                bool escaped = false;
                for (; n < maxIter; ++n)
                {
                    const double na = a * a - b * b + pl.c.real();
                    b = 2.0 * a * b + pl.c.imag();
                    a = na;
                    if (a * a + b * b > 4.0) { escaped = true; break; }
                }
                const float julia = escaped ? std::sqrt ((float) n / (float) maxIter) : 0.f;
                float spec = 0.f;
                if (bin >= 0) spec = s->mag[(size_t) jmin (s->cols - 1, (int) (tx * s->cols)) * SampleData::bins + (size_t) bin];
                const Colour c = Colour (col::bone).withMultipliedBrightness (spec * 0.85f)
                                     .interpolatedWith (col::purple, julia * 0.7f);
                image.setPixelAt (x, y, c);
            }
        }
    }

    FractalGrainProcessor& proc;
    Image image;
    String lastKey;
};

//==============================================================================
struct GrainView : que::View
{
    explicit GrainView (FractalGrainProcessor& p) : plane (p) { addAndMakeVisible (plane); }
    bool update() override { return false; }
    void drawing (Graphics&, float, float) override {}
    void plot (Graphics&, Rectangle<int>) override {}
    void paint (Graphics&) override {}
    void resized() override { plane.setBounds (getLocalBounds()); }
    PlaneView plane;
};

AudioProcessorEditor* FractalGrainProcessor::createEditor()
{
    auto chooser = std::make_shared<std::unique_ptr<FileChooser>>();
    auto feed = [this, chooser]
    {
        *chooser = std::make_unique<FileChooser> ("Feed it a sound", File(), "*.wav;*.aif;*.aiff;*.flac;*.mp3");
        (*chooser)->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
                                 [this] (const FileChooser& fc) { if (fc.getResult().existsAsFile()) loadSample (fc.getResult()); });
    };
    return new que::Window (*this, apvts, { "Fractal Grain",
        { "It eats a sound and walks around inside.", "Feed it something you love.", "The dots know where they are going.", "There is no bottom.", "It has been here before." },
        { "ja", "Seed", "seed" },
        { { { "The feast", { { "position", "Where", "where" }, { "size", "Bite", "bite" }, { "shape", "Teeth", "teeth" }, { "density", "Crowd", "crowd" }, { "heads", "Walkers", "walkers" } } },
            { "Its temper", { { "transpose", "Gravity", "gravity" }, { "volvar", "Mood", "mood" }, { "spread", "Ears", "ears" }, { "travel", "Patience", "patience" } } } },
          { { "The hole", { { "jb", "Thorn", "thorn" }, { "zoom", "Fall", "fall" }, { "xoff", "Drift", "drift" }, { "yoff", "Sink", "sink" }, { "iter", "Deeper", "deeper" } } },
            { "What gets through", { { "lownote", "Floor", "floor" }, { "highnote", "Ceiling", "ceiling" }, { "tonic", "Home", "home" }, { "q", "Thread", "thread" } } } },
          { { "The light", { { "fmix", "Glow", "glow" }, { "wet", "Fever", "fever" } } }, { "Its life", { { "att", "Wake", "wake" }, { "dec", "Wilt", "wilt" }, { "sus", "Hover", "hover" }, { "rel", "Linger", "linger" } } },
            { "Daylight", { { "voices", "Hands", "hands" }, { "volume", "Shout", "shout" } } } } },
        { { "reverse", "Walk backwards" } },
        { { "scale", "Law", { "No law", "Every step", "Sunday", "Funeral", "Lullaby", "Desert", "Dream", "Bad stairs", "4 apart", "5 apart", "6 apart", "7 apart", "8 apart", "9 apart", "10 apart", "11 apart", "Twins" }, 140 },
          { "playmode", "At the edge", { "Come back", "Turn around", "Stay there" }, 140 } },
        1020, 750, 114, 46, { { "Feed it", feed } } }, std::make_unique<GrainView> (*this));
}

AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new FractalGrainProcessor(); }
