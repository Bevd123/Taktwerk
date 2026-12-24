// Views of the filter, space, drive, modulation and utility effects, after js/audio/effects/{eq,space,drive,mod,util}.js.
// Curves are computed from the parameters; EQ and filter also show the live spectrum (Live.cpp).
#include "FxViews.h"
#include "Live.h"
#include "tk/dsp.h"
#include "tk/fxlfo.h"

namespace ui::plug {
namespace {
constexpr float PI = 3.14159265f, TAU = 6.2831853f;
juce::Colour argb(uint32_t c) { return juce::Colour(0xff000000u | c); }
std::unique_ptr<Cell> cellOf(const juce::String& title, Graph* g, std::function<juce::String()> info = {}) { auto c = std::make_unique<Cell>(title, g, g->height); c->info = std::move(info); return c; }
float svf(tk::Svf::Type t, float f0, float q, float gain, float f) { tk::Svf s; s.set(t, f0, q, gain, 48000); return (float)s.magnitude(f, 48000); }
std::vector<juce::Point<float>> response(float w, float h, float lo, float hi, const std::function<float(float f)>& dbOf, float step = 1.5f) { std::vector<juce::Point<float>> p; for (float x = 0; x < w + step; x += step) p.push_back({ std::min(x, w), dy(juce::jlimit(lo - 6, hi + 6, dbOf(xf(x, w))), h, lo, hi) }); return p; }
Handle handle(juce::Point<float> at, juce::Colour c, Ids ids, std::function<void(float, float, Session::Gesture&)> move) { return { at, c, std::move(ids), std::move(move) }; }
/** one full LFO cycle set */
void lfoWave(juce::Graphics& g, juce::Rectangle<float> r, int shape, float amp, float cycles, float offset, juce::Colour col) {
    std::vector<juce::Point<float>> p; for (float x = 0; x <= r.getWidth(); x += 1.5f) p.push_back({ r.getX() + x, r.getCentreY() - tk::lfoValue(shape, x / r.getWidth() * cycles + offset) * amp * r.getHeight() / 2 * .92f }); curve(g, p, col, -1e9f, 2);
}

std::shared_ptr<Spectrum> spectrumBehind(Ctx& c, Graph& g) {
    struct State { Spectrum s; std::vector<float> l = std::vector<float>(Spectrum::kSize), r = std::vector<float>(Spectrum::kSize); };
    auto st = std::make_shared<State>(); g.spectrum = std::shared_ptr<Spectrum>(st, &st->s);
    g.live = [&c, st](float dt) { const int n = readTap(c, st->l, st->r); return st->s.update(st->l.data(), st->r.data(), n, .78f, dt); };
    return g.spectrum;
}

// ------------------------------------------------------------ EQ
enum { Off, Bell, LS, HS, LC12, LC24, HC12, HC24, Notch, Band };
const int kDefType[] { LS, Bell, Bell, Bell, Bell, Bell, HS };
const uint32_t kBandColour[] { 0xe8705f, 0xe0a35c, 0xcdbf6a, 0x8fb573, 0x5fae97, 0x62a5c4, 0xa883c9 };
std::string bp(int b, char what) { return { 'b', (char)('1' + b), what }; }
bool isCut(int t) { return t >= LC12 && t <= HC24; }
bool hasGain(int t) { return t >= Bell && t <= HS; }
float bandMag(const Ctx& c, int b, float f) {
    static const tk::Svf::Type kind[] { tk::Svf::Peak, tk::Svf::Peak, tk::Svf::LowShelf, tk::Svf::HighShelf, tk::Svf::HP, tk::Svf::HP, tk::Svf::LP, tk::Svf::LP, tk::Svf::Notch, tk::Svf::BP };
    const int t = juce::jlimit(0, 9, c.index(bp(b, 't'))); if (t == Off) return 1; const float f0 = c.get(bp(b, 'f')), q = c.get(bp(b, 'q')), g = c.get(bp(b, 'g')); const bool two = t == LC24 || t == HC24;
    float m = svf(kind[t], f0, isCut(t) ? db(two ? .541f : q) : q, hasGain(t) ? g : 0, f); if (two) m *= svf(kind[t], f0, db(q * 1.848f), 0, f); return m;
}
void eq(Ctx& c, Layout& l) {
    l.width = 640; l.colour = col::ink; auto sel = std::make_shared<int>(1); const float LO = -26, HI = 26;
    for (int b = 0; b < 7; b++) for (char k : { 't', 'f', 'g', 'q' }) l.covered.push_back(bp(b, k));
    auto* g = new Graph(c, 250, "EQ"); g->reach = 20; g->setTooltip("Punkte ziehen, Mausrad ändert die Güte, Doppelklick setzt ein Band"_u);
    auto spec = spectrumBehind(c, *g);
    g->draw = [&c, sel, spec, LO, HI](juce::Graphics& q, float w, float h) {
        freqGrid(q, w, h); dbGrid(q, w, h, LO, HI, 12); spec->draw(q, w, h, engineRate(c), -96, -6, col::ink3);
        const int s = *sel; if (c.index(bp(s, 't')) != Off) curve(q, response(w, h, LO, HI, [&](float f) { return db(bandMag(c, s, f)); }), argb(kBandColour[s]).withAlpha(.7f), dy(0, h, LO, HI), 1);
        curve(q, response(w, h, LO, HI, [&](float f) { return eqDb(c, f); }, 1), col::ink, -1e9f, 2);
    };
    auto pos = [&c, LO, HI](int b, float w, float h) { const int t = c.index(bp(b, 't')); return juce::Point<float>(fx(c.get(bp(b, 'f')), w), dy(hasGain(t) ? juce::jlimit(LO + 2, HI - 2, c.get(bp(b, 'g'))) : isCut(t) ? juce::jlimit(-20.f, 20.f, db(c.get(bp(b, 'q')))) : 0.f, h, LO, HI)); };
    g->handles = [&c, pos, LO, HI](float w, float h) {
        std::vector<Handle> r;
        for (int b = 0; b < 7; b++) {
            const int t = c.index(bp(b, 't')); const Ids ids = hasGain(t) || t == Off ? Ids { bp(b, 'f'), bp(b, 'g') } : Ids { bp(b, 'f'), bp(b, 'q') };
            auto x = handle(pos(b, w, h), argb(kBandColour[b]).withAlpha(t == Off ? .35f : 1.f), ids, [&c, b, w, h, LO, HI](float mx, float my, Session::Gesture& s) {
                if (c.index(bp(b, 't')) == Off) c.set(bp(b, 't'), (float)kDefType[b], &s);
                const int type = c.index(bp(b, 't')); c.set(bp(b, 'f'), xf(mx, w), &s); const float d = yd(my, h, LO, HI);
                if (hasGain(type)) c.set(bp(b, 'g'), std::abs(d) < .4f ? 0 : d, &s); else if (isCut(type)) c.set(bp(b, 'q'), juce::jlimit(.3f, 10.f, std::pow(10.f, d / 20)), &s);
            });
            x.label = juce::String(b + 1); r.push_back(std::move(x));
        }
        return r;
    };
    // band strip: type and the three values of the selected band
    struct BandStrip final : Part {
        Ctx& c; std::shared_ptr<int> sel; Graph* graph; juce::OwnedArray<juce::TextButton> tabs; std::unique_ptr<Picker> type; Knob f, gain, q; int built = -1;
        BandStrip(Ctx& x, std::shared_ptr<int> s, Graph* gr) : c(x), sel(std::move(s)), graph(gr), f(x.s, x.path("b1f"), "Freq"), gain(x.s, x.path("b1g"), "Gain"), q(x.s, x.path("b1q"), "Güte"_u) {
            for (int i = 0; i < 7; i++) { auto* b = tabs.add(new juce::TextButton(juce::String(i + 1))); b->setTitle("Band " + juce::String(i + 1)); b->setWantsKeyboardFocus(false); b->setColour(juce::TextButton::buttonOnColourId, argb(kBandColour[i])); b->onClick = [this, i] { *sel = i; refresh(); graph->repaint(); }; addAndMakeVisible(b); }
            for (auto* k : { &f, &gain, &q }) addAndMakeVisible(k);
        }
        int heightFor(int w) override { return w < 460 ? 92 : 62; }
        void resized() override {
            auto r = getLocalBounds().reduced(4, 3); auto t = getWidth() < 460 ? r.removeFromTop(26) : r.removeFromLeft(7 * 27).withSizeKeepingCentre(7 * 27, 26); for (auto* b : tabs) b->setBounds(t.removeFromLeft(std::min(27, getWidth() / 8)).reduced(1, 0));
            r.removeFromLeft(8); if (type) type->setBounds(r.removeFromLeft(std::min(120, r.getWidth() / 3)).withSizeKeepingCentre(std::min(120, r.getWidth()), 26)); r.removeFromLeft(8); for (auto* k : { &f, &gain, &q }) k->setBounds(r.removeFromLeft(56).withSizeKeepingCentre(56, 56));
        }
        void paint(juce::Graphics& g2) override { g2.setColour(col::panel2); g2.fillRoundedRectangle(getLocalBounds().toFloat(), 5); }
        void refresh() override {
            if (built != *sel) { built = *sel; type = std::make_unique<Picker>(c.s, c.path(bp(built, 't'))); addAndMakeVisible(*type); f.setPath(c.path(bp(built, 'f'))); gain.setPath(c.path(bp(built, 'g'))); q.setPath(c.path(bp(built, 'q'))); f.colour = gain.colour = q.colour = argb(kBandColour[built]); for (int i = 0; i < 7; i++) tabs[i]->setToggleState(i == built, juce::dontSendNotification); resized(); }
            type->refresh(); f.refresh(); gain.refresh(); q.refresh();
        }
    };
    auto strip = std::make_unique<BandStrip>(c, sel, g); auto* sp = strip.get();
    auto choose = [sel, sp, g](int b) { *sel = b; sp->refresh(); g->repaint(); };
    g->picked = [choose](int h) { choose(h); };
    g->wheel = [&c, sel, choose](int h, int dir, juce::Point<float>, Session::Gesture& s) { const int b = h >= 0 ? h : *sel; c.set(bp(b, 'q'), c.val(bp(b, 'q')) * (dir > 0 ? 1.12f : 1 / 1.12f), &s); choose(b); };
    g->dbl = [&c, choose, LO, HI, g](int h, juce::Point<float> p) {
        if (h >= 0) { c.one("EQ", [&](Session::Gesture& s) { c.set(bp(h, 'g'), 0, &s); if (isCut(c.index(bp(h, 't')))) c.set(bp(h, 'q'), .71f, &s); }); choose(h); return; }
        // a free spot: take an unused band, else the unused-looking bell or shelf nearest in frequency
        const float w = (float)g->getWidth(), ht = (float)g->getHeight(), f = xf(p.x, w); int best = -1; for (int b = 0; b < 7 && best < 0; b++) if (c.index(bp(b, 't')) == Off) best = b;
        if (best < 0) { float bd = 1e9f; for (int b = 0; b < 7; b++) if (hasGain(c.index(bp(b, 't'))) && c.val(bp(b, 'g')) == 0) { const float d = std::abs(std::log(c.val(bp(b, 'f')) / f)); if (d < bd) { bd = d; best = b; } } }
        if (best < 0) return; c.one("EQ-Band setzen", [&](Session::Gesture& s) { c.set(bp(best, 't'), Bell, &s); c.set(bp(best, 'f'), f, &s); c.set(bp(best, 'g'), yd(p.y, ht, LO, HI), &s); }); choose(best);
    };
    g->menu = [&c, sel, choose](Menu& m, int h, juce::Point<float>) {
        const int b = h >= 0 ? h : *sel; choose(b); m.head("Band " + juce::String(b + 1)); const auto id = bp(b, 't'); const auto d = c.pd(id);
        for (int i = 0; i < (int)d.options.size(); i++) m.item(str(d.options[(size_t)i]), [&c, id, i, choose, b] { c.set(id, (float)i); choose(b); }, true, c.index(id) == i);
        m.sep(); for (char k : { 'f', 'g', 'q' }) { juce::PopupMenu sub = handleMenu(c, { bp(b, k) }); m.sub(str(c.pd(bp(b, k)).name), std::move(sub)); }
    };
    auto cell = cellOf("Frequenzgang", g, [&c, sel] { const int b = *sel; return "Band " + juce::String(b + 1) + ": " + str(c.pd(bp(b, 't')).options[(size_t)juce::jlimit(0, 9, c.index(bp(b, 't')))]) + ", " + c.fmt(bp(b, 'f')); });
    l.row(std::move(cell)); l.row(std::move(strip));
}

// ------------------------------------------------------------ Filter
void filter(Ctx& c, Layout& l) {
    l.width = 560; const float LO = -42, HI = 24; auto* g = new Graph(c, 190, "Filter"); g->anywhere = true;
    auto mag = [&c](float f0, float f) { const int t = juce::jlimit(0, 3, c.index("type")); const float r = c.get("res"); static const tk::Svf::Type k[] { tk::Svf::LP, tk::Svf::HP, tk::Svf::BP, tk::Svf::Notch }; const float Q = .5f + r * r * 16, q1 = t < 2 ? -3 + r * r * 27 : t == 3 ? .4f + r * 6 : Q, q2 = t < 2 ? -3 + r * 8 : t == 3 ? .4f + r * 6 : Q * .6f; float m = svf(k[t], f0, q1, 0, f); if (c.on("slope")) m *= svf(k[t], f0, q2, 0, f); return m; };
    auto spec = spectrumBehind(c, *g);
    g->draw = [&c, mag, spec, LO, HI](juce::Graphics& q, float w, float h) {
        freqGrid(q, w, h); dbGrid(q, w, h, LO, HI, 12, false); spec->draw(q, w, h, engineRate(c), -96, -6, col::cool); const float f0 = c.get("cut"), a = std::abs(c.get("amt")), e = c.get("env");
        if (a > 0 || e != 0) { const float x1 = fx(juce::jlimit(20.f, 20000.f, f0 * std::pow(2.f, -a + std::min(0.f, e))), w), x2 = fx(juce::jlimit(20.f, 20000.f, f0 * std::pow(2.f, a + std::max(0.f, e))), w); q.setColour(col::acc.withAlpha(.1f)); q.fillRect(x1, 0.f, x2 - x1, h); }
        curve(q, response(w, h, LO, HI, [&](float f) { return db(mag(f0, f)); }), col::cool, h, 2);
    };
    g->handles = [&c](float w, float h) { std::vector<Handle> r; r.push_back(handle({ fx(c.get("cut"), w), h * (.75f - c.get("res") * .6f) }, col::acc, { "cut", "res" }, [&c, w, h](float x, float y, Session::Gesture& s) { c.set("cut", xf(x, w), &s); c.set("res", (.75f - y / h) / .6f, &s); })); return r; };
    g->wheel = [&c](int, int dir, juce::Point<float>, Session::Gesture& s) { c.set("res", c.val("res") + (float)dir * .03f, &s); };
    auto cell = cellOf("Filterkurve", g, [&c] { return c.fmt("cut") + ", Resonanz " + c.fmt("res"); }); cell->addTool(makeControl(c.s, c.path("type")), 100); cell->addTool(makeControl(c.s, c.path("slope")), 76); l.row(std::move(cell));
}

// ------------------------------------------------------------ Formant
void formant(Ctx& c, Layout& l) {
    l.width = 540; static const float VOW[5][4] { { 730, 1090, 2440, 3400 }, { 530, 1840, 2480, 3500 }, { 270, 2290, 3010, 3700 }, { 570, 840, 2410, 3300 }, { 300, 870, 2240, 3200 } }, VG[5][4] { { 1, .5f, .25f, .12f }, { 1, .35f, .3f, .15f }, { 1, .25f, .22f, .15f }, { 1, .5f, .12f, .08f }, { 1, .35f, .08f, .06f } };
    auto* g = new Graph(c, 190, "Formant"); g->anywhere = true;
    g->draw = [&c](juce::Graphics& q, float w, float h) {
        const float v = juce::jlimit(0.f, 4.f, c.get("vowel")), sh = std::pow(2.f, c.get("shift") / 12), res = c.get("q"), H = h - 34, d = c.get("depth"); freqGrid(q, w, H, false);
        const int a = std::min(3, (int)v); const float t = v - (float)a; float f0[4], amp[4]; for (int i = 0; i < 4; i++) { f0[i] = VOW[a][i] * std::pow(VOW[a + 1][i] / VOW[a][i], t) * sh; amp[i] = VG[a][i] + (VG[a + 1][i] - VG[a][i]) * t; }
        curve(q, response(w, H, -36, 6, [&](float f) { float s = 0; for (int i = 0; i < 4; i++) s += svf(tk::Svf::BP, f0[i], res * (1 + (float)i * .35f), 0, f) * amp[i]; return db(s); }), col::ink, H, 2);
        q.setColour(juce::Colour(0xff221f25)); q.fillRect(0.f, H, w, 34.f); auto X = [w](float x) { return 26 + x / 4 * (w - 52); }; q.setColour(col::line2); q.fillRect(X(0), H + 16, X(4) - X(0), 2.f);
        if (d > 0) { q.setColour(col::acc.withAlpha(.5f)); q.fillRect(X(juce::jlimit(0.f, 4.f, v - d)), H + 15, X(juce::jlimit(0.f, 4.f, v + d)) - X(juce::jlimit(0.f, 4.f, v - d)), 4.f); }
        const char* VN[] { "A", "E", "I", "O", "U" }; for (int i = 0; i < 5; i++) { q.setColour(juce::Colour(0xff221f25)); q.fillRect(X((float)i) - 9, H + 6, 18.f, 22.f); q.setColour(std::abs(v - (float)i) < .5f ? col::ink : col::ink3); q.setFont(cond(14, true)); q.drawText(VN[i], juce::Rectangle<float>(X((float)i) - 9, H + 6, 18, 22), juce::Justification::centred, false); }
    };
    g->handles = [&c](float w, float h) { std::vector<Handle> r; r.push_back(handle({ 26 + c.get("vowel") / 4 * (w - 52), h - 31 }, col::acc, { "vowel" }, [&c, w](float x, float, Session::Gesture& s) { c.set("vowel", (x - 26) / (w - 52) * 4, &s); })); r.back().xOnly = true; return r; };
    l.row(cellOf("Vokal", g, [&c] { return "Schärfe "_u + c.fmt("q"); }));
}

// ------------------------------------------------------------ Reverb
void reverb(Ctx& c, Layout& l) {
    l.width = 560; auto* g = new Graph(c, 180, "Hall"); g->anywhere = true; g->setTooltip("Ziehen: Nachhall und Dämpfung. Mausrad: Größe."_u);
    auto TX = [](float t, float w) { return 12 + std::sqrt(t / 14) * (w - 24); }; auto XT = [](float x, float w) { const float u = juce::jlimit(0.f, 1.f, (x - 12) / (w - 24)); return u * u * 14; };
    auto DY = [](float f, float h) { return h - 26 - std::log(f / 600) / std::log(30.f) * (h - 48); }; auto YD = [](float y, float h) { return 600 * std::pow(30.f, juce::jlimit(0.f, 1.f, (h - 26 - y) / (h - 48))); };
    g->draw = [&c, TX, XT, DY](juce::Graphics& q, float w, float h) {
        const float base = h - 18, pre = c.get("pre"), decay = std::max(.05f, c.get("decay")), size = c.get("size"), early = c.get("early"), damp = c.get("damp"); const int mode = c.index("mode");
        for (float t : { .1f, .5f, 1.f, 2.f, 4.f, 8.f, 12.f }) { const float x = std::floor(TX(t, w)); q.setColour(juce::Colour(0xff2a262d)); q.fillRect(x, 0.f, 1.f, base); label(q, t < 1 ? juce::String((int)std::lround(t * 1000)) + " ms" : juce::String((int)t) + " s", x, h - 5, col::ink3, juce::Justification::horizontallyCentred); }
        // energy envelope of the impulse response of this room type (space.js: reverbIR)
        const float tail = mode == 6 ? std::min(3.f, .25f + decay * .5f) : mode == 7 ? .12f + std::min(.8f, decay * .25f) : std::min(14.f, decay * 1.05f + .05f);
        static const float build[] { .012f, .05f, .002f, .12f, .004f, .001f, 0, .002f }; const float b = build[juce::jlimit(0, 7, mode)] * (.4f + size * 1.4f), hue = juce::jlimit(0.f, 1.f, std::log(damp / 600) / std::log(30.f));
        const auto colour = juce::Colour((juce::uint8)(232 - hue * 73), (juce::uint8)(160 + hue * 51), (juce::uint8)(110 + hue * 104), .75f);
        for (float x = TX(pre, w); x < w; x += 3) {
            const float t = XT(x, w) - pre; if (t > tail) break; if (t < 0) continue; const float u = t / tail;
            const float env = mode == 6 ? std::pow(u, 2.2f) : mode == 7 ? std::min(1.f, t / .004f) * (1 - u * .35f) : (1 - std::exp(-t / (b + 1e-4f))) * std::exp(-6.9078f * t / decay);
            const float v = std::sqrt(juce::jlimit(0.f, 1.f, env)) * (base - 30); q.setColour(colour); q.fillRect(x, base - v, 2.f, v);
        }
        if (mode < 5 && early > 0) { juce::Random r(77); const float span = (mode == 4 ? .02f : .012f + size * .075f) * (mode == 3 ? 1.7f : 1.f); const int taps = mode == 2 ? 5 : 11; q.setColour(col::ink); for (int i = 0; i < taps; i++) { const float t = pre + span * std::pow(((float)i + .6f + r.nextFloat() * .7f) / (float)taps, 1.25f) + .002f; q.fillRect(TX(t, w), base - early * std::pow(.86f, (float)i) * (base - 30), 1.f, early * std::pow(.86f, (float)i) * (base - 30)); } }
        q.setColour(col::line2); q.fillRect(0.f, base, w, 1.f);
        if (pre > .001f) { const float dash[] { 3, 3 }; q.setColour(col::warn); q.drawDashedLine({ TX(pre, w), 0, TX(pre, w), base }, dash, 2); }
        q.setColour(col::acc.withAlpha(.5f)); const float x = TX(std::min(13.8f, decay), w); q.fillRect(x, DY(damp, h), 1.f, base - DY(damp, h));
    };
    g->handles = [&c, TX, XT, DY, YD](float w, float h) { std::vector<Handle> r; r.push_back(handle({ TX(std::min(13.8f, c.get("decay")), w), DY(c.get("damp"), h) }, col::acc, { "decay", "damp" }, [&c, w, h, XT, YD](float x, float y, Session::Gesture& s) { c.set("decay", XT(x, w), &s); c.set("damp", YD(y, h), &s); })); return r; };
    g->wheel = [&c](int, int dir, juce::Point<float>, Session::Gesture& s) { c.set("size", c.val("size") + (float)dir * .04f, &s); };
    auto cell = cellOf("Nachhallverlauf", g, [&c] { return c.fmt("decay") + ", Predelay " + juce::String((int)std::lround(c.get("pre") * 1000)) + " ms"; }); cell->addTool(makeControl(c.s, c.path("mode")), 112); l.row(std::move(cell));
}

// ------------------------------------------------------------ Delay
void delay(Ctx& c, Layout& l) {
    l.width = 560; auto* g = new Graph(c, 170, "Delay"); g->anywhere = true;
    auto seconds = [&c] { return c.on("sync") ? (float)(tk::rateBeats(c.get("div")) * 60 / c.s.p().tempo) : c.get("time"); }; auto bar = [&c] { return (float)(4 * 60 / c.s.p().tempo); };
    auto X = [bar](float t, float w) { return 14 + t / bar() * (w - 28); };
    g->draw = [&c, seconds, bar, X](juce::Graphics& q, float w, float h) {
        const float mid = h / 2, t = seconds(), fb = c.get("fb"), off = c.get("off"), A = mid - 22; const int mode = c.index("mode");
        for (int i = 0; i <= 16; i++) { const float x = std::floor(X(bar() * (float)i / 16, w)); q.setColour(juce::Colour(i % 4 ? 0xff262329 : 0xff3b363f)); q.fillRect(x, 0.f, 1.f, h); if (i % 4 == 0 && i < 16) label(q, juce::String(i / 4 + 1), x + 4, 12, col::ink3); }
        q.setColour(col::line2); q.fillRect(0.f, mid, w, 1.f); label(q, "L", w - 6, 14, col::ink2, juce::Justification::right); label(q, "R", w - 6, h - 5, col::ink2, juce::Justification::right);
        q.setColour(col::ink2); const float dry = c.get("dry"); q.fillRect(X(0, w) - 2, mid - A * dry, 4.f, A * 2 * dry);
        float a = .25f + c.get("wet") * .75f; auto tap = [&](float x, float v, bool up) { if (x > w) return; q.setColour((up ? col::cool : juce::Colour(0xffe0a35c)).withAlpha(.75f)); const float y = v * A; q.fillRoundedRectangle(x - 3, up ? mid - y : mid, 6, y, 2); };
        const float tl = t * (1 + std::max(0.f, -off)), tr = t * (1 + std::max(0.f, off));
        if (mode == 1) { float pos = 0; bool left = true; for (int i = 0; i < 80 && a > .01f; i++) { pos += left ? tl : tr; if (X(pos, w) > w) break; tap(X(pos, w), a, left); a *= std::max(fb, .0001f); left = !left; } }
        else for (int i = 1; i < 200 && a > .01f; i++) { if (X(tl * (float)i, w) > w) break; tap(X(tl * (float)i, w), a, true); tap(X(tr * (float)i, w), a, false); a *= fb; }
    };
    g->handles = [&c, seconds, bar, X](float w, float h) {
        std::vector<Handle> r; r.push_back(handle({ std::min(w - 12, X(seconds(), w)), h / 2 - c.get("fb") * (h / 2 - 22) }, col::acc, c.on("sync") ? Ids { "div", "fb" } : Ids { "time", "fb" }, [&c, bar, w, h](float x, float y, Session::Gesture& s) {
            const float t = juce::jlimit(0.f, 1.f, (x - 14) / (w - 28)) * bar();
            if (c.on("sync")) { int best = 0; float bd = 1e9f; for (int i = 0; i < 16; i++) { const float e = std::abs(std::log((float)(tk::rateBeats((float)i) * 60 / c.s.p().tempo) / std::max(.01f, t))); if (e < bd) { bd = e; best = i; } } c.set("div", (float)best, &s); } else c.set("time", t, &s);
            c.set("fb", (h / 2 - y) / (h / 2 - 22), &s);
        })); return r;
    };
    auto cell = cellOf("Echos über einen Takt"_u, g, [&c, seconds] { return (c.on("sync") ? c.fmt("div") + ", " : juce::String()) + juce::String((int)std::lround(seconds() * 1000)) + " ms"; }); cell->addTool(makeControl(c.s, c.path("mode")), 100); l.row(std::move(cell));
}

// ------------------------------------------------------------ Convolver
struct Cab { tk::Svf::Type type; float f, q, g; };
const std::vector<Cab>& cabinet(int ir) {
    using T = tk::Svf; static const std::vector<std::vector<Cab>> F { {},
        { { T::HP, 85, 1 }, { T::Peak, 130, 1.4f, 5 }, { T::Peak, 420, 1, -5 }, { T::Peak, 2600, 1.2f, 8 }, { T::LP, 4600, 2 }, { T::LP, 5200, 0 } }, { { T::HP, 45, 2 }, { T::Peak, 90, 1.2f, 6 }, { T::Peak, 700, .8f, -5 }, { T::LP, 2800, 1 }, { T::LP, 3600, 0 } },
        { { T::HP, 340, 3 }, { T::Peak, 900, 2, 8 }, { T::Peak, 2200, 3, 6 }, { T::LP, 4200, 2 } }, { { T::HP, 420, 3 }, { T::HP, 380, 0 }, { T::Peak, 1500, 1.4f, 7 }, { T::LP, 3100, 3 }, { T::LP, 3300, 0 } },
        { { T::Peak, 310, 14, 20 }, { T::Peak, 620, 14, 17 }, { T::Peak, 935, 14, 15 }, { T::Peak, 1560, 12, 13 }, { T::HP, 180, 0 } }, { { T::Peak, 190, 7, 14 }, { T::Peak, 340, 8, 12 }, { T::Peak, 610, 6, 8 }, { T::LP, 3800, 0 }, { T::HP, 90, 0 } },
        { { T::HP, 60, 0 }, { T::Peak, 110, 1, 3 }, { T::Peak, 3200, .8f, -2 }, { T::LP, 9000, 0 }, { T::LP, 10500, 0 } } };
    return F[(size_t)juce::jlimit(0, 7, ir)];
}
void conv(Ctx& c, Layout& l) {
    l.width = 560; auto* g = new Graph(c, 150, "Faltung"); g->setMouseCursor(juce::MouseCursor::NormalCursor);
    auto load = [&c](std::string id) { if (!c.s.p().sample(id)) return; auto v = copyOf(c.data()); if (!v.getDynamicObject()) v = new juce::DynamicObject; v.getDynamicObject()->setProperty("sample", str(id)); const int ir = c.def->index("ir"); c.apply("Impulsantwort laden", [&](tk::Project&, tk::PChannel*, tk::PFx* f) { f->data = utf8(juce::JSON::toString(v, true)); f->params.resize(c.def->params.size()); f->params[(size_t)ir] = 0; }); };
    g->draw = [&c](juce::Graphics& q, float w, float h) {
        const int ir = c.index("ir"); const float len = c.get("len");
        if (ir == 0) {
            const auto id = utf8(c.text("sample")); if (!sampleWave(q, c, id, { 6, 6, w - 12, h - 12 }, col::cool, c.on("rev"), 0, len)) label(q, "Sample aus dem Browser hierher ziehen", w / 2, h / 2 - 8, col::ink2, juce::Justification::horizontallyCentred, 12);
            return;
        }
        freqGrid(q, w, h); dbGrid(q, w, h, -36, 24, 12);   // the colour of the built-in box
        curve(q, response(w, h, -36, 24, [&](float f) { float m = 1; for (auto& s : cabinet(ir)) m *= svf(s.type, s.f, s.q, s.g, f); return db(m); }, 1), col::cool, h, 1.8f);
    };
    struct Holder final : DropZone { std::unique_ptr<Graph> graph; using DropZone::DropZone; }; auto* holder = new Holder(c); holder->graph.reset(g); holder->addAndMakeVisible(g); holder->dropped = load;
    auto cell = std::make_unique<Cell>("", holder, g->height); cell->setTitleControl(std::make_unique<Pick>([&c] { return sampleName(c, utf8(c.text("sample"))); }, [&c, load](Menu& m) { sampleMenu(m, c, utf8(c.text("sample")), load); }), 190);
    cell->info = [&c] { const auto x = c.s.p().sample(utf8(c.text("sample"))); return c.index("ir") == 0 && x ? juce::String(x->seconds() * c.get("len"), 2) + " s" : juce::String(); }; cell->addTool(makeControl(c.s, c.path("ir")), 120); l.row(std::move(cell));
}

// ------------------------------------------------------------ Distortion, crusher, exciter, vinyl
float shapeCurve(int s, float x) {
    switch (s) { case 0: return x >= 0 ? 1 - std::exp(-x * 1.1f) : -(1 - std::exp(x * .8f)) * .92f; case 1: return std::tanh(x); case 2: return juce::jlimit(-1.f, 1.f, x); case 3: return x > 0 ? std::tanh(x * 1.6f) * .75f : std::tanh(x * .55f); case 4: return (x > 0 ? 1.f : x < 0 ? -1.f : 0.f) * std::pow(1 - std::exp(-std::abs(x) * 4), .6f);
        case 5: { const float t = std::fmod(std::fmod(x + 1, 4.f) + 4, 4.f); return t < 2 ? t - 1 : 3 - t; } case 6: return std::sin(x * PI / 2); default: return std::tanh(std::abs(x) * 1.3f) * 1.5f - .5f; }
}
void distortion(Ctx& c, Layout& l) {
    l.width = 520; auto* g = new Graph(c, 180, "Distortion"); g->anywhere = true; g->setTooltip("Hoch/runter: Drive, links/rechts: Bias"_u);
    g->draw = [&c](juce::Graphics& q, float w, float h) {
        const int s = c.index("shape"); const float d = std::pow(10.f, c.get("drive") / 20), b = c.get("bias") * .8f, S = std::min(h, w * .5f), m = S / 2, oy = h / 2;
        auto X = [&](float x) { return m + x * m * .94f; }; auto Y = [&](float y) { return oy - y * oy * .86f; };
        float top = .3f; for (float x : { -1.f, -.5f, .5f, 1.f }) top = std::max(top, std::abs(shapeCurve(s, x * d + b))); const float mk = std::min(1.f, 1 / top);
        auto f = [&](float x) { return juce::jlimit(-1.1f, 1.1f, shapeCurve(s, x * d + b) * mk); };
        q.setColour(juce::Colour(0xff2a262d)); q.fillRect(m, 0.f, 1.f, h); q.fillRect(0.f, oy, S, 1.f); const float dash[] { 3, 4 }; q.setColour(col::line2); q.drawDashedLine({ X(-1), Y(-1), X(1), Y(1) }, dash, 2);
        std::vector<juce::Point<float>> p; for (int i = 0; i <= 300; i++) { const float x = (float)i / 150 - 1; p.push_back({ X(x), Y(f(x)) }); } curve(q, p, col::ink, -1e9f, 2);
        const float x0 = S + 10; q.setColour(juce::Colour(0xff19171b)); q.fillRect(x0, 0.f, w - x0, h); q.setColour(juce::Colour(0xff2a262d)); q.fillRect(x0, oy, w - x0, 1.f);
        std::vector<juce::Point<float>> in, out; for (float x = 0; x <= w - x0; x += 1) { const float v = std::sin(x / (w - x0) * TAU * 2) * .7f; in.push_back({ x0 + x, oy - v * oy * .8f }); out.push_back({ x0 + x, oy - f(v) * oy * .8f }); } curve(q, in, col::ink3, -1e9f, 1); curve(q, out, col::cool, -1e9f, 1.6f);
        label(q, "Eingang", w - 58, 15, col::ink3, juce::Justification::right); label(q, "Ausgang", w - 8, 15, col::cool, juce::Justification::right);
    };
    g->handles = [&c](float w, float h) { const float S = std::min(h, w * .5f); std::vector<Handle> r; r.push_back(handle({ S / 2 + c.get("bias") * S * .42f, h - 8 - c.get("drive") / 48 * (h - 16) }, col::acc, { "drive", "bias" }, [&c, S, h](float x, float y, Session::Gesture& s) { c.set("drive", (h - 8 - y) / (h - 16) * 48, &s); const float b = (x - S / 2) / (S * .42f); c.set("bias", std::abs(b) < .04f ? 0 : b, &s); })); return r; };
    auto cell = cellOf("Kennlinie", g, [&c] { return "Drive " + c.fmt("drive"); }); cell->addTool(makeControl(c.s, c.path("shape")), 130); l.row(std::move(cell));
}
void crusher(Ctx& c, Layout& l) {
    l.width = 500; auto* g = new Graph(c, 160, "Bitcrusher"); g->anywhere = true; g->setTooltip("Hoch/runter: Bits, links/rechts: Rate"_u);
    g->draw = [&c](juce::Graphics& q, float w, float h) {
        const float steps = std::pow(2.f, c.get("bits") - 1), n = juce::jlimit(1.f, 160.f, c.get("rate") / 300), o = h / 2; auto f = [](float x) { return std::sin(x * TAU) * .75f + std::sin(x * 18.85f) * .15f; };
        if (steps < 40) { q.setColour(juce::Colour(0xff262329)); for (int i = -(int)steps; i <= (int)steps; i++) q.fillRect(0.f, o - (float)i / steps * o * .95f, w, 1.f); }
        fn(q, w, col::ink3, [&](float x) { return o - f(x / w) * o * .95f; }, -1e9f, 1, 1);
        std::vector<juce::Point<float>> p; for (int i = 0; i < (int)std::ceil(n); i++) { const float x0 = (float)i / n, v = std::round(f(x0) * steps) / steps, y = o - v * o * .95f; p.push_back({ x0 * w, y }); p.push_back({ std::min(w, (float)(i + 1) / n * w), y }); } curve(q, p, col::cool, -1e9f, 1.8f);
    };
    g->handles = [&c](float w, float h) { std::vector<Handle> r; r.push_back(handle({ 8 + c.norm("rate") * (w - 16), h - 8 - c.norm("bits") * (h - 16) }, col::acc, { "bits", "rate" }, [&c, w, h](float x, float y, Session::Gesture& s) { c.setN("bits", (h - 8 - y) / (h - 16), &s); c.setN("rate", (x - 8) / (w - 16), &s); })); return r; };
    l.row(cellOf("Treppenkurve", g, [&c] { return c.fmt("bits") + " Bit, " + c.fmt("rate"); }));
}
void exciter(Ctx& c, Layout& l) {
    l.width = 500; auto* g = new Graph(c, 160, "Exciter");
    g->draw = [&c](juce::Graphics& q, float w, float h) {
        freqGrid(q, w, h); const float x = fx(c.get("freq"), w), a = c.get("amt"), b = c.get("bass"), xb = fx(c.get("bf"), w);
        q.setGradientFill(juce::ColourGradient(col::warn.withAlpha(.04f), x, 0, col::warn.withAlpha(.05f + a * .35f), w, 0, false)); q.fillRect(x, 0.f, w - x, h); q.setColour(col::warn); q.fillRect(x, 0.f, 1.f, h);
        q.setColour(juce::Colour(0xffe0a35c).withAlpha(.05f + b * .25f)); q.fillRect(0.f, 0.f, xb, h); q.setColour(juce::Colour(0xffe0a35c)); q.fillRect(xb, 0.f, 1.f, h);
        label(q, "Druck", 8, 14, juce::Colour(0xffe0a35c)); label(q, "Glanz", w - 8, 14, col::warn, juce::Justification::right);
    };
    g->handles = [&c](float w, float h) { std::vector<Handle> r; const char* ids[2][2] { { "freq", "amt" }, { "bf", "bass" } }; for (int i = 0; i < 2; i++) { const std::string f = ids[i][0], a = ids[i][1]; r.push_back(handle({ fx(c.get(f), w), h - 24 - c.get(a) * (h - 44) }, i ? juce::Colour(0xffe0a35c) : col::warn, { f, a }, [&c, f, a, w, h](float x, float y, Session::Gesture& s) { c.set(f, xf(x, w), &s); c.set(a, (h - 24 - y) / (h - 44), &s); })); } return r; };
    l.row(cellOf("Höhen und Bass"_u, g, [&c] { return "ab " + c.fmt("freq"); }));
}
void vinyl(Ctx& c, Layout& l) {
    l.width = 500; auto* g = new Graph(c, 160, "Vinyl");
    g->draw = [&c](juce::Graphics& q, float w, float h) { freqGrid(q, w, h); dbGrid(q, w, h, -30, 12, 12); const float lo = c.get("lo"), hi = c.get("hi"); curve(q, response(w, h, -30, 12, [&](float f) { return db(svf(tk::Svf::HP, lo, -3, 0, f) * svf(tk::Svf::LP, hi, -3, 0, f)); }), col::cool, h, 1.8f); };
    g->handles = [&c](float w, float h) { std::vector<Handle> r; for (const std::string id : { "lo", "hi" }) r.push_back(handle({ fx(c.get(id), w), dy(-3, h, -30, 12) }, col::acc, { id }, [&c, id, w](float x, float, Session::Gesture& s) { c.set(id, xf(x, w), &s); })); for (auto& x : r) x.xOnly = true; return r; };
    l.row(cellOf("Frequenzgang", g, [&c] { return c.fmt("lo") + " bis " + c.fmt("hi"); }));
}

// ------------------------------------------------------------ Modulation
void chorus(Ctx& c, Layout& l) {
    l.width = 530; auto* g = new Graph(c, 140, "Chorus"); g->anywhere = true;
    g->draw = [&c](juce::Graphics& q, float w, float h) {
        const int n = c.index("voices"); const float d = c.get("depth"), y0 = 14 + (1 - (c.get("dly") - .004f) / .036f) * (h - 60), wide = c.get("width"); const uint32_t cols[] { 0x9fd3d6, 0x62a5c4, 0xa883c9, 0x8fb573 }; grid(q, w, h, 8, 1);
        for (int i = 0; i < n; i++) for (int s = 0; s < 2; s++) fn(q, w, argb(cols[i % 4]).withAlpha(s ? .45f : .9f), [&](float x) { return y0 + 18 + (float)i * 9 - std::sin((x / w * 1.5f + (float)i * .29f + (float)s * .25f * wide) * 6.283f) * d * (h * .3f); }, -1e9f, 1.4f, 3);
    };
    g->handles = [&c](float w, float h) { std::vector<Handle> r; r.push_back(handle({ juce::jlimit(8.f, w - 8, c.norm("rate") * w), juce::jlimit(8.f, h - 8, h * (1 - c.get("depth"))) }, col::acc, { "rate", "depth" }, [&c, w, h](float x, float y, Session::Gesture& s) { c.setN("rate", x / w, &s); c.set("depth", 1 - y / h, &s); })); return r; };
    l.row(cellOf("Stimmen", g, [&c] { const int n = c.index("voices"); return juce::String(n) + (n == 1 ? " Stimme" : " Stimmen") + ", " + c.fmt("rate"); }));
}
/** flanger and phaser: the comb response at the LFO's centre, the LFO below */
void comb(Ctx& c, Layout& l, bool phaser) {
    l.width = 540; auto* g = new Graph(c, 200, "Modulation"); g->anywhere = true; g->setTooltip("Links/rechts: Tiefe, hoch/runter: Feedback, Mausrad: Mix");
    g->draw = [&c, phaser](juce::Graphics& q, float w, float h) {
        const float hw = h - 46, fbk = c.get("fb"), m = c.get("mix"), a = std::cos(m * PI / 2), b = std::sin(m * PI / 2) * std::sqrt(1 - fbk * fbk * (phaser ? .8f : .85f)), fb = fbk * (phaser ? .92f : 1.f);
        freqGrid(q, w, hw, false);
        curve(q, response(w, hw, -30, 15, [&](float f) { const float ph = phaser ? 2 * (float)(2 * std::lround(c.get("stages") / 2)) * std::atan(f / c.get("freq")) : TAU * f * c.get("dly"); const float cs = std::cos(ph), sn = std::sin(ph), dr = 1 - fb * cs, di = fb * sn, n = dr * dr + di * di, wr = (cs * dr - sn * di) / n, wi = (-sn * dr - cs * di) / n; return 20 * std::log10(std::hypot(a + b * wr, b * wi) + 1e-4f); }, 1), col::ink, hw, 1.6f);
        q.setColour(juce::Colour(0xff19171b)); q.fillRect(0.f, hw, w, 46.f); const juce::Rectangle<float> r(10, hw + 5, w - 20, 36); const int shape = c.index("shape"); const float amp = std::max(.08f, c.get("depth")), sp = c.get("spread");
        if (sp > .02f) lfoWave(q, r, shape, amp, 2, sp / 2, col::cool.withAlpha(.35f)); lfoWave(q, r, shape, amp, 2, 0, col::cool);
    };
    g->handles = [&c](float w, float h) { std::vector<Handle> r; r.push_back(handle({ juce::jlimit(9.f, w - 9, w * c.get("depth")), juce::jlimit(9.f, h - 55, (h - 46) * (.5f - c.get("fb") * .5f)) }, col::acc, { "depth", "fb" }, [&c, w, h](float x, float y, Session::Gesture& s) { c.set("depth", x / w, &s); const float v = 1 - y / (h - 46) * 2; c.set("fb", std::abs(v) < .04f ? 0 : juce::jlimit(-.95f, .95f, v), &s); })); return r; };
    g->wheel = [&c](int, int dir, juce::Point<float>, Session::Gesture& s) { c.set("mix", c.val("mix") + (float)dir * .03f, &s); };
    l.row(cellOf("Kammfilter", g, [&c, phaser] { return (phaser ? "Mitte " + c.fmt("freq") : "Delay " + juce::String(c.get("dly") * 1000, 2) + " ms") + ", Feedback " + c.fmt("fb"); }));
}
void tremolo(Ctx& c, Layout& l) {
    l.width = 500; auto* g = new Graph(c, 140, "Tremolo"); g->anywhere = true; g->setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
    g->draw = [&c](juce::Graphics& q, float w, float h) {
        const float d = c.get("depth"), off = c.get("phase") / 360; const int sh = c.index("shape"); grid(q, w, h, 8, 1); auto Y = [h](float v) { return 20 + (1 - v) * (h - 34); };
        auto f = [&](float o) { return [&, o](float x) { return Y(1 - d / 2 + d / 2 * tk::lfoValue(sh, x / w * 2 + o)); }; };
        if (off > 0) fn(q, w, juce::Colour(0xffe0a35c), f(off), -1e9f, 1.6f, 1); fn(q, w, col::cool, f(0), h, 1.8f, 1);
    };
    g->handles = [&c](float w, float h) { std::vector<Handle> r; r.push_back(handle({ w / 2, 20 + c.get("depth") * (h - 34) }, col::acc, { "depth" }, [&c, h](float, float y, Session::Gesture& s) { c.set("depth", (y - 20) / (h - 34), &s); })); return r; };
    l.row(cellOf("Verlauf", g, [&c] { return "Tiefe " + c.fmt("depth") + ", " + (c.on("sync") ? c.fmt("div") : c.fmt("rate")); }));
}
// as the web view: the carrier over time in a strip on top, below it its place on the frequency axis over the live spectrum
void ring(Ctx& c, Layout& l) {
    l.width = 520; constexpr float kTop = 52; auto* g = new Graph(c, 170, "Ringmodulator"); g->anywhere = true; g->setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
    auto spec = spectrumBehind(c, *g);
    g->draw = [&c, spec, kTop](juce::Graphics& q, float w, float h) {
        const float f = c.get("freq"), am = c.get("am"); static const int shape[] { 0, 1, 4, 2 }; const int sh = shape[juce::jlimit(0, 3, c.index("wave"))]; const float cycles = juce::jlimit(3.f, 24.f, 3 + std::log2(f / 20 + 1) * 2.5f);
        { juce::Graphics::ScopedSaveState ss(q); q.setOrigin(0, (int)kTop); freqGrid(q, w, h - kTop); spec->draw(q, w, h - kTop, engineRate(c), -96, -6, col::cool); }
        q.setColour(juce::Colour(0xff19171b)); q.fillRect(0.f, 0.f, w, kTop);
        fn(q, w, col::cool, [&](float x) { return kTop / 2 - (tk::lfoValue(sh, x / w * cycles) * (1 - am * .5f) + am * .5f) * kTop * .38f; }, -1e9f, 1.5f, 1);
        q.setColour(col::acc); q.fillRect(fx(std::max(20.f, f), w) - .75f, kTop, 1.5f, h - kTop);
    };
    g->handles = [&c, kTop](float w, float) { std::vector<Handle> r; r.push_back(handle({ juce::jlimit(0.f, w, fx(std::max(20.f, c.get("freq")), w)), kTop + 14 }, col::acc, { "freq" }, [&c, w](float x, float, Session::Gesture& s) { c.set("freq", xf(x, w), &s); })); r.back().xOnly = true; return r; };
    l.row(cellOf("Träger und Spektrum"_u, g, [&c] { return c.fmt("freq"); }));
}
void pitch(Ctx& c, Layout& l) {
    l.width = 520; auto* g = new Graph(c, 150, "Pitch"); g->anywhere = true; g->setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
    g->draw = [&c](juce::Graphics& q, float w, float h) {
        const float s = c.get("semi") + c.get("fine") / 100, base = h - 44, bw = (w - 32) / 48; auto X = [w](float v) { return 16 + (v + 24) / 48 * (w - 32); };
        for (int i = -24; i <= 24; i++) { const int n = ((i % 12) + 12) % 12; const bool black = n == 1 || n == 3 || n == 6 || n == 8 || n == 10; q.setColour(juce::Colour(black ? 0xff211e24 : n == 0 ? 0xff5a535c : 0xff3a353e)); q.fillRect(X((float)i) - bw / 2 + .5f, base, bw - 1, 34.f); if (n == 0) label(q, (i > 0 ? "+" : "") + juce::String(i), X((float)i), base - 4, col::ink3, juce::Justification::horizontallyCentred); }
        const float fbk = c.get("fb"); float a = .9f; for (int i = 1; i < 6 && a > .06f; i++) { const float x = X(juce::jlimit(-24.f, 24.f, s * (float)i)), hh = (base - 26) * a; q.setColour(col::cool.withAlpha(a)); q.fillRoundedRectangle(x - 4, base - 18 - hh, 8, hh, 3); a *= fbk; if (std::abs(s * (float)(i + 1)) > 24) break; }
    };
    g->handles = [&c](float w, float h) { const float s = c.get("semi") + c.get("fine") / 100; std::vector<Handle> r; r.push_back(handle({ 16 + (juce::jlimit(-24.f, 24.f, s) + 24) / 48 * (w - 32), h - 18 }, col::acc, { "semi" }, [&c, w](float x, float, Session::Gesture& q) { c.set("semi", std::round((x - 16) / (w - 32) * 48 - 24), &q); })); r.back().xOnly = true; return r; };
    g->dbl = [&c](int, juce::Point<float>) { c.one("Pitch", [&](Session::Gesture& s) { c.set("semi", 0, &s); c.set("fine", 0, &s); }); };
    l.row(cellOf("Tonhöhe"_u, g, [&c] { const float s = c.get("semi") + c.get("fine") / 100; return (s > 0 ? "+" : "") + juce::String(s, c.get("fine") != 0 ? 2 : 0) + " HT"; }));
}
// ------------------------------------------------------------ Utilities
void stereo(Ctx& c, Layout& l) {
    l.width = 420; auto* g = new Graph(c, 180, "Stereo"); g->anywhere = true; g->setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
    g->draw = [&c](juce::Graphics& q, float w, float h) {
        const float cx = w / 2, cy = h - 24, rot = c.get("rot") * PI / 180, sp = std::min(1.8f, c.get("width")) * PI / 4.2f; const float R = std::min(h - 40, w / 2 - 20);
        juce::Path p; p.startNewSubPath(cx, cy); p.addCentredArc(cx, cy, R, R, 0, rot - sp, rot + sp); p.closeSubPath(); q.setColour(col::cool.withAlpha(.2f)); q.fillPath(p); q.setColour(col::cool); q.strokePath(p, juce::PathStrokeType(1.6f));
        q.setColour(col::line2); juce::Path half; half.addCentredArc(cx, cy, R, R, 0, -PI / 2, PI / 2, true); q.strokePath(half, juce::PathStrokeType(1)); q.fillRect(cx, cy - R, 1.f, R); label(q, "L", cx - R - 8, cy, col::ink2, juce::Justification::horizontallyCentred, 12); label(q, "R", cx + R + 8, cy, col::ink2, juce::Justification::horizontallyCentred, 12);
        if (c.get("bass") > 20.5f) label(q, "Mono unter " + c.fmt("bass"), cx, h - 6, col::ink3, juce::Justification::horizontallyCentred);
    };
    g->handles = [&c](float w, float h) { const float R = std::min(h - 40, w / 2 - 20), rot = c.get("rot") * PI / 180, a = rot + std::min(1.8f, c.get("width")) * PI / 4.2f; std::vector<Handle> r; r.push_back(handle({ w / 2 + std::sin(a) * R, h - 24 - std::cos(a) * R }, col::acc, { "width" }, [&c, w, h](float x, float y, Session::Gesture& s) { const float ang = std::atan2(x - w / 2, h - 24 - y) - c.get("rot") * PI / 180; c.set("width", std::max(0.f, ang) * 4.2f / PI, &s); })); return r; };
    g->dbl = [&c](int, juce::Point<float>) { c.set("width", 1); };
    l.row(cellOf("Stereobild", g, [&c] { return "Breite " + c.fmt("width"); }));
}
void gain(Ctx& c, Layout& l) {
    l.width = 420; auto* g = new Graph(c, 64, "Gain"); g->anywhere = true; g->setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
    auto X = [](float d, float w) { return 14 + (d + 60) / 84 * (w - 28); };
    g->draw = [&c, X](juce::Graphics& q, float w, float h) { for (int d : { -48, -36, -24, -12, 0, 12, 24 }) { const float x = X((float)d, w); q.setColour(d ? juce::Colour(0xff2a262d) : col::warn.withAlpha(.6f)); q.fillRect(x, 6.f, 1.f, h - 24); label(q, (d > 0 ? "+" : "") + juce::String(d), x, h - 6, col::ink3, juce::Justification::horizontallyCentred); } const float a = X(0, w), b = X(c.get("gain"), w); q.setColour(col::cool.withAlpha(.6f)); q.fillRect(std::min(a, b), 18.f, std::abs(b - a), 12.f); };
    g->handles = [&c, X](float w, float) { std::vector<Handle> r; r.push_back(handle({ X(c.get("gain"), w), 24 }, col::acc, { "gain" }, [&c, w](float x, float, Session::Gesture& s) { c.set("gain", (x - 14) / (w - 28) * 84 - 60, &s); })); r.back().xOnly = true; return r; };
    l.row(cellOf("Gain", g, [&c] { return c.fmt("gain"); }));
}
} // namespace

float eqDb(const Ctx& c, float f) { float m = 1; for (int b = 0; b < 7; b++) m *= bandMag(c, b, f); return db(m) + c.get("out"); }

void effectView(Ctx& c, Layout& l) {
    static const std::map<std::string, void (*)(Ctx&, Layout&)> views { { "eq", eq }, { "filter", filter }, { "formant", formant }, { "reverb", reverb }, { "delay", delay }, { "conv", conv }, { "distortion", distortion }, { "crusher", crusher }, { "exciter", exciter }, { "vinyl", vinyl }, { "chorus", chorus },
        { "flanger", [](Ctx& x, Layout& y) { comb(x, y, false); } }, { "phaser", [](Ctx& x, Layout& y) { comb(x, y, true); } }, { "tremolo", tremolo }, { "ring", ring }, { "pitch", pitch }, { "stereo", stereo }, { "gain", gain }, { "scope", analyzerView } };
    if (const auto i = views.find(c.type); i != views.end()) i->second(c, l);
}
} // namespace ui::plug
