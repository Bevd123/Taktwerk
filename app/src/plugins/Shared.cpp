// Graphics used by several plug-ins: envelope, voice filter, LFO, oscillator shapes, sample waveform.
#include "Base.h"
#include "tk/dsp.h"

namespace ui::plug {
float waveShape(int w, float x) {
    x -= std::floor(x);
    switch (w) {
        case 0: return std::sin(x * 6.2832f); case 1: return x < .25f ? 4 * x : x < .75f ? 2 - 4 * x : 4 * x - 4; case 2: return x < .5f ? 2 * x : 2 * x - 2; case 3: return x < .5f ? 1.f : -1.f; case 4: return x < .25f ? 1.f : -.33f; case 5: return x < .1f ? 1.f : -.12f; case 6: return std::max(0.f, std::sin(x * 6.2832f)) * 1.6f - .5f;
        case 7: { static const float a[6][2] = { { 1, 1 }, { 2, .8f }, { 3, .6f }, { 4, .5f }, { 6, .3f }, { 8, .25f } }; float s = 0; for (auto& h : a) s += h[1] * std::sin(h[0] * x * 6.2832f); return s / 2.1f; }
    }
    const float r = std::sin(std::floor(x * 90) * 91.7f) * 4375.5f; return (r - std::floor(r)) * 2 - 1;
}

// same stages as the voices: 12 = one low pass with up to 22 dB peak, 24 = a resonant one and a gentle one, else one section
float voiceFilterDb(int t, float cut, float res, float f) {
    if (t >= 5) return 0; const double sr = 48000; const float fc = std::min(cut, 21000.f);
    auto one = [&](tk::Svf::Type k, float q) { tk::Svf s; s.set(k, fc, q, 0, sr); return (float)(20 * std::log10(s.magnitude(f, sr) + 1e-6)); };
    if (t == 0) return one(tk::Svf::LP, res * 22); if (t == 1) return one(tk::Svf::LP, res * 20) + one(tk::Svf::LP, -3 + res * 5); if (t == 2) return one(tk::Svf::HP, res * 22);
    return one(t == 3 ? tk::Svf::BP : tk::Svf::Notch, .5f + res * 14);
}

static juce::String longTime(float x) { return x < 1 ? juce::String((int)std::lround(x * 1000)) + " ms" : juce::String(x, 1) + " s"; }

std::unique_ptr<Cell> adsrCell(Ctx& c, std::function<Ids()> idsOf, juce::Colour colour, juce::String title, int height) {
    auto* gr = new Graph(c, height, title);
    struct Geo { float xa, xd, xs, xr, y, H, u, base; };
    auto geo = [&c, idsOf](float w, float h) { const auto ids = idsOf(); const float P = 9, W = w - 2 * P, u = W / 3.7f, H = h - 2 * P; const auto &a = ids[0], &d = ids[1], &s = ids[2], &r = ids[3]; const float xa = P + c.norm(a) * u, xd = xa + 6 + c.norm(d) * u, y = P + (1 - (s.empty() ? 0.f : c.get(s))) * H, xs = std::max(xd + 8, P + W - u * (r.empty() ? .2f : 1.f) - 6), xr = r.empty() ? xs : xs + c.norm(r) * u + 4; return Geo { xa, xd, xs, xr, y, H, u, P + H }; };
    gr->draw = [geo, colour](juce::Graphics& g, float w, float h) {
        const float P = 9; const auto q = geo(w, h); grid(g, w, h, 8, 4); std::vector<juce::Point<float>> pts { { P, q.base } };
        auto ex = [&](float x0, float y0, float x1, float y1) { const float k = 3.2f; for (int i = 1; i <= 14; i++) { const float t = (float)i / 14, e = (1 - std::exp(-k * t)) / (1 - std::exp(-k)); pts.push_back({ x0 + (x1 - x0) * t, y0 + (y1 - y0) * e }); } };
        pts.push_back({ q.xa, P }); ex(q.xa, P, q.xd, q.y); pts.push_back({ q.xs, q.y }); if (q.xr > q.xs) ex(q.xs, q.y, q.xr, q.base); curve(g, pts, colour, q.base);
        const float dash[] = { 2, 3 }; g.setColour(juce::Colour(0x22ffffff)); g.drawDashedLine({ q.xs, P, q.xs, q.base }, dash, 2);
    };
    gr->handles = [geo, &c, idsOf, colour](float w, float h) {
        const auto ids = idsOf();
        const auto q = geo(w, h); const float P = 9; const auto a = ids[0], d = ids[1], s = ids[2], r = ids[3]; std::vector<Handle> l;
        l.push_back({ { q.xa, P }, colour, { a }, [&c, a, q, P](float x, float, Session::Gesture& g) { c.setN(a, (x - P) / q.u, &g); } });
        l.push_back({ { q.xd, q.y }, colour, s.empty() ? Ids { d } : Ids { d, s }, [&c, d, s, q, P](float x, float y, Session::Gesture& g) { c.setN(d, (x - q.xa - 6) / q.u, &g); if (!s.empty()) c.set(s, 1 - (y - P) / q.H, &g); } });
        if (!r.empty()) l.push_back({ { q.xr, q.base }, colour, { r }, [&c, r, q](float x, float, Session::Gesture& g) { c.setN(r, (x - q.xs - 4) / q.u, &g); } });
        return l;
    };
    auto cell = std::make_unique<Cell>(title, gr, height);
    cell->info = [&c, idsOf] { const auto ids = idsOf(); auto t = "A " + longTime(c.get(ids[0])) + "  D " + longTime(c.get(ids[1])); if (!ids[2].empty()) t << "  S " << (int)std::lround(c.get(ids[2]) * 100); if (!ids[3].empty()) t << "  R " << longTime(c.get(ids[3])); return t; };
    return cell;
}

std::unique_ptr<Cell> filterCell(Ctx& c, int height, int fixed) {
    auto* gr = new Graph(c, height, "Filter"); gr->anywhere = true;
    const float dB = -30, top = 24; auto type = [&c, fixed] { return fixed >= 0 ? fixed : c.index("fType"); };
    gr->draw = [&c, type, dB, top](juce::Graphics& g, float w, float h) {
        freqGrid(g, w, h); g.setColour(col::line2); g.fillRect(0.f, std::floor(dy(0, h, dB, top)), w, 1.f); const int t = type();
        const float env = c.has("fEnv") ? c.get("fEnv") : 0;
        auto draw = [&](float cut, juce::Colour col, bool fill) { fn(g, w, col, [&](float x) { return dy(juce::jlimit(dB - 4, top, voiceFilterDb(t, cut, c.get("fRes"), xf(x, w))), h, dB, top); }, fill ? h : -1e9f, fill ? 1.8f : 1.2f); };
        if (std::abs(env) > .001f && t != 5) draw(juce::jlimit(20.f, 20000.f, c.get("fCut") * std::pow(2.f, env * 6)), col::warn.withAlpha(.45f), false);
        draw(c.get("fCut"), t == 5 ? col::ink3 : col::warn, true);
    };
    gr->handles = [&c, type, dB, top](float w, float h) {
        std::vector<Handle> l; if (type() == 5) return l;
        l.push_back({ { juce::jlimit(6.f, w - 6, fx(c.get("fCut"), w)), dy(c.get("fRes") * 22, h, dB, top) }, col::warn, { "fCut", "fRes" }, [&c, w, h, dB, top](float x, float y, Session::Gesture& g) { c.set("fCut", xf(x, w), &g); c.set("fRes", yd(y, h, dB, top) / 22, &g); } });
        return l;
    };
    auto cell = std::make_unique<Cell>("Filter", gr, height);
    cell->info = [&c, type] { return type() == 5 ? juce::String("aus") : c.fmt("fCut"); };
    if (fixed < 0 && c.has("fType")) cell->addTool(makeControl(c.s, c.path("fType")), 112);
    return cell;
}

std::unique_ptr<Cell> lfoCell(Ctx& c, juce::Colour colour, int height) {
    auto* gr = new Graph(c, height, "LFO"); gr->anywhere = true;
    auto depth = [&c] { float a = 0; for (const char* id : { "lfoPitch", "lfoCut", "lfoAmp" }) if (c.has(id)) a = std::max(a, c.norm(id)); return a; };
    gr->draw = [&c, depth, colour](juce::Graphics& g, float w, float h) {
        grid(g, w, h, 8, 2); const int s = c.index("lfoShape"); const float n = juce::jlimit(.5f, 10.f, c.get("lfoRate") / 2), a = depth();
        fn(g, w, a > 0 ? colour : col::ink3, [&](float x) { float p = x / w * n; p -= std::floor(p); const float v = s == 0 ? std::sin(p * 6.283f) : s == 1 ? waveShape(1, p) : s == 2 ? (p < .5f ? 1.f : -1.f) : p * 2 - 1; return h / 2 - v * (h / 2 - 6) * (.15f + .85f * a); }, -1e9f, 1.6f, 1);
    };
    gr->handles = [&c, colour](float w, float h) { std::vector<Handle> l; l.push_back({ { 8 + c.norm("lfoRate") * (w - 16), h / 2 }, colour, { "lfoRate" }, [&c, w](float x, float, Session::Gesture& g) { c.setN("lfoRate", (x - 8) / (w - 16), &g); } }); return l; };
    auto cell = std::make_unique<Cell>("LFO", gr, height); cell->info = [&c] { return c.fmt("lfoRate"); };
    if (c.has("lfoShape")) cell->addTool(makeControl(c.s, c.path("lfoShape")), 100);
    return cell;
}

bool sampleWave(juce::Graphics& g, Ctx& c, const std::string& id, juce::Rectangle<float> r, juce::Colour colour, bool reversed, float a, float b) {
    const auto p = id.empty() ? nullptr : c.s.peaks(id);
    if (!p || p->frames <= 0) { g.setColour(colour.withAlpha(.4f)); g.fillRect(r.getX(), r.getCentreY(), r.getWidth(), 1.f); return false; }
    juce::Graphics::ScopedSaveState ss(g); if (reversed) g.addTransform(juce::AffineTransform(-1, 0, r.getX() + r.getRight(), 0, 1, 0));
    const float from = reversed ? 1 - b : a, to = reversed ? 1 - a : b;
    drawWave(g, *p, r, from * p->frames, std::max(1e-6, (double)(to - from)) * p->frames / std::max(1.f, r.getWidth()), 1.f, colour); return true;
}
} // namespace ui::plug
