// Mycelia — the sample library. Part A (the groove) scans the psy packs listed in packs.txt and sorts every file
// into kick, bass, hats, clap, perc or fx. Part B (FX and percussion) scans the folders in partb.txt (all of
// ~/Music/Samples at first) into ethnic, toms, shaker, glitch, zap and sweep. Every sound is a loop or a
// one-shot; the result is cached in library.tsv.
#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <regex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace myc {

// Part A = the groove (slots 0-5). Part B = FX and percussion (slots 6-11), each part shows as six rows.
enum SlotId { Kick, Bass, Hats, Clap, Perc, Fx, Ethnic, Toms, Shaker, Glitch, Zap, Sweep, kNumSlots };
constexpr int kPartSize = 6;
inline bool inPartB(int s) { return s >= kPartSize; }
inline const char* slotName(int s) {
    static const char* n[] = { "KICK", "BASS", "HATS", "CLAP", "PERC", "FX", "ETHNIC", "TOMS", "SHAKER", "GLITCH", "ZAP", "SWEEP" };
    return n[juce::jlimit(0, kNumSlots - 1, s)];
}

enum StyleId { Progressive, FullOn, DarkForest, HiTech, Goa, kNumStyles };
inline juce::StringArray styleNames() { return { "Progressive", "Full-On", "Dark / Forest", "Hi-Tech", "Goa" }; }
struct StyleInfo { double lo, hi; const char* tag; };
inline StyleInfo styleInfo(int s) {
    static const StyleInfo t[] = {
        { 130.0, 140.0, "prog" },
        { 140.0, 148.0, "full.?on" },
        { 145.0, 165.0, "dark|forest|night" },
        { 165.0, 200.0, "hi.?tech|high.?tech" },
        { 138.0, 150.0, "goa" } };
    return t[juce::jlimit(0, kNumStyles - 1, s)];
}

struct Entry {
    juce::String path;        // absolute
    int slot = -1;
    bool loop = false;
    double bpm = 0.0;         // loops only
    int beats = 0;            // loops only
    double seconds = 0.0;
    juce::uint32 styles = 0;  // one bit per StyleId, from the pack and folder names
};

// ---- sorting by the pack maker's folder and file names ------------------------------------------------
inline int slotFromName(const std::string& s) {
    static const std::regex kick("kick|bassdrum|bass drum|(^|[^a-z])bd([^a-z]|$)");
    static const std::regex bass("bass|(^|[^a-z])sub([^a-z]|$)|subbass");
    static const std::regex clap("clap|snare|(^|[^a-z])snr([^a-z]|$)");
    static const std::regex crash("crash");
    static const std::regex hats("hat|(^|[^a-z])(hh|ch|oh)([^a-z]|$)|(^|[^a-z])rides?([^a-z]|$)|cymbal");
    static const std::regex perc("perc|(^|[^a-z])toms?([^a-z]|$)|conga|bongo|shaker|tamb|(^|[^a-z])rims?|wood|tribal|ethno|clave|djembe|tabla|darbuka|cowbell");
    static const std::regex fx("fx|zap|laz|laser|sweep|(^|[^a-z])tops?([^a-z]|$)|stab|acid|blip|movement|synth|impact|crash|riser|fill|glitch|squelch");
    if (std::regex_search(s, kick)) return Kick;
    if (std::regex_search(s, bass)) return Bass;
    if (std::regex_search(s, clap)) return Clap;
    if (std::regex_search(s, crash)) return Fx;
    if (std::regex_search(s, hats)) return Hats;
    if (std::regex_search(s, perc)) return Perc;
    if (std::regex_search(s, fx)) return Fx;
    return -1;
}

// relInPack = lower-case path inside the pack. The deepest folder decides first, then the ones above it,
// then the file name (pack makers sort by folder; generic folders like "loops" match nothing and fall through).
inline int classify(const juce::String& relInPack) {
    auto parts = juce::StringArray::fromTokens(relInPack, "/", "");
    if (parts.isEmpty()) return -1;
    static const std::regex skip("preset|demo|midi");
    if (std::regex_search(relInPack.toStdString(), skip)) return -1;
    for (int i = parts.size() - 2; i >= 0; --i)
        if (const int s = slotFromName(parts[i].toStdString()); s >= 0) return s;
    return slotFromName(parts[parts.size() - 1].upToLastOccurrenceOf(".", false, false).toStdString());
}

inline double bpmFromName(const juce::String& fileNameLower) {
    static const std::regex withBpm("(1[2-9][0-9]|200) ?bpm");
    static const std::regex bare("(^|[^0-9])(1[2-9][0-9]|200)([^0-9]|$)");
    const auto s = fileNameLower.toStdString();
    std::smatch m;
    if (std::regex_search(s, m, withBpm)) return std::stod(m[1].str());
    if (std::regex_search(s, m, bare)) return std::stod(m[2].str());
    return 0.0;
}

// Loop or one-shot, and the loop's tempo and length in beats. Returns false when the file fits neither.
inline bool shapeOf(Entry& e, const juce::String& relLower, double seconds) {
    static const std::regex loopWord("loop|(^|[^a-z])lps?([^a-z]|$)|groove");
    const auto fileLower = relLower.fromLastOccurrenceOf("/", false, false);
    const double named = bpmFromName(fileLower);
    e.seconds = seconds;
    if ((named > 0.0 || std::regex_search(relLower.toStdString(), loopWord)) && seconds >= 0.9 && seconds <= 40.0) {
        static const int pow2[] = { 1, 2, 4, 8, 16, 32, 64 };
        double bpm = named; int beats = 0;
        if (bpm > 0.0) {
            const double b = seconds * bpm / 60.0 + 0.25; // a short tail or a slightly short file still counts
            for (int c : pow2) if (c <= b) beats = c;
        } else {
            double best = 1e9;
            for (int c : { 4, 8, 16, 32, 64 }) {
                const double t = c * 60.0 / seconds;
                if (t >= 120.0 && t <= 200.0 && std::abs(t - 145.0) < best) { best = std::abs(t - 145.0); bpm = t; beats = c; }
            }
        }
        if (beats >= 2 && bpm > 0.0) { e.loop = true; e.bpm = bpm; e.beats = beats; return true; }
    }
    if (seconds >= 0.02 && seconds <= (e.slot == Fx ? 6.0 : 3.0)) { e.loop = false; e.bpm = 0.0; e.beats = 0; return true; }
    return false;
}

inline juce::uint32 stylesOf(const juce::String& relToRootLower) {
    juce::uint32 bits = 0;
    const auto s = relToRootLower.toStdString();
    for (int i = 0; i < kNumStyles; ++i)
        if (std::regex_search(s, std::regex(styleInfo(i).tag))) bits |= 1u << i;
    return bits;
}

// ---- Part B: FX and percussion from the whole library ------------------------------------------------
// One name (the file name or one folder) read on its own. verdict: a Part B slot, -1 = says nothing,
// -2 = drop the file (a drum-kit, vocal, melodic, ambient or impact sound).
struct LevelB { int verdict = -1; bool perc = false, soft = false, genre = false; };
inline std::string wordRx(const char* x) { return std::string("(^|[^a-z])(") + x + ")([^a-z]|$)"; }
inline LevelB levelB(const std::string& s) {
    static const std::regex hand(std::string("djembe|conga|cong([^a-z]|$)|bongo|tabla|darbuk|darabuk|darbouk|derbak|derbouk|dombak|doumbek|"
        "dumbek|tarabuk|dahol|katem|doul|cajon|frame.?drum|bendir|timbal|surdo|tambora|guira|guiro|clave|agogo|cuica|pandeiro|"
        "repinique|ashiko|dundun|dunun|sangban|kenkeni|ghatam|kanjira|mridang|taiko|bodhran|tombak|zarb|talking.?drum|hand.?drum|"
        "hand.?perc|quinto|tumba|dhol|nagara|nagada|naqqara|nogora|") + wordRx("udu|riqq?|daf|bata"));
    static const std::regex prehit("rev(erse|ersed)?[ _.-]*(snare|clap|sd|snr)|(snare|clap)s?[ _.-]*rev");
    static const std::regex stop(std::string("vocal|vox|voice|chant|spoken|speech|acapella|a.?cappella|choir|singing|singer|")
        + wordRx("adlibs?|sing|phrases?|hooks?|sd|beats?|dembow|breaks?|breakbeats?|full.?drums?|drum.?beats?|kits?.?loops?")
        + "|(^|[^a-z0-9])[a-g](#|b|sharp|flat)?[ _-]?(minor|major|min|maj|m)([^a-z]|$)"
        + "|kick|bass|snare|clap|hi.?hats?|hihat|cymbal|crash|" + wordRx("bd|sub|808s?|snr|hats?|hh|oh|ch|rides?")
        + "|impact|explosion|" + wordRx("booms?") + "|atmos|ambien|texture|drone|soundscape|" + wordRx("pads?")
        + "|melod|arpeg|piano|guitar|banjo|mandolin|ukulele|bouzouki|baglama|qanun|kanun|sarod|santoor|santur|bansuri|shehnai|"
          "harmonium|sarangi|esraj|veena|tanpura|tambura|duduk|zurna|mizmar|kaval|gaida|rebab|kamanche|erhu|guzheng|shamisen|"
          "shakuhachi|kalimba|mbira|balafon|marimba|xylo|vibraphone|steel.?pan|handpan|didg|flute|whistle|accordion|trumpet|"
          "trombone|sax|violin|viola|cello|fiddle|string|brass|"
        + wordRx("organs?|leads?|chords?|arps?|plucks?|keys|stabs?|bells?|riffs?|saz|oud|ney|lute|harp|sitar|koto|kora|horns?|music.?loops?"));
    static const std::regex glitch(std::string("glitch|stutter|bit.?crush|8.?bit|granular|buffer|blip|bleep|beep|chirp|computer|digital|"
        "circuit|corrupt|malfunction|tape.?stop|") + wordRx("data|error|broken|clicks?"));
    static const std::regex zap("zap|laser|lazer");
    static const std::regex sweep(std::string("riser|rising|rises|uplift|downlift|upsweep|downsweep|sweep|whoosh|swoosh|woosh|swish|reverse|")
        + wordRx("rev|up.?fx|down.?fx"));
    static const std::regex toms(wordRx("toms?") + "|tom.?toms?|floor.?toms?");
    static const std::regex shaker(std::string("shaker|tambourin|tamborin|cabasa|maraca|caxixi|shekere|rattle|") + wordRx("shake|tambs?"));
    static const std::regex perc("perc|drum|prc|drm");
    static const std::regex soft("fx|effect|foley|sound.?design|noise|cinematic|synth");
    static const std::regex genre("ethnic|etnic|ethno|world|tribal|africa|afro|arab|middle.?east|cuban|(^|[^a-z])latin|merengue|folk|"
        "indian|oriental|persian|turkish|balkan|asian|brazil|samba|cumbia");
    LevelB l;
    l.perc = std::regex_search(s, perc); l.soft = std::regex_search(s, soft); l.genre = std::regex_search(s, genre);
    if      (std::regex_search(s, hand))   l.verdict = Ethnic;
    else if (std::regex_search(s, prehit)) l.verdict = Sweep;     // a reversed snare or clap leads into a downbeat
    else if (std::regex_search(s, stop))   l.verdict = -2;
    else if (std::regex_search(s, glitch)) l.verdict = Glitch;
    else if (std::regex_search(s, zap))    l.verdict = Zap;
    else if (std::regex_search(s, sweep))  l.verdict = Sweep;
    else if (std::regex_search(s, toms))   l.verdict = Toms;
    else if (std::regex_search(s, shaker)) l.verdict = Shaker;
    return l;
}

// relLower = lower-case path from the listed folder's parent (its first part is the listed folder). The file
// name decides first, then the folders from the deepest up, so a "hats - shakers - ride" folder sorts by file.
// A file nothing names still counts as ETHNIC inside a world-music pack, under a percussion folder.
inline int classifyB(const juce::String& relLower, std::unordered_map<std::string, LevelB>* memo = nullptr) {
    static const std::regex skip("preset|midi|demo");
    if (std::regex_search(relLower.toStdString(), skip)) return -1;
    const auto parts = juce::StringArray::fromTokens(relLower, "/", "");
    if (parts.isEmpty()) return -1;
    std::vector<LevelB> levels;
    bool genre = false;
    for (int i = parts.size() - 1; i >= 0; --i) {
        const bool file = i == parts.size() - 1;
        const auto name = (file ? parts[i].upToLastOccurrenceOf(".", false, false) : parts[i]).toStdString();
        LevelB l;
        if (!file && memo != nullptr) {
            auto it = memo->find(name);
            if (it == memo->end()) it = memo->emplace(name, levelB(name)).first;
            l = it->second;
        } else l = levelB(name);
        if (l.verdict == -2) return -1;
        if (l.verdict >= 0) return l.verdict;
        genre = genre || l.genre;
        levels.push_back(l);
    }
    if (genre) for (auto& l : levels) { if (l.perc) return Ethnic; if (l.soft) break; }
    return -1;
}

inline double tempoInName(const std::string& s, bool folder) {
    static const std::regex withBpm("([6-9][0-9]|1[0-9][0-9]|200) ?bpm");
    static const std::regex bareFile("(^|[^0-9])(1[2-9][0-9]|200)([^0-9]|$)");
    static const std::regex bareFolder("(^|[ _-])([6-9][0-9]|1[0-9][0-9]|200)([ _-]|$)");
    std::smatch m;
    if (std::regex_search(s, m, withBpm)) return std::stod(m[1].str());
    if (std::regex_search(s, m, folder ? bareFolder : bareFile)) return std::stod(m[2].str());
    return 0.0;
}

// Part B loop or one-shot. World loops run 60-200 bpm (the tempo can sit in a folder name, as in "100_Semba"),
// and a loop has to end on a beat at that tempo. It keeps its whole bars (3-bar and 12-bar loops stay whole), and
// one under 100 bpm counts in half time (twice the beats at twice the tempo), so it keeps its own speed in a psy
// song. "hits" and "one shots" folders hold one-shots even when their files carry the pack's tempo. Sweeps are
// never loops.
inline bool shapeOfB(Entry& e, const juce::String& relLower, double seconds) {
    static const std::regex loopWord("loop|(^|[^a-z])lps?([^a-z]|$)|groove");
    static const std::regex shotWord("one.?shots?|oneshot|(^|[^a-z])hits?([^a-z]|$)");
    e.seconds = seconds; e.loop = false; e.bpm = 0.0; e.beats = 0;
    if (e.slot == Sweep) return seconds >= 0.02 && seconds <= 16.0;
    const auto parts = juce::StringArray::fromTokens(relLower, "/", "");
    const auto all = relLower.toStdString();
    double bpm = tempoInName(parts[parts.size() - 1].upToLastOccurrenceOf(".", false, false).toStdString(), false);
    if (!std::regex_search(all, shotWord) && (bpm > 0.0 || std::regex_search(all, loopWord)) && seconds >= 0.9 && seconds <= 40.0) {
        for (int i = parts.size() - 2; i >= 0 && bpm <= 0.0; --i) bpm = tempoInName(parts[i].toStdString(), true);
        int beats = 0;
        if (bpm > 0.0) {
            const double b = seconds * bpm / 60.0, frac = b - std::round(b);
            if (frac >= -0.1 && frac <= 0.35) {
                int whole = (int) std::round(b);
                if (bpm < 100.0) { bpm *= 2.0; whole *= 2; }   // a slow loop counts in half time: same length, psy-tempo beats
                if (whole >= 4) beats = std::min(64, whole - whole % 4);   // whole bars (12, 24 and 48 stay), the tail drops
            }
        } else {
            double best = 1e9;
            for (int c : { 4, 8, 16, 32, 64 }) {
                const double t = c * 60.0 / seconds;
                if (t >= 120.0 && t <= 200.0 && std::abs(t - 145.0) < best) { best = std::abs(t - 145.0); bpm = t; beats = c; }
            }
        }
        if (beats >= 4) { e.loop = true; e.bpm = bpm; e.beats = beats; return true; }
    }
    return seconds >= 0.02 && seconds <= ((e.slot == Glitch || e.slot == Zap) ? 6.0 : 3.0);
}

// ---- the library itself (one per process, shared by every Mycelia instance) ---------------------------
class Library : private juce::Thread {
public:
    Library() : juce::Thread("Mycelia library scan") {
        formats.registerBasicFormats();
        if (!loadCache()) rescan();
    }
    ~Library() override { stopThread(5000); }

    static juce::File dataDir() {
        return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("Application Support").getChildFile("Liberated Waveforms").getChildFile("Mycelia");
    }
    static juce::File samplesRoot() { return juce::File::getSpecialLocation(juce::File::userMusicDirectory).getChildFile("Samples"); }
    juce::File packsFile() const { ensurePacksFile(); return dataDir().getChildFile("packs.txt"); }
    juce::File partBFile() const { ensurePartBFile(); return dataDir().getChildFile("partb.txt"); }

    void rescan() {
        if (isThreadRunning()) return;
        scanned = 0; scanning = true;
        startThread(juce::Thread::Priority::low);
    }
    bool ready() const { return !scanning.load(); }
    int size() const { const juce::ScopedLock sl(lock); return (int) entries.size(); }
    juce::String status() const {
        if (scanning.load()) return "Scanning your sample folders... " + juce::String(scanned.load()) + " files";
        const juce::ScopedLock sl(lock);
        if (entries.empty()) return "No sounds found - press PACKS to list your folders, then RESCAN";
        int b = 0;
        for (auto& e : entries) b += inPartB(e.slot) ? 1 : 0;
        return juce::String((int) entries.size() - b) + " groove sounds from " + juce::String(numPacks) + " psy packs, "
             + juce::String(b) + " FX + perc sounds";
    }
    int count(int slot, bool loop) const {
        const juce::ScopedLock sl(lock);
        int n = 0;
        for (auto& e : entries) n += (e.slot == slot && e.loop == loop) ? 1 : 0;
        return n;
    }

    // A random sound for this slot. Sounds from packs tagged with the style count 4x, loops near the
    // style's tempo 3x (they bend less to fit the song). maxSeconds > 0 (sweeps) keeps to sounds that fit
    // inside the pattern, unless none do.
    std::optional<Entry> pick(int slot, bool loop, int style, juce::Random& rng, const juce::String& avoid, double maxSeconds = 0.0) const {
        const juce::ScopedLock sl(lock);
        const auto info = styleInfo(style);
        std::vector<std::pair<const Entry*, double>> pool;
        double total = 0.0;
        for (int pass = maxSeconds > 0.0 ? 0 : 1; pass < 2 && pool.empty(); ++pass)
            for (auto& e : entries) {
                if (e.slot != slot || e.loop != loop || e.path == avoid || (pass == 0 && e.seconds > maxSeconds)) continue;
                double w = 1.0;
                if (e.styles & (1u << style)) w *= 4.0;
                if (loop) w *= (e.bpm >= info.lo && e.bpm <= info.hi) ? 3.0 : (std::abs(e.bpm - 0.5 * (info.lo + info.hi)) < 15.0 ? 1.5 : 1.0);
                pool.push_back({ &e, w }); total += w;
            }
        if (pool.empty()) return std::nullopt;
        double r = rng.nextDouble() * total;
        for (auto& [e, w] : pool) { if ((r -= w) <= 0.0) return *e; }
        return *pool.back().first;
    }

    juce::AudioFormatManager formats; // used on the scan thread only

private:
    void ensurePacksFile() const {
        auto f = dataDir().getChildFile("packs.txt");
        if (f.existsAsFile()) return;
        dataDir().createDirectory();
        juce::StringArray lines { "# Mycelia scans these folders (one per line). Add or remove folders, then press RESCAN.",
                                  "# Found automatically: every folder in ~/Music/Samples with psy, psychedelic or goa in its name,",
                                  "# plus Liberated Kicks." };
        juce::Array<juce::File> dirs;
        for (const auto& d : juce::RangedDirectoryIterator(samplesRoot(), false, "*", juce::File::findDirectories)) dirs.add(d.getFile());
        std::sort(dirs.begin(), dirs.end(), [] (const juce::File& a, const juce::File& b) { return a.getFileName().compareIgnoreCase(b.getFileName()) < 0; });
        static const std::regex psy("psy|psychedelic|goa");
        for (auto& d : dirs) {
            const auto n = d.getFileName().toLowerCase();
            if (std::regex_search(n.toStdString(), psy) || n.startsWith("liberated kicks")) lines.add(d.getFullPathName());
        }
        f.replaceWithText(lines.joinIntoString("\n") + "\n");
    }
    void ensurePartBFile() const {
        auto f = dataDir().getChildFile("partb.txt");
        if (f.existsAsFile()) return;
        dataDir().createDirectory();
        juce::StringArray lines { "# Part B (FX and percussion) scans these folders, one per line: world, tribal and sound-design packs.",
                                  "# Mycelia sorts the sounds by their folder and file names. Add or remove folders, then press RESCAN.",
                                  samplesRoot().getFullPathName() };
        f.replaceWithText(lines.joinIntoString("\n") + "\n");
    }

    juce::Array<juce::File> listFolders(const juce::File& list) const {
        juce::Array<juce::File> out;
        for (auto& l : juce::StringArray::fromLines(list.loadFileAsString())) {
            const auto t = l.trim();
            if (t.isEmpty() || t.startsWith("#")) continue;
            const juce::File d = juce::File::isAbsolutePath(t) ? juce::File(t) : samplesRoot().getChildFile(t);
            if (d.isDirectory()) out.add(d);
        }
        return out;
    }

    // One walk over every listed folder (a folder inside another is walked with it). A file can land in a
    // Part A row and a Part B row at once (a conga in a psy pack is PERC and ETHNIC).
    void run() override {
        std::vector<Entry> found;
        const auto packs = listFolders(packsFile()), partB = listFolders(partBFile());
        const auto root = samplesRoot();
        juce::Array<juce::File> tops;
        for (auto* list : { &packs, &partB })
            for (auto& d : *list) {
                bool inside = false;
                for (auto* other : { &packs, &partB }) for (auto& o : *other) inside = inside || d.isAChildOf(o);
                if (!inside) tops.addIfNotAlreadyThere(d);
            }
        std::unordered_map<std::string, LevelB> memo;   // folder names repeat, so each is read once
        std::unordered_set<std::string> copies;          // packs ship the same sound as wav, aif and Acid files
        for (auto& top : tops) {
            for (const auto& it : juce::RangedDirectoryIterator(top, true, "*.wav;*.aif;*.aiff;*.flac", juce::File::findFiles)) {
                if (threadShouldExit()) { scanning = false; return; }
                const auto f = it.getFile();
                if (f.getFileName().startsWith(".")) continue;
                juce::String relA, relB;
                for (auto& p : packs) if (f.isAChildOf(p)) { relA = f.getRelativePathFrom(p).replaceCharacter('\\', '/').toLowerCase(); break; }
                for (auto& p : partB) if (f.isAChildOf(p)) { relB = f.getRelativePathFrom(p.getParentDirectory()).replaceCharacter('\\', '/').toLowerCase(); break; }
                Entry a, b;
                if (relA.isNotEmpty()) a.slot = classify(relA);
                if (relB.isNotEmpty()) b.slot = classifyB(relB, &memo);
                if (a.slot < 0 && b.slot < 0) continue;
                std::unique_ptr<juce::AudioFormatReader> r(formats.createReaderFor(f));
                if (r == nullptr || r->sampleRate <= 0.0 || r->lengthInSamples <= 0) continue;
                const double secs = (double) r->lengthInSamples / r->sampleRate;
                const auto styles = stylesOf(f.getRelativePathFrom(root).toLowerCase());
                if (a.slot >= 0 && shapeOf(a, relA, secs)) { a.path = f.getFullPathName(); a.styles = styles; found.push_back(a); }
                if (b.slot >= 0 && shapeOfB(b, relB, secs)
                    && copies.insert(std::to_string(b.slot) + "|" + f.getFileNameWithoutExtension().toLowerCase().toStdString()
                                     + "|" + std::to_string(std::lround(secs * 10.0))).second) {
                    b.path = f.getFullPathName(); b.styles = styles; found.push_back(b);
                }
                ++scanned;
            }
        }
        {
            const juce::ScopedLock sl(lock);
            entries = std::move(found); numPacks = packs.size();
        }
        saveCache();
        scanning = false;
    }

    void saveCache() const {
        juce::StringArray lines;
        lines.add("#version\t" + juce::String(kCacheVersion));
        lines.add("#packs\t" + juce::String(numPacks));
        const juce::ScopedLock sl(lock);
        for (auto& e : entries)
            lines.add(juce::String(e.slot) + "\t" + (e.loop ? "1" : "0") + "\t" + juce::String(e.bpm, 3) + "\t" + juce::String(e.beats)
                      + "\t" + juce::String(e.seconds, 4) + "\t" + juce::String((int) e.styles) + "\t" + e.path);
        dataDir().createDirectory();
        dataDir().getChildFile("library.tsv").replaceWithText(lines.joinIntoString("\n"));
    }

    static constexpr int kCacheVersion = 2;   // 2 = with Part B; an older cache makes Mycelia scan again
    bool loadCache() {
        const auto f = dataDir().getChildFile("library.tsv");
        if (!f.existsAsFile()) return false;
        std::vector<Entry> found; int packs = 0, version = 0;
        for (auto& l : juce::StringArray::fromLines(f.loadFileAsString())) {
            auto t = juce::StringArray::fromTokens(l, "\t", "");
            if (t.size() == 2 && t[0] == "#version") { version = t[1].getIntValue(); continue; }
            if (t.size() == 2 && t[0] == "#packs") { packs = t[1].getIntValue(); continue; }
            if (t.size() < 7) continue;
            Entry e; e.slot = t[0].getIntValue(); e.loop = t[1] == "1"; e.bpm = t[2].getDoubleValue(); e.beats = t[3].getIntValue();
            e.seconds = t[4].getDoubleValue(); e.styles = (juce::uint32) t[5].getIntValue();
            e.path = t[6];
            if (e.slot >= 0 && e.slot < kNumSlots) found.push_back(e);
        }
        if (version != kCacheVersion) return false;
        const juce::ScopedLock sl(lock);
        entries = std::move(found); numPacks = packs;
        return true;
    }

    juce::CriticalSection lock;
    std::vector<Entry> entries;
    int numPacks = 0;
    std::atomic<bool> scanning { false };
    std::atomic<int> scanned { 0 };
};

} // namespace myc
