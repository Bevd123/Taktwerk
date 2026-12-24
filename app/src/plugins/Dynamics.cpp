// Views of the dynamics effects, after js/audio/effects/dynamics.js: static curves and the drawn pump curve.
// Gain reduction and output level over time come from the engine (Live.cpp).
#include "FxViews.h"
#include "Live.h"
#include "tk/fxlfo.h"

namespace ui::plug {
namespace {
juce::Colour argb(uint32_t c) { return juce::Colour(0xff000000u | c); }
std::unique_ptr<Cell> cellOf(const juce::String& title, Graph* g, std::function<juce::String()> info = {}) { auto c = std::make_unique<Cell>(title, g, g->height); c->info = std::move(info); return c; }

/** compressor, gate, ducker and limiter: output over input (ducker: over the key signal) */
void transferView(Ctx& c, Layout& l) {
    l.width = 420; const std::string type = c.type; const float lo = type == "gate" ? -80.f : type == "limiter" ? -36.f : -60.f, hi = type == "limiter" ? 6.f : 0.f;
    auto* g = new Graph(c, 210, type == "limiter" ? "Limiter" : "Kennlinie"); g->anywhere = true;
    auto X = [lo, hi](float d, float w) { return (d - lo) / (hi - lo) * w; }; auto Y = [lo, hi](float d, float h) { return dy(d, h, lo, hi); };
    g->draw = [&c, lo, hi, X, Y, type](juce::Graphics& q, float w, float h) {
        for (float d = std::ceil(lo / 12) * 12; d <= hi; d += 12) { q.setColour(juce::Colour(0xff2a262d)); q.fillRect(X(d, w), 0.f, 1.f, h); q.fillRect(0.f, Y(d, h), w, 1.f); if (d > lo && d < hi) label(q, juce::String((int)d), X(d, w) + 3, h - 4, col::ink3); }
        const float dash[] { 3, 4 }; q.setColour(col::line2); q.drawDashedLine({ X(lo, w), Y(lo, h), X(hi, w), Y(hi, h) }, dash, 2);
        fn(q, w, col::ink, [&](float x) { return Y(std::max(lo - 20, dynOut(c, lo + x / w * (hi - lo))), h); }, h, 2, 1);
        if (type == "limiter") { q.setColour(col::warn); const float y = Y(c.get("ceil"), h); const float d2[] { 6, 4 }; q.drawDashedLine({ 0, y, w, y }, d2, 2); label(q, "Ceiling " + c.fmt("ceil"), w - 6, y + 13, col::warn, juce::Justification::right); }
        label(q, "Eingang", w - 6, h - 4, col::ink2, juce::Justification::right); label(q, type == "sidechain" ? juce::String("Pegel bei Signal der Quelle") : juce::String("Ausgang"), 6, 13, col::ink2);
    };
    g->handles = [&c, lo, hi, X, Y, type](float w, float h) {
        std::vector<Handle> r; auto inDb = [lo, hi, w](float x) { return lo + juce::jlimit(0.f, 1.f, x / w) * (hi - lo); };
        if (type == "limiter") r.push_back({ { X(juce::jlimit(lo, hi, c.get("ceil") - c.get("gain")), w), Y(c.get("ceil"), h) }, col::acc, { "ceil", "gain" }, [&c, h, lo, hi, inDb](float x, float y, Session::Gesture& s) { c.set("ceil", yd(y, h, lo, hi), &s); c.set("gain", c.get("ceil") - inDb(x), &s); } });
        else if (type == "sidechain") r.push_back({ { X(c.get("thr"), w), Y(juce::jlimit(lo, hi, c.get("thr") - c.get("amt") / 2), h) }, col::acc, { "thr", "amt" }, [&c, h, lo, hi, inDb](float x, float y, Session::Gesture& s) { c.set("thr", inDb(x), &s); c.set("amt", (c.get("thr") - yd(y, h, lo, hi)) * 2, &s); } });
        else r.push_back({ { X(c.get("thr"), w), Y(juce::jlimit(lo, hi, dynOut(c, c.get("thr"))), h) }, col::acc, { "thr" }, [&c, inDb](float x, float, Session::Gesture& s) { c.set("thr", inDb(x), &s); } });
        return r;
    };
    g->wheel = [&c, type](int, int dir, juce::Point<float>, Session::Gesture& s) {
        if (type == "comp") c.set("ratio", c.val("ratio") * (dir > 0 ? 1.1f : 1 / 1.1f), &s); else if (type == "gate" || type == "sidechain") c.set("amt", c.val("amt") + (float)dir * 2, &s); else c.set("gain", c.val("gain") + (float)dir * .5f, &s);
    };
    if (type == "comp") g->setTooltip("Ziehen: Threshold. Mausrad: Ratio."); else if (type == "limiter") g->setTooltip("Ziehen: Ceiling und Gain. Mausrad: Gain."); else g->setTooltip("Ziehen: Threshold. Mausrad: Tiefe."_u);
    l.row(cellOf("Kennlinie", g, [&c, type] { return type == "comp" ? c.fmt("thr") + ", Ratio " + c.fmt("ratio") : type == "limiter" ? "Gain " + c.fmt("gain") : c.fmt("thr") + ", Tiefe " + c.fmt("amt"); }));
    l.row(historyCell(c, type == "limiter" ? "Verlauf und Absenkung" : "Absenkung", type == "comp" || type == "limiter" ? 24.f : 48.f, false));
    if ((type == "sidechain") && c.val("sc") < .5f) { struct Note final : Part { Ctx& c; explicit Note(Ctx& x) : c(x) {} int heightFor(int) override { return 24; } void paint(juce::Graphics& q) override { if (c.val("sc") > .5f) return; q.setColour(col::warn); q.setFont(font(12.5f)); q.drawText("Quelle wählen – ohne sie passiert nichts."_u, getLocalBounds().reduced(4, 0), juce::Justification::centredLeft, true); } }; l.row(std::make_unique<Note>(c)); }
}

// ------------------------------------------------------------ Pumpe
const std::vector<std::pair<const char*, std::vector<PumpPoint>>>& shapes() {
    static const std::vector<std::pair<const char*, std::vector<PumpPoint>>> s {
        { "Kick-Pump", { { 0, 0, 0 }, { .06, 0, .08 }, { .62, 1, 0 }, { 1, 1, 0 } } }, { "Weich", { { 0, .15, -.1 }, { 1, 1, 0 } } }, { "Hart", { { 0, 0, 0 }, { .3, 0, .3 }, { .5, 1, 0 }, { 1, 1, 0 } } }, { "Offbeat", { { 0, 0, 0 }, { .45, 0, .2 }, { .55, 1, 0 }, { .95, 1, 0 }, { 1, 0, 0 } } },
        { "Gate 1/2", { { 0, 1, 0 }, { .48, 1, 0 }, { .5, 0, 0 }, { .98, 0, 0 }, { 1, 1, 0 } } }, { "Säge ab", { { 0, 1, .1 }, { 1, 0, 0 } } }, { "Gate-Muster", { { 0, 1, 0 }, { .17, 1, 0 }, { .19, 0, 0 }, { .25, 0, 0 }, { .26, 1, 0 }, { .3, 1, 0 }, { .32, 0, 0 }, { .5, 0, 0 }, { .51, 1, 0 }, { .67, 1, 0 }, { .69, 0, 0 }, { .75, 0, 0 }, { .76, .7, 0 }, { .86, .7, 0 }, { .88, 0, 0 }, { 1, 0, 0 } } },
        { "Welle", { { 0, 0, -.3 }, { .25, .5, .3 }, { .5, 1, -.3 }, { .75, .5, .3 }, { 1, 0, 0 } } }, { "Gerade", { { 0, 1, 0 }, { 1, 1, 0 } } } };
    return s;
}
void pump(Ctx& c, Layout& l) {
    l.width = 640; constexpr float PAD = 10; auto* g = new Graph(c, 200, "Pumpe zeichnen"); g->reach = 14; g->setTooltip("Klick setzt Punkte, Doppelklick löscht, Kreise biegen, Umschalt = fein"_u);
    auto X = [](double x, float w) { return PAD + (float)x * (w - 2 * PAD); }; auto Y = [](double y, float h) { return PAD + (1 - (float)y) * (h - 2 * PAD); };
    auto bendable = [](const std::vector<PumpPoint>& p, size_t i) { return p[i + 1].x - p[i].x > .05 && std::abs(p[i + 1].y - p[i].y) > .05; };
    auto phase = std::make_shared<double>(-1);
    // the play head of the curve, with the phase of the effect
    g->live = [&c, phase](float) { double next = -1; if (c.s.playing()) { next = c.s.tick() / tk::kPPQ / tk::rateBeats(c.get("div")) + c.get("off"); next -= std::floor(next); } const bool moved = next != *phase; *phase = next; return moved; };
    g->draw = [&c, X, Y, phase](juce::Graphics& q, float w, float h) {
        const auto p = pumpPoints(c); const double amt = c.get("amt");
        for (int i = 0; i <= 16; i++) { q.setColour(juce::Colour(i % 4 ? 0xff262329 : 0xff3b363f)); q.fillRect(std::floor(X(i / 16.0, w)), 0.f, 1.f, h); } for (double y : { 0.0, .5, 1.0 }) { q.setColour(juce::Colour(0xff2a262d)); q.fillRect(0.f, std::floor(Y(y, h)), w, 1.f); }
        std::vector<juce::Point<float>> line, full; const int n = (int)(w - 2 * PAD); for (int i = 0; i <= n; i++) { const double x = (double)i / n, v = pumpAt(p, x); line.push_back({ X(x, w), Y(1 - amt + amt * v, h) }); full.push_back({ X(x, w), Y(v, h) }); }
        if (amt < .99) curve(q, full, col::ink3, -1e9f, 1); curve(q, line, col::acc, Y(0, h), 2);
        if (*phase >= 0) { q.setColour(col::cool); q.fillRect(X(*phase, w), 0.f, 1.5f, h); }
    };
    // handles: every point, then the bend circles of the segments that can bend
    g->handles = [&c, X, Y, bendable](float w, float h) {
        const auto p = pumpPoints(c); std::vector<Handle> r;
        for (size_t i = 0; i < p.size(); i++) r.push_back({ { X(p[i].x, w), Y(p[i].y, h) }, col::acc, {}, [&c, i, w, h](float x, float y, Session::Gesture& s) {
            auto v = pumpPoints(c); if (i >= v.size()) return; double nx = juce::jlimit(0.0, 1.0, (double)(x - PAD) / (w - 2 * PAD)); const double snap = std::round(nx * 16) / 16; if (std::abs(snap - nx) < .012 && !juce::ModifierKeys::getCurrentModifiers().isShiftDown()) nx = snap;
            v[i].x = i == 0 ? 0 : i + 1 == v.size() ? 1 : std::max(v[i - 1].x + .002, std::min(v[i + 1].x - .002, nx)); v[i].y = juce::jlimit(0.0, 1.0, 1.0 - (double)(y - PAD) / (h - 2 * PAD)); setPumpPoints(c, "Pumpe zeichnen", v, &s); c.s.hint("Position " + juce::String((int)std::lround(v[i].x * 100)) + " %, Pegel " + juce::String((int)std::lround(v[i].y * 100)) + " %"); } });
        for (size_t i = 0; i + 1 < p.size(); i++) if (bendable(p, i)) {
            const double mx = (p[i].x + p[i + 1].x) / 2, up = p[i + 1].y > p[i].y ? 1 : -1; const juce::Point<float> at(X(mx, w), Y(pumpAt(p, mx), h));
            Handle b { at, col::ink2, {}, [&c, i, h, up](float, float y, Session::Gesture& s) { auto v = pumpPoints(c); if (i + 1 >= v.size()) return; const double mid = (v[i].y + v[i + 1].y) / 2, span = std::abs(v[i + 1].y - v[i].y) / 2; const double target = juce::jlimit(-1.0, 1.0, (1.0 - (double)(y - PAD) / (h - 2 * PAD) - mid) * up / std::max(.02, span));
                double lo = -1, hi = 1; for (int k = 0; k < 30; k++) { const double m = (lo + hi) / 2; std::vector<PumpPoint> seg { { 0, 0, m }, { 1, 1, 0 } }; if (pumpAt(seg, .5) * 2 - 1 < target) lo = m; else hi = m; } v[i].c = std::round((lo + hi) / 2 * 1000) / 1000; setPumpPoints(c, "Pumpe biegen", v, &s); } };
            b.radius = 3.5f; r.push_back(std::move(b));
        }
        return r;
    };
    auto del = [&c](int i) { auto v = pumpPoints(c); if (i <= 0 || i + 1 >= (int)v.size()) return; v.erase(v.begin() + i); setPumpPoints(c, "Punkt löschen"_u, v); };
    auto straight = [&c, bendable](int bend) { auto v = pumpPoints(c); int k = (int)v.size(); for (size_t i = 0; i + 1 < v.size(); i++) if (bendable(v, i) && k++ == bend) { v[i].c = 0; break; } setPumpPoints(c, "Krümmung zurücksetzen"_u, v); };
    // a press beside all handles sets a new point and drags it at once
    auto added = std::make_shared<int>(-1);
    g->paintDrag = [&c, g, added](juce::Point<float> at, Session::Gesture& s) {
        const float w = (float)g->getWidth(), h = (float)g->getHeight(); auto v = pumpPoints(c);
        const double x = juce::jlimit(0.0, 1.0, (double)(at.x - PAD) / (w - 2 * PAD)), y = juce::jlimit(0.0, 1.0, 1.0 - (double)(at.y - PAD) / (h - 2 * PAD));
        if (*added < 0) { if (v.size() >= 64) return; size_t i = 1; while (i + 1 < v.size() && v[i].x <= x) i++; v.insert(v.begin() + (long)i, { juce::jlimit(v[i - 1].x + .002, std::max(v[i - 1].x + .002, v[i].x - .002), x), y, 0 }); *added = (int)i; }
        else if (*added + 1 < (int)v.size()) { const auto i = (size_t)*added; v[i].x = std::max(v[i - 1].x + .002, std::min(v[i + 1].x - .002, x)); v[i].y = y; }
        setPumpPoints(c, "Punkt setzen", v, &s);
    };
    g->released = [added] { *added = -1; };
    g->dbl = [del, straight, &c](int h, juce::Point<float>) { const int n = (int)pumpPoints(c).size(); if (h >= n) straight(h); else if (h >= 0) del(h); };
    g->menu = [&c, del, straight](Menu& m, int h, juce::Point<float>) {
        const int n = (int)pumpPoints(c).size(); if (h >= n) m.item("Krümmung zurücksetzen"_u, [straight, h] { straight(h); }); else if (h >= 0) m.item("Punkt löschen"_u, [del, h] { del(h); }, h > 0 && h < n - 1);
        m.head("Form"); for (auto& [name, pts] : shapes()) m.item(str(name), [&c, pts = pts] { setPumpPoints(c, "Form laden", pts); });
    };
    l.row(cellOf("Hüllkurve pro Durchlauf"_u, g, [&c] { return "Länge "_u + c.fmt("div") + ", Stärke "_u + c.fmt("amt"); }));
    auto tools = std::make_unique<Strip>(c);
    tools->add(std::make_unique<Pick>([] { return juce::String("Form laden"); }, [&c](Menu& m) { for (auto& [name, pts] : shapes()) m.item(str(name), [&c, pts = pts] { setPumpPoints(c, "Form laden", pts); }); }), 120);
    tools->add(std::make_unique<Btn>(nullptr, "Umkehren", "Kurve senkrecht umkehren", [&c] { auto v = pumpPoints(c); for (auto& p : v) p.y = 1 - p.y; setPumpPoints(c, "Umkehren", v); }), 90, 24);
    tools->add(std::make_unique<Btn>(nullptr, "Spiegeln", "Kurve zeitlich spiegeln", [&c] { const auto v = pumpPoints(c); std::vector<PumpPoint> q; for (size_t i = v.size(); i-- > 0;) q.push_back({ 1 - v[i].x, v[i].y, i ? -v[i - 1].c : 0 }); setPumpPoints(c, "Spiegeln", q); }), 90, 24);
    l.row(std::move(tools)); l.row(historyCell(c, "Absenkung", 36, false));
}

// ------------------------------------------------------------ Transienten
void transient(Ctx& c, Layout& l) {
    l.width = 440; auto* g = new Graph(c, 180, "Transienten");
    auto env = [](float x, float A, float S) { const float at = std::min(1.f, x / .012f), d = std::exp(-std::max(0.f, x - .012f) * 5); return at * d * std::pow(10.f, (A * 9 * std::exp(-x * 26) + S * 9 * std::min(1.f, x * 2.4f)) / 20); };
    auto Y = [](float v, float h) { return h - 8 - std::min(1.25f, v * .55f) * (h - 20); };
    g->draw = [&c, env, Y](juce::Graphics& q, float w, float h) { const float A = c.get("attack"), S = c.get("sustain"); grid(q, w, h, 5, 1); fn(q, w, col::ink3, [&](float x) { return Y(env(x / w, 0, 0), h); }, -1e9f, 1, 1); fn(q, w, col::ink, [&](float x) { return Y(env(x / w, A, S), h); }, h, 2, 1); };
    g->handles = [&c, env, Y](float w, float h) {
        std::vector<Handle> r; const float A = c.get("attack"), S = c.get("sustain"); const std::pair<const char*, float> d[] { { "attack", .012f }, { "sustain", .55f } };
        for (auto& [pid, at] : d) { const std::string id = pid; const float x = std::max(14.f, at * w); r.push_back({ { x, Y(env(std::max(at, 14 / w), A, S), h) }, id == "attack" ? col::acc : col::warn, { id }, [&c, id, h, x, w, env, Y](float, float y, Session::Gesture& s) {
            float lo = -1, hi = 1; const float u = x / w; for (int k = 0; k < 24; k++) { const float m = (lo + hi) / 2, v = env(u, id == "attack" ? m : c.val("attack"), id == "attack" ? c.val("sustain") : m); if (Y(v, h) > y) lo = m; else hi = m; } c.set(id, (lo + hi) / 2, &s); } }); }
        return r;
    };
    l.row(cellOf("Hüllkurve eines Anschlags"_u, g, [&c] { return "Attack " + c.fmt("attack") + ", Sustain " + c.fmt("sustain"); }));
    l.row(historyCell(c, "Anhebung und Absenkung", 18, true));
}

// ------------------------------------------------------------ Multiband
void multiband(Ctx& c, Layout& l) {
    l.width = 560; const float LO = -48, HI = 6; auto* g = new Graph(c, 210, "Multiband"); g->reach = 14;
    g->draw = [&c, LO, HI](juce::Graphics& q, float w, float h) {
        freqGrid(q, w, h); const float xs[] { 0, fx(c.get("x1"), w), fx(c.get("x2"), w), w }, thr = c.get("thr"); const uint32_t cols[] { 0xe0a35c, 0x8fb573, 0x62a5c4 }; const char* names[] { "Tief", "Mitte", "Hoch" };
        for (int i = 0; i < 3; i++) { const float x = xs[i], bw = xs[i + 1] - x, yt = dy(thr, h, LO, HI), yu = dy(thr - 10, h, LO, HI), gy = dy(juce::jlimit(LO, HI, c.get("g" + std::to_string(i + 1)) - 20), h, LO, HI); const auto k = argb(cols[i]);
            q.setColour(k.withAlpha(.08f)); q.fillRect(x, 0.f, bw, h); q.setColour(k.withAlpha(.13f)); q.fillRect(x, 0.f, bw, yt); q.setColour(k.withAlpha(.5f)); q.fillRect(x, yt, bw, 1.f); q.fillRect(x, yu, bw, 1.f); q.setColour(k); q.fillRect(x + 8, gy - 1, std::max(0.f, bw - 16), 2.f); label(q, names[i], x + bw / 2, 16, col::ink2, juce::Justification::horizontallyCentred, 12); }
        for (int i = 1; i < 3; i++) { q.setColour(col::ink2); q.fillRect(xs[i] - 1, 0.f, 2.f, h); }
    };
    g->handles = [&c, LO, HI](float w, float h) {
        std::vector<Handle> r; const float x1 = fx(c.get("x1"), w), x2 = fx(c.get("x2"), w), xs[] { 0, x1, x2, w };
        for (const std::string id : { "x1", "x2" }) { r.push_back({ { fx(c.get(id), w), 40 }, col::ink2, { id }, [&c, id, w](float x, float, Session::Gesture& s) { c.set(id, xf(x, w), &s); } }); r.back().xOnly = true; }
        for (int i = 0; i < 3; i++) { const auto id = "g" + std::to_string(i + 1); r.push_back({ { (xs[i] + xs[i + 1]) / 2, dy(juce::jlimit(LO, HI, c.get(id) - 20), h, LO, HI) }, col::acc, { id }, [&c, id, h, LO, HI](float, float y, Session::Gesture& s) { c.set(id, yd(y, h, LO, HI) + 20, &s); } }); }
        return r;
    };
    l.row(cellOf("Drei Bänder"_u, g, [&c] { return c.fmt("x1") + " / " + c.fmt("x2"); }));
    l.row(historyCell(c, "Stärkste Absenkung"_u, 24, false));
}
} // namespace

std::vector<PumpPoint> pumpPoints(const Ctx& c) {
    std::vector<PumpPoint> r; if (auto* a = c.data().getProperty("points", {}).getArray()) for (auto& p : *a) r.push_back({ (double)p["x"], (double)p["y"], (double)p["c"] });
    if (r.size() < 2) r = shapes()[0].second;
    return r;
}
void setPumpPoints(Ctx& c, const juce::String& label, const std::vector<PumpPoint>& v, Session::Gesture* g) {
    c.editData(label, [&](juce::DynamicObject& o) { juce::Array<juce::var> a; for (auto& p : v) { auto* q = new juce::DynamicObject; q->setProperty("x", p.x); q->setProperty("y", p.y); q->setProperty("c", p.c); a.add(juce::var(q)); } o.setProperty("points", a); }, g);
}
double pumpAt(const std::vector<PumpPoint>& p, double x) {
    if (p.empty()) return 1; if (x <= p[0].x) return p[0].y;
    for (size_t i = 1; i < p.size(); i++) if (x <= p[i].x) { const auto &a = p[i - 1], &b = p[i]; const double d = b.x - a.x; if (d < 1e-6) return b.y; const double u = (x - a.x) / d, s = std::abs(a.c) < .01 ? u : a.c > 0 ? 1 - std::pow(1 - u, 1 + a.c * 5) : std::pow(u, 1 - a.c * 5); return a.y + (b.y - a.y) * s; }
    return p.back().y;
}
float dynOut(const Ctx& c, float x) {
    if (c.type == "comp") { const float thr = c.get("thr"), o = x - thr, s = 1 - 1 / c.get("ratio"), k = c.get("knee"), red = o <= -k / 2 ? 0 : o >= k / 2 ? s * o : s * (o + k / 2) * (o + k / 2) / (2 * k), mix = c.get("mix");
        return db((1 - mix) * std::pow(10.f, x / 20) + mix * std::pow(10.f, (x - red + c.get("makeup")) / 20)); }
    if (c.type == "gate") { const float thr = c.get("thr"), amt = c.get("amt"); return x - (x > thr ? 0 : x < thr - 4 ? amt : amt * (thr - x) / 4); }
    if (c.type == "sidechain") { const float u = juce::jlimit(0.f, 1.f, (x - c.get("thr")) / 6 + .5f), red = c.get("amt") * u * u * (3 - 2 * u), mix = c.get("mix"); return x + db(1 - mix + mix * std::pow(10.f, -red / 20)); }
    if (c.type == "limiter") return std::min(x + c.get("gain"), c.get("ceil"));
    return x;
}

void dynamicsView(Ctx& c, Layout& l) {
    if (c.type == "comp" || c.type == "gate" || c.type == "sidechain" || c.type == "limiter") transferView(c, l); else if (c.type == "pump") pump(c, l); else if (c.type == "transient") transient(c, l); else if (c.type == "multiband") multiband(c, l);
}
} // namespace ui::plug
