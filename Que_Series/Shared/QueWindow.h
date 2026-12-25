// The window the Que plugins and Fractal Grain share: the website's type, colours, knobs and drawings.
// On purpose nothing on it explains itself: signs, strange names and letters that slip. The host still sees the plain names.
#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include <BinaryData.h>
#include "QueSigns.h"

namespace que {
const juce::Colour black { 0xff000000 }, bone { 0xfff5f5dc }, purple { 0xffb612e5 }, lime { 0xffa3ff12 }, edge { 0xff2a2a2a }, dim { 0xff6b6b6b };
constexpr int kBands = 40;
constexpr float kLo = 30.f, kHi = 20000.f, kPi = juce::MathConstants<float>::pi;

inline juce::Font heading(float h) {
    static auto face = juce::Typeface::createSystemTypefaceFor(BinaryData::BebasNeueRegular_ttf, BinaryData::BebasNeueRegular_ttfSize);
    return juce::Font(juce::FontOptions(face).withHeight(h));
}
inline juce::Font mono(float h, float spacing = 0.f) {
    static auto face = juce::Typeface::createSystemTypefaceFor(BinaryData::JetBrainsMonoBold_ttf, BinaryData::JetBrainsMonoBold_ttfSize);
    return juce::Font(juce::FontOptions(face).withHeight(h)).withExtraKerningFactor(spacing);
}

// A knob with a sign in the middle of its face.
struct Dial : juce::Slider { juce::Path sign; float slip = 0.f; };

// Words that now and then forget how they are written, and find their way back.
class Word : public juce::Component {
public:
    void set(const juce::String& s, juce::Font f, juce::Colour c, juce::Justification j, int lineCount = 1, bool lettersStay = false) {
        text = shown = s; font = f; colour = c; just = j; lines = lineCount; steady = lettersStay; setInterceptsMouseClicks(false, false); setAccessible(false);
    }
    void say(const juce::String& s) { text = s; slip(14); }
    void slip(int frames) { left = juce::jmax(left, frames); }
    int slipping() const { return left; }
    void tick(juce::Random& rnd, bool held) {
        if (held) slip(4); else if (left == 0 && rnd.nextInt(480) == 0) slip(4 + rnd.nextInt(6));
        if (left == 0) return;
        if (--left % 2 && left) return;                               // 15 times a second is enough
        shown = text; dx = left ? (float) (rnd.nextInt(5) - 2) : 0.f;
        if (left && ! steady) for (int i = 0; i < text.length(); ++i) if (text[i] != ' ' && rnd.nextInt(left > 6 ? 2 : 5) == 0)
            shown = shown.replaceSection(i, 1, juce::String::charToString("01<>/\\|+*#=_"[rnd.nextInt(12)]));
        repaint();
    }
    void paint(juce::Graphics& g) override {
        g.setFont(font); auto put = [&] (float x, juce::Colour c) {
            juce::Graphics::ScopedSaveState s(g); g.addTransform(juce::AffineTransform::translation(x, 0.f)); g.setColour(c);
            g.drawFittedText(shown, getLocalBounds().reduced(3, 0), just, lines, 0.75f);
        };
        if (dx != 0.f) { put(dx * 1.5f, purple); put(-dx, colour == lime ? bone.withAlpha(0.6f) : lime.withAlpha(0.7f)); }
        put(0.f, colour);
    }
private:
    juce::String text, shown; juce::Font font { juce::FontOptions() }; juce::Colour colour; juce::Justification just { juce::Justification::centred };
    int lines = 1, left = 0; float dx = 0.f; bool steady = false;
};

class Look : public juce::LookAndFeel_V4 {
public:
    Look() {
        setColour(juce::Slider::textBoxTextColourId, bone); setColour(juce::Slider::textBoxOutlineColourId, edge);
        setColour(juce::Slider::textBoxBackgroundColourId, black); setColour(juce::Slider::textBoxHighlightColourId, purple);
        setColour(juce::TextEditor::focusedOutlineColourId, lime); setColour(juce::TextEditor::highlightedTextColourId, bone);
        setColour(juce::Label::textColourId, bone); setColour(juce::ComboBox::textColourId, bone);
        setColour(juce::PopupMenu::backgroundColourId, black); setColour(juce::PopupMenu::textColourId, bone);
        setColour(juce::PopupMenu::highlightedBackgroundColourId, purple); setColour(juce::PopupMenu::highlightedTextColourId, bone);
        setColour(juce::CaretComponent::caretColourId, lime);
    }
    juce::Font getPopupMenuFont() override { return mono(13.f); }
    juce::Font getComboBoxFont(juce::ComboBox&) override { return mono(12.f); }
    juce::Label* createSliderTextBox(juce::Slider& s) override {
        auto* l = juce::LookAndFeel_V4::createSliderTextBox(s);
        l->setFont(mono(12.f)); l->setMinimumHorizontalScale(0.8f);
        return l;
    }
    void drawRotarySlider(juce::Graphics& g, int x, int y, int w, int h, float pos, float, float, juce::Slider& s) override {
        const float size = (float) juce::jmin(w, h), k = size / 100.f, R = 40.f * k, cx = (float) x + (float) w * 0.5f, cy = (float) y + (float) h * 0.5f + 3.f * k;
        const float a0 = kPi * 1.25f, a1 = kPi * 2.75f, a = a0 + pos * (a1 - a0);
        const juce::PathStrokeType stroke(11.f * k, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
        juce::Path track, value;
        track.addCentredArc(cx, cy, R, R, 0.f, a0, a1, true); g.setColour(edge); g.strokePath(track, stroke);
        if (pos > 0.f) { value.addCentredArc(cx, cy, R, R, 0.f, a0, a, true); g.setColour(lime); g.strokePath(value, stroke); }
        const float r = (s.isMouseOverOrDragging() ? 10.5f : 9.f) * k;
        g.setColour(purple); g.fillEllipse(cx + std::sin(a) * R - r, cy - std::cos(a) * R - r, r * 2.f, r * 2.f);
        if (auto* d = dynamic_cast<Dial*>(&s)) {                      // the hieroglyph, filled on a 24 x 24 grid
            const float z = size * 0.48f / 24.f; const juce::PathStrokeType pen(juce::jmax(0.35f, size * 0.003f));   // a hair of outline keeps the thin lines alive on small knobs
            auto put = [&] (float slip, juce::Colour c) { auto p = d->sign; p.applyTransform(juce::AffineTransform::translation(-12.f, -12.f).scaled(z).translated(cx + slip * k * 2.f, cy)); g.setColour(c); g.fillPath(p); g.strokePath(p, pen); };
            if (d->slip != 0.f) { put(d->slip * 1.5f, purple); put(-d->slip, lime); }
            put(0.f, bone);
        }
    }
    void drawToggleButton(juce::Graphics& g, juce::ToggleButton& b, bool over, bool) override {
        const bool on = b.getToggleState(); auto r = b.getLocalBounds().toFloat().reduced(0.5f);
        g.setColour(black); g.fillRect(r); g.setColour(on ? lime : over ? dim : edge); g.drawRect(r, 1.f);
        g.setColour(on ? lime : over ? bone : bone.withAlpha(0.6f)); g.setFont(mono(11.f, 0.06f));
        g.drawText(b.getButtonText().toUpperCase(), b.getLocalBounds(), juce::Justification::centred);
    }
    void drawComboBox(juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox& b) override {
        g.setColour(black); g.fillRect(0, 0, w, h); g.setColour(b.isMouseOver(true) ? dim : edge); g.drawRect(0, 0, w, h, 1);
        juce::Path p; const float x = (float) w - 16.f, y = (float) h * 0.5f; p.addTriangle(x - 4.f, y - 2.5f, x + 4.f, y - 2.5f, x, y + 3.5f);
        g.setColour(lime); g.fillPath(p);
    }
};

// The sound now in 40 bands from 0 to 1, low notes first; follows softly so the drawing breathes.
struct Bands {
    std::array<float, kBands> now {}; float top = 0.f, loud = -200.f;
    bool sounds() const { return loud > -20.f; }
    static int at(float f) { return (int) std::floor(std::log(f / kLo) / std::log(kHi / kLo) * (float) kBands); }
    static float hz(float b) { return kLo * std::pow(kHi / kLo, (b + 0.5f) / (float) kBands); }
    template <class DbAt> void follow(DbAt&& dbAt) { // dbAt(low edge, high edge in Hz) -> level in dB
        std::array<float, kBands> d {}; float t = -200.f;
        for (int b = 0; b < kBands; ++b) { d[(size_t) b] = dbAt(hz((float) b - 0.5f), hz((float) b + 0.5f)); t = std::max(t, d[(size_t) b]); }
        top = std::max({ t, top - 0.6f, 0.f }); loud = t;
        for (size_t b = 0; b < kBands; ++b) { const float v = juce::jlimit(0.f, 1.f, (d[b] - top + 66.f) / 66.f); now[b] += (v - now[b]) * (v > now[b] ? 0.55f : 0.22f); }
    }
    float mean(int a, int b) const { float s = 0.f; for (int i = a; i < b; ++i) s += now[(size_t) i]; return s / (float) (b - a); }
    float operator[](int i) const { return now[(size_t) juce::jlimit(0, kBands - 1, i)]; }
};

// The measured curves, on a scale of frequency and level.
struct Plot {
    juce::Rectangle<float> r; float top = 0.f, range = 90.f;
    static constexpr float kToDb = 8.685889638f;
    float x(float f) const { return r.getX() + r.getWidth() * std::log(f / kLo) / std::log(kHi / kLo); }
    float y(float db) const { return r.getY() + r.getHeight() * juce::jlimit(0.f, 1.f, (top - db) / range); }
    void frame(juce::Graphics& g) const {
        g.setFont(mono(10.f));
        for (float f : { 100.f, 1000.f, 10000.f }) {
            g.setColour(edge); g.drawVerticalLine((int) x(f), r.getY(), r.getBottom());
            g.setColour(dim); g.drawText(f >= 10000.f ? "ABOVE" : f >= 1000.f ? "HERE" : "BELOW", (int) x(f) + 4, (int) r.getBottom() - 13, 50, 12, juce::Justification::left);
        }
        g.setColour(edge); g.drawHorizontalLine((int) r.getBottom(), r.getX(), r.getRight());
    }
    template <class Hz> juce::Path curve(const float* logv, int n, Hz&& hz) const {
        juce::Path p; bool on = false;
        for (int i = 0; i < n; ++i) {
            const float f = hz(i); if (f < kLo || f > kHi) continue;
            const float px = x(f), py = y(logv[i] * kToDb);
            if (on) p.lineTo(px, py); else p.startNewSubPath(px, py);
            on = true;
        }
        return p;
    }
    // names of the curves on the left, measurements on the right
    static void words(juce::Graphics& g, juce::Rectangle<int> r, std::initializer_list<std::pair<const char*, juce::Colour>> names, const juce::String& info) {
        g.setFont(mono(11.f)); int at = r.getX();
        for (auto& [n, c] : names) { g.setColour(c); g.drawText(n, at, r.getY(), 120, r.getHeight(), juce::Justification::left); at += juce::String(n).length() * 7 + 14; }
        g.setColour(bone.withAlpha(0.6f)); g.drawText(info, r, juce::Justification::right);
    }
};

// The highest level (dB) of a natural-log curve between two frequencies, or its nearest point when none lies between them.
template <class Hz> float highest(const float* logv, int n, float lo, float hi, Hz&& hz) {
    float best = -200.f, near = -200.f, miss = 1.0e9f; const float mid = 0.5f * (lo + hi);
    for (int i = 0; i < n; ++i) {
        const float f = hz(i); if (f >= lo && f < hi) best = std::max(best, logv[i] * Plot::kToDb);
        if (std::abs(f - mid) < miss) { miss = std::abs(f - mid); near = logv[i] * Plot::kToDb; }
        if (f > hi) break;
    }
    return best > -200.f ? best : near;
}

// Top part of the window: the plugin's drawing on the left, what it measures on the right.
class View : public juce::Component {
public:
    virtual bool update() = 0;                                       // true when there is something new to draw
    virtual void drawing(juce::Graphics&, float W, float H) = 0;     // origin at the drawing's top left
    virtual void plot(juce::Graphics&, juce::Rectangle<int>) = 0;
    void paint(juce::Graphics& g) override {
        const int w = juce::roundToInt((float) getWidth() * 0.4f);
        { juce::Graphics::ScopedSaveState s(g); g.reduceClipRegion(0, 0, w, getHeight()); drawing(g, (float) w, (float) getHeight()); }
        plot(g, getLocalBounds().withTrimmedLeft(w + 20));
    }
    void step() { t += 1.f / 30.f; repaint(); }
protected:
    float t = 0.f;
    static void line(juce::Graphics& g, const juce::Path& p, juce::Colour c, float w, float a) { g.setColour(c.withMultipliedAlpha(juce::jlimit(0.f, 1.f, a))); g.strokePath(p, juce::PathStrokeType(w)); }
    static void dot(juce::Graphics& g, float x, float y, float r, juce::Colour c, float a) { g.setColour(c.withMultipliedAlpha(juce::jlimit(0.f, 1.f, a))); g.fillEllipse(x - r, y - r, r * 2.f, r * 2.f); }
};

struct Mark { const char* id; const char* word; const char* sign; };  // parameter id, name on the window, sign on the knob
struct Group { const char* title; std::vector<Mark> knobs; };
struct Button { const char* id; const char* word; };
struct Choice { const char* id; const char* word; juce::StringArray names; int width = 130; }; // names in the parameter's own order
struct Action { const char* word; std::function<void()> go; };       // a button that is no parameter
struct Layout {
    const char* name; juce::StringArray says; Mark big; std::vector<std::vector<Group>> rows; std::vector<Button> buttons; std::vector<Choice> choices;
    int width, height, rowHeight = 128, face = 52; std::vector<Action> actions = {};
};

class Window : public juce::AudioProcessorEditor, private juce::Timer {
    using State = juce::AudioProcessorValueTreeState;
public:
    Window(juce::AudioProcessor& p, State& st, Layout l, std::unique_ptr<View> v) : AudioProcessorEditor(p), state(st), plan(std::move(l)), view(std::move(v)) {
        setLookAndFeel(&look); addAndMakeVisible(*view);
        name.set(plan.name, heading(58.f), lime, juce::Justification::centredLeft, 1, true); addAndMakeVisible(name);
        lore.set(plan.says[0], mono(12.f), bone, juce::Justification::centredLeft, 2); addAndMakeVisible(lore);
        big = knob(plan.big, true);
        for (auto& row : plan.rows) for (auto& gr : row) {
            auto w = std::make_unique<Word>(); w->set(gr.title, heading(20.f), bone, juce::Justification::centredLeft); addAndMakeVisible(*w); titles.push_back(std::move(w));
            for (auto& k : gr.knobs) knobs.push_back(knob(k, false));
        }
        for (auto& a : plan.actions) {
            auto b = std::make_unique<Press>(); b->button.setButtonText(a.word); b->button.setClickingTogglesState(false); b->button.onClick = a.go; addAndMakeVisible(b->button); buttons.push_back(std::move(b));
        }
        for (auto& [id, word] : plan.buttons) {
            auto b = std::make_unique<Press>(); b->button.setButtonText(word); addAndMakeVisible(b->button); b->button.setTitle(plain(id));
            b->att = std::make_unique<State::ButtonAttachment>(state, id, b->button); buttons.push_back(std::move(b));
        }
        for (auto& c : plan.choices) {
            auto m = std::make_unique<Menu>(); m->box.addItemList(c.names, 1); m->box.setTitle(plain(c.id)); addAndMakeVisible(m->box);
            m->word.set(juce::String(c.word).toUpperCase(), mono(11.f, 0.06f), bone, juce::Justification::centredRight); addAndMakeVisible(m->word);
            m->att = std::make_unique<State::ComboBoxAttachment>(state, c.id, m->box); menus.push_back(std::move(m));
        }
        setSize(plan.width, plan.height); startTimerHz(30);
    }
    ~Window() override { stopTimer(); setLookAndFeel(nullptr); }

    void paint(juce::Graphics& g) override {
        g.fillAll(black);
        const float scale = juce::jmax(1.f, g.getInternalContext().getPhysicalPixelScaleFactor());
        if (rain.isNull() || rainScale != scale) { rainScale = scale; rain = makeRain(scale); }
        g.drawImage(rain, getLocalBounds().toFloat());
        const auto logo = juce::ImageCache::getFromMemory(BinaryData::logo_png, BinaryData::logo_pngSize);
        g.drawImage(logo, juce::Rectangle<float>((float) (getWidth() - kPad) - 96.f, 20.f, 96.f, 40.f), juce::RectanglePlacement::xRight | juce::RectanglePlacement::yMid);
        g.setColour(edge); for (auto& t : titles) g.fillRect(t->getX() + 3, t->getBottom(), t->getWidth() - 3, 1);
    }

    void resized() override {
        const int W = getWidth(), footer = buttons.empty() && menus.empty() ? 14 : 52, rowH = plan.rowHeight, bigW = 170;
        const int bottom = getHeight() - footer, top = bottom - rowH * (int) plan.rows.size();
        const int tw = juce::GlyphArrangement::getStringWidthInt(heading(58.f), plan.name);
        name.setBounds(kPad - 3, 12, tw + 14, 56); lore.setBounds(kPad + tw + 22, 14, W - tw - 2 * kPad - 150, 52);
        view->setBounds(kPad, 78, W - 2 * kPad, top - 78 - 14);
        place(*big, { kPad, top, bigW - 24, juce::jmin(bottom - top - 8, 256) }, 122, 6);
        size_t n = 0, tn = 0; int y = top;
        for (auto& row : plan.rows) {
            const int gap = 18, x0 = kPad + bigW, cell = (W - kPad - x0 - gap * ((int) row.size() - 1)) / columns();
            int x = x0;
            for (auto& gr : row) {
                titles[tn++]->setBounds(x - 3, y, cell * (int) gr.knobs.size() + 3, 21);
                for (size_t i = 0; i < gr.knobs.size(); ++i) { place(*knobs[n++], { x, y + 28, cell, rowH - 34 }, plan.face, 0); x += cell; }
                x += gap;
            }
            y += rowH;
        }
        int x = kPad;
        for (auto& b : buttons) { const int w = wide(b->button.getButtonText()) + 26; b->button.setBounds(x, getHeight() - 44, w, 28); x += w + 8; }
        x = W - kPad;
        for (size_t i = menus.size(); i-- > 0;) {
            auto& m = *menus[i]; const int w = plan.choices[i].width, say = wide(plan.choices[i].word) + 14;
            m.box.setBounds(x -= w, getHeight() - 44, w, 28); m.word.setBounds(x -= say, getHeight() - 44, say - 6, 28); x -= 10;
        }
        rain = {};
    }

private:
    static constexpr int kPad = 24;
    struct Knob { Dial slider; Word label; std::unique_ptr<State::SliderAttachment> att; };
    struct Press { juce::ToggleButton button; std::unique_ptr<State::ButtonAttachment> att; };
    struct Menu { juce::ComboBox box; Word word; std::unique_ptr<State::ComboBoxAttachment> att; };

    juce::String plain(const char* id) const { return state.getParameter(id)->getName(64); }  // for the host and screen readers
    static int wide(const juce::String& s) { return juce::GlyphArrangement::getStringWidthInt(mono(11.f, 0.06f), s.toUpperCase()); }
    int columns() const { int m = 1; for (auto& row : plan.rows) { int c = 0; for (auto& gr : row) c += (int) gr.knobs.size(); m = juce::jmax(m, c); } return m; }
    static juce::String bare(juce::String s) { // the number without its unit
        if (! s.containsAnyOf("0123456789")) return "Nothing";
        s = s.trim().upToFirstOccurrenceOf(" ", false, false);
        if (s.fromFirstOccurrenceOf(".", false, false).length() > 2) { const double v = s.getDoubleValue(); s = juce::String(v, std::abs(v) >= 100.0 ? 0 : 2); }
        return s.startsWith("-") && s.getDoubleValue() == 0.0 ? s.substring(1) : s;           // no "-0.0"
    }
    std::unique_ptr<Knob> knob(const Mark& what, bool large) {
        auto k = std::make_unique<Knob>();
        k->slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag); k->slider.sign = juce::Drawable::parseSVGPath(sign(what.sign)); k->slider.setTitle(plain(what.id));
        k->label.set(juce::String(what.word).toUpperCase(), mono(large ? 16.f : 11.f, 0.04f), bone, juce::Justification::centred);
        addAndMakeVisible(k->label); addAndMakeVisible(k->slider);
        k->slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, large ? 104 : 70, large ? 26 : 20);
        k->att = std::make_unique<State::SliderAttachment>(state, what.id, k->slider);
        k->slider.textFromValueFunction = [say = k->slider.textFromValueFunction] (double v) { return bare(say(v)); };
        k->slider.updateText();
        return k;
    }
    static void place(Knob& k, juce::Rectangle<int> a, int face, int gap) {
        const int top = 18, value = k.slider.getTextBoxHeight(); a = a.withSizeKeepingCentre(a.getWidth(), top + gap + face + value);
        k.label.setBounds(a.removeFromTop(top)); a.removeFromTop(gap); k.slider.setBounds(a);
    }
    // the falling letters behind the website, standing still
    juce::Image makeRain(float scale) const {
        juce::Image im(juce::Image::ARGB, juce::roundToInt((float) getWidth() * scale), juce::roundToInt((float) getHeight() * scale), true);
        juce::Graphics g(im); g.addTransform(juce::AffineTransform::scale(scale)); g.setFont(mono(11.f)); juce::Random r(303);
        const juce::String letters("01ABCDEFGHJKLMNPRSTUVXYZ<>/\\|+*#");
        for (int x = 4; x < getWidth(); x += 18) {
            const auto colour = r.nextInt(3) == 0 ? purple : lime;
            for (int y = -r.nextInt(200); y < getHeight();) {
                const int len = 6 + r.nextInt(14);
                for (int i = 0; i < len; ++i, y += 13) {
                    const int at = r.nextInt(letters.length());
                    g.setColour(colour.withAlpha(0.02f + 0.11f * (float) i / (float) len)); g.drawText(letters.substring(at, at + 1), x, y, 12, 13, juce::Justification::centred);
                }
                y += 60 + r.nextInt(260);
            }
        }
        return im;
    }
    void tick(Knob& k) {
        k.label.tick(rnd, k.slider.isMouseButtonDown());
        const float s = k.label.slipping() > 1 ? (float) (rnd.nextInt(5) - 2) : 0.f; if (s != k.slider.slip) { k.slider.slip = s; k.slider.repaint(); }
    }
    void timerCallback() override {
        if (view->update()) view->step();
        name.tick(rnd, false); tick(*big); for (auto& k : knobs) tick(*k);
        for (auto& w : titles) w->tick(rnd, false);
        for (auto& m : menus) m->word.tick(rnd, false);
        if (++frames % 330 == 0 && plan.says.size() > 1) lore.say(plan.says[(frames / 330) % plan.says.size()]); else lore.tick(rnd, false);
    }

    State& state; Layout plan; Look look; std::unique_ptr<View> view; juce::Random rnd; int frames = 0;
    Word name, lore; std::unique_ptr<Knob> big; std::vector<std::unique_ptr<Knob>> knobs; std::vector<std::unique_ptr<Word>> titles;
    std::vector<std::unique_ptr<Press>> buttons; std::vector<std::unique_ptr<Menu>> menus; juce::Image rain; float rainScale = 0.f;
};
}
