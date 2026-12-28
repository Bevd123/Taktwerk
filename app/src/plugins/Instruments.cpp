// Dedicated views of the synthesizers, after js/audio/instruments/*.js. All curves are computed from the parameters.
#include <array>
#include "Base.h"

namespace ui::plug {
namespace {
constexpr float PI = 3.14159265f, TAU = 6.2831853f;
juce::Colour argb(uint32_t c) { return juce::Colour(0xff000000u | c); }
std::unique_ptr<Cell> cellOf(const juce::String& title, Graph* g, std::function<juce::String()> info = {}) { auto c = std::make_unique<Cell>(title, g, g->height); c->info = std::move(info); return c; }

// ------------------------------------------------------------ 3x Osc
void triosc(Ctx& c, Layout& l) {
    l.width = 640; l.colour = argb(0xe0a35c);
    std::vector<std::unique_ptr<Part>> row;
    for (int i = 1; i <= 3; i++) {
        const auto n = std::to_string(i); auto* g = new Graph(c, 62, "Oszillator");
        g->draw = [&c, n](juce::Graphics& q, float w, float h) { grid(q, w, h, 4, 2); const int wv = c.index("w" + n); const float vol = c.get("vol" + n), k = juce::jlimit(.5f, 8.f, 2 * std::pow(2.f, c.get("co" + n) / 12)), ph = c.get("ph" + n); fn(q, w, vol > 0 ? argb(0xe0a35c) : col::ink3, [&](float x) { return h / 2 - waveShape(wv, x / w * k + ph) * (h / 2 - 5) * (.12f + .88f * std::sqrt(vol)); }, h / 2, 1.7f, .75f); };
        g->setTooltip("Klicken: nächste Wellenform"_u);
        g->press = [&c, n](juce::Point<float>) { c.set("w" + n, (float)((c.index("w" + n) + 1) % (int)c.pd("w" + n).options.size())); };
        auto cell = std::make_unique<Cell>(juce::String(i), g, 62); cell->addTool(makeControl(c.s, c.path("w" + n)), 100); row.push_back(std::move(cell));
    }
    l.rows.push_back(std::move(row));
    l.row(adsrCell(c, { "a", "d", "s", "r" }, l.colour), filterCell(c));
}
// ------------------------------------------------------------ Supersaw
void supersaw(Ctx& c, Layout& l) {
    l.width = 560; l.colour = argb(0x62a5c4); auto* g = new Graph(c, 112, "Verstimmung und Breite"); g->anywhere = true;
    static const std::vector<std::vector<float>> POS { { -1, 0, 1 }, { -1, -.56f, 0, .57f, .98f }, { -1, -.572f, -.178f, 0, .181f, .565f, .977f }, { -1, -.74f, -.46f, -.178f, 0, .181f, .48f, .72f, .977f } };
    g->draw = [&c](juce::Graphics& q, float w, float h) {
        const auto& pos = POS[(size_t)juce::jlimit(0, 3, c.index("voices"))]; const float det = c.norm("uniDet"), spr = c.get("uniSpr"), side = c.get("side"), m = h - 20; const auto col = argb(0x62a5c4);
        grid(q, w, h, 8, 4); q.setColour(juce::Colour(0x22ffffff)); q.fillRect(w / 2, 0.f, 1.f, h); int k = 0;
        for (float p : pos) { const float x = w / 2 + p * (4 + det * (w / 2 - 22)); const bool mid = p == 0; const float H = (mid ? 1 : .25f + .75f * side) * (m - 12), tilt = mid ? 0 : ((k++ & 1) ? 1.f : -1.f) * spr * 14; q.setGradientFill(juce::ColourGradient(col.withAlpha(.13f), x, m, col, x, m - H, false)); juce::Path pa; pa.startNewSubPath(x, m); pa.lineTo(x + tilt, m - H); q.strokePath(pa, juce::PathStrokeType(mid ? 4.f : 3.f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded)); }
        label(q, "← tiefer"_u, 6, h - 6, col::ink3); label(q, "höher →"_u, w - 6, h - 6, col::ink3, juce::Justification::right);
    };
    g->handles = [&c](float w, float h) { std::vector<Handle> r; r.push_back({ { 8 + c.norm("uniDet") * (w - 16), h - 8 - c.norm("uniSpr") * (h - 16) }, argb(0x62a5c4), { "uniDet", "uniSpr" }, [&c, w, h](float x, float y, Session::Gesture& s) { c.setN("uniDet", (x - 8) / (w - 16), &s); c.setN("uniSpr", (h - 8 - y) / (h - 16), &s); } }); return r; };
    l.row(cellOf("Unison", g, [&c] { static const int n[] { 3, 5, 7, 9 }; return juce::String(n[juce::jlimit(0, 3, c.index("voices"))]) + " Stimmen  ±"_u + c.fmt("uniDet") + "  Breite " + c.fmt("uniSpr"); }));
    l.row(adsrCell(c, { "a", "d", "s", "r" }, l.colour), filterCell(c));
}
// ------------------------------------------------------------ Wavetable (table generator of wavetable.js, for drawing)
using Harm = std::function<std::pair<float, float>(int)>;
std::pair<float, float> harmonic(int w, int n) {
    auto pulse = [n](float d) { const float s = std::sin(PI * (float)n * d), cs = std::cos(PI * (float)n * d), k = 2 / ((float)n * PI); return std::pair<float, float>(k * s * cs, k * s * s); };
    switch (w) { case 0: return { 0, n == 1 ? 1.f : 0.f }; case 1: return { 0, (n & 1) ? (n % 4 == 1 ? 1 : -1) * 8 / (PI * PI * (float)(n * n)) : 0 }; case 2: return { 0, (float)((n & 1) ? 2 : -2) / (PI * (float)n) }; default: return pulse(.5f); }
}
std::vector<float> wavetableShape(int t, int i) {
    constexpr int N = 96; std::vector<float> o(N, 0.f);
    auto fromHarmonics = [&](const Harm& f) { for (int n = 1; n < 48; n++) { const auto [a, b] = f(n); if (a != 0 || b != 0) for (int k = 0; k < N; k++) { const float w = TAU * (float)(n * k) / N; o[(size_t)k] += a * std::cos(w) + b * std::sin(w); } } };
    auto direct = [&](const std::function<float(float)>& f) { for (int k = 0; k < N; k++) o[(size_t)k] = f((float)k / N); };
    auto gauss = [](float x) { return std::exp(-x * x); };
    switch (t) {
        case 0: { static const float m[5][3] { { 0, 1, 0 }, { 1, 2, .35f }, { 2, 2, 0 }, { 2, 3, .55f }, { 3, 3, 0 } }; fromHarmonics([i](int n) { const auto a = harmonic((int)m[i][0], n), b = harmonic((int)m[i][1], n); const float x = m[i][2]; return std::pair<float, float>(a.first + (b.first - a.first) * x, a.second + (b.second - a.second) * x); }); break; }
        case 1: { static const float d[5] { .5f, .36f, .24f, .13f, .05f }; fromHarmonics([i](int n) { const float s = std::sin(PI * (float)n * d[i]), cs = std::cos(PI * (float)n * d[i]), k = 2 / ((float)n * PI); return std::pair<float, float>(k * s * cs, k * s * s); }); break; }
        case 2: { static const std::vector<std::vector<std::array<float, 3>>> sets { { { 1, 1.2f, .9f }, { 6, 1.6f, 1 }, { 9, 1.4f, .6f }, { 20, 3, .25f } }, { { 1, 1.2f, 1 }, { 4, 1.3f, .8f }, { 14, 2, .55f }, { 20, 3, .3f } }, { { 1, 1.1f, 1 }, { 2.3f, 1, .6f }, { 18, 2.4f, .5f }, { 24, 3, .3f } }, { { 1, 1.2f, .8f }, { 4, 1.4f, 1 }, { 7, 1.3f, .5f }, { 19, 3, .12f } }, { { 1, 1, 1 }, { 2.5f, 1.1f, .7f }, { 6, 1.2f, .15f }, { 18, 2, .06f } } };
            fromHarmonics([i, gauss](int n) { float a = 0; for (auto& s : sets[(size_t)i]) a += s[2] * gauss(((float)n - s[0]) / s[1]); return std::pair<float, float>(0.f, (a + .02f / (float)n) * ((n & 1) ? 1 : -1)); }); break; }
        case 3: { static const float cc[5] { 1, 3, 6, 11, 19 }; fromHarmonics([i, gauss](int n) { return std::pair<float, float>(0.f, (n == 1 ? .45f : 0) + gauss(((float)n - cc[i]) / (1 + (float)i * .5f)) * .8f); }); break; }
        case 4: { static const std::vector<std::vector<std::pair<int, float>>> set { { { 1, 1.f } }, { { 1, 1.f }, { 5, .4f }, { 7, .2f } }, { { 1, .8f }, { 4, .3f }, { 9, .45f }, { 14, .2f } }, { { 1, .7f }, { 7, .3f }, { 13, .4f }, { 21, .3f } }, { { 1, .6f }, { 11, .3f }, { 19, .35f }, { 31, .3f }, { 37, .2f } } };
            fromHarmonics([i](int n) { for (auto& [k, a] : set[(size_t)i]) if (k == n) return std::pair<float, float>(0.f, a); return std::pair<float, float>(0.f, 0.f); }); break; }
        case 5: { static const float r[5] { 1, 1.45f, 2.1f, 3.05f, 4.4f }; direct([i](float x) { const float p = std::fmod(x * r[i], 1.f); return (2 * p - 1) * (1 - x * .25f); }); break; }
        case 6: { static const float b[5] { 0, .9f, 2, 3.4f, 5.5f }; direct([i](float x) { return std::sin(TAU * x + b[i] * std::sin(TAU * 2 * x)); }); break; }
        case 7: { static const float q[5] { 16, 6, 4, 3, 2 }, m[5] { 1, 2, 3, 5, 7 }; direct([i](float x) { const float s = std::sin(TAU * x) * .7f + std::sin(TAU * x * m[i]) * .5f; return std::round(s * q[i]) / q[i]; }); break; }
        default: { static const float cc[5] { 2, 4, 7, 12, 20 }; fromHarmonics([i, gauss](int n) { return std::pair<float, float>(0.f, (1 / std::sqrt((float)n)) * (.12f + gauss(((float)n - cc[i]) / 2.2f) + .6f * gauss(((float)n - cc[i] * 2.4f) / 3)) * ((n % 3) ? 1 : -1)); }); }
    }
    float peak = 0; for (float v : o) peak = std::max(peak, std::abs(v)); if (peak > 0) for (float& v : o) v /= peak; return o;
}
void wavetable(Ctx& c, Layout& l) {
    l.width = 640; l.colour = argb(0x5fae97); auto* g = new Graph(c, 150, "Position"); g->anywhere = true;
    auto cache = std::make_shared<std::map<int, std::vector<std::vector<float>>>>();
    struct Stack { juce::Image image; int table = -1; float w = 0, h = 0, scale = 0; }; auto stack = std::make_shared<Stack>();
    g->draw = [&c, cache, stack](juce::Graphics& q, float w, float h) {
        const int t = c.index("table"); const float pos = c.get("pos"); constexpr int N = 21; const float W = w * .66f, dx = (w - W - 28) / (N - 1), H = 26, y0 = h - 26, dyy = (h - 54) / (N - 1); const auto col = argb(0x5fae97);
        auto& frames = (*cache)[t]; if (frames.empty()) for (int i = 0; i < 5; i++) frames.push_back(wavetableShape(t, i));
        auto line = [&](juce::Graphics& to, float f, float x0, float yb, juce::Colour colour, float width, bool fill) {
            const int a = std::min(3, (int)(f * 4)); const float k = f * 4 - (float)a; std::vector<juce::Point<float>> p;
            for (int i = 0; i <= 96; i++) { const int j = i % 96; const float v = frames[(size_t)a][(size_t)j] * (1 - k) + frames[(size_t)a + 1][(size_t)j] * k; p.push_back({ x0 + W * (float)i / 96, yb - v * H * .8f }); }
            curve(to, p, colour, fill ? yb : -1e9f, width);
        };
        // the 21 faint frames only change with the table and the size: drawn once, at the display's scale
        const float scale = q.getInternalContext().getPhysicalPixelScaleFactor();
        if (stack->table != t || stack->w != w || stack->h != h || stack->scale != scale) {
            *stack = { juce::Image(juce::Image::ARGB, std::max(1, (int)std::ceil(w * scale)), std::max(1, (int)std::ceil(h * scale)), true), t, w, h, scale };
            juce::Graphics to(stack->image); to.addTransform(juce::AffineTransform::scale(scale));
            for (int i = N - 1; i >= 0; i--) line(to, (float)i / (N - 1), 14 + dx * (float)i, y0 - dyy * (float)i, col.withAlpha(i % 5 == 0 ? .47f : .2f), 1, false);
        }
        q.drawImageTransformed(stack->image, juce::AffineTransform::scale(1 / scale));
        line(q, pos, 14 + dx * pos * (N - 1), y0 - dyy * pos * (N - 1), col, 2.4f, true);
    };
    g->handles = [&c](float w, float h) { const float p = c.get("pos"), W = w * .66f; std::vector<Handle> r; r.push_back({ { 14 + W + (w - W - 28) * p, h - 26 - (h - 54) * p }, argb(0x5fae97), { "pos" }, [&c, w, h, W](float x, float y, Session::Gesture& s) { c.set("pos", ((x - 14 - W) / (w - W - 28) + (h - 26 - y) / (h - 54)) / 2, &s); } }); return r; };
    auto cell = cellOf("Wavetable", g, [&c] { return "Position " + c.fmt("pos"); }); cell->addTool(makeControl(c.s, c.path("table")), 112); l.row(std::move(cell));
    l.row(adsrCell(c, { "a", "d", "s", "r" }, l.colour), filterCell(c));
    l.row(adsrCell(c, { "pA", "pD", "pS", "" }, l.colour, "Positions-Hüllkurve"_u, 74), lfoCell(c, l.colour, 74));
}
// ------------------------------------------------------------ FM
struct Alg { std::vector<std::pair<int, int>> e; std::vector<int> c; };
const std::vector<Alg>& algs() {
    static const std::vector<Alg> a { { { { 2, 1 }, { 4, 3 }, { 6, 5 } }, { 1, 3, 5 } }, { { { 2, 1 }, { 6, 5 }, { 5, 4 }, { 4, 3 } }, { 1, 3 } }, { { { 3, 2 }, { 2, 1 }, { 6, 5 }, { 5, 4 } }, { 1, 4 } }, { { { 6, 5 }, { 5, 4 }, { 4, 3 }, { 3, 2 }, { 2, 1 } }, { 1 } },
        { { { 2, 1 }, { 3, 1 }, { 5, 4 }, { 6, 4 } }, { 1, 4 } }, { { { 2, 1 }, { 3, 1 }, { 4, 1 }, { 5, 1 }, { 6, 1 } }, { 1 } }, { { { 4, 3 }, { 3, 2 }, { 2, 1 }, { 6, 5 } }, { 1, 5 } }, { { { 6, 1 }, { 6, 2 }, { 6, 3 }, { 6, 4 }, { 6, 5 } }, { 1, 2, 3, 4, 5 } },
        { { { 3, 1 }, { 3, 2 }, { 6, 4 }, { 6, 5 } }, { 1, 2, 4, 5 } }, { { { 6, 5 } }, { 1, 2, 3, 4, 5 } }, { {}, { 1, 2, 3, 4, 5, 6 } } };
    return a;
}
struct OpLayout { std::map<int, juce::Point<float>> box; float bw, bh, out; };
/** depth = distance to a carrier, x by subtree */
OpLayout opLayout(const Alg& A, float w, float h) {
    std::map<int, int> depth; std::function<void(int, int)> walk = [&](int i, int d) { depth[i] = std::max(depth[i], d); for (auto& [m, k] : A.e) if (k == i) walk(m, d + 1); }; for (int k : A.c) walk(k, 0);
    std::map<int, float> x; float next = 0;
    std::function<float(int)> place = [&](int i) -> float { if (x.count(i)) return x[i]; std::vector<float> xs; for (auto& [m, k] : A.e) if (k == i && !x.count(m)) xs.push_back(place(m)); if (xs.empty()) return x[i] = next++; return x[i] = (*std::min_element(xs.begin(), xs.end()) + *std::max_element(xs.begin(), xs.end())) / 2; };
    for (int k : A.c) place(k);
    for (auto& [m, unused] : A.e) { std::vector<float> cs; for (auto& [mm, k] : A.e) if (mm == m) cs.push_back(x[k]); if (cs.size() > 1) x[m] = (*std::min_element(cs.begin(), cs.end()) + *std::max_element(cs.begin(), cs.end())) / 2; }
    float lo = 1e9f, hi = -1e9f; int md = 0; for (auto& [i, v] : x) { lo = std::min(lo, v); hi = std::max(hi, v); md = std::max(md, depth[i]); }
    const int rows = std::max(md + 1, 2); const float bw = 34, gap = std::min(46.f, (h - 16) / (float)rows), bh = std::min(28.f, gap - 5), base = h / 2 + (float)rows * gap / 2, step = std::min(58.f, (w - bw - 20) / std::max(1.f, hi - lo));
    OpLayout r { {}, bw, bh, std::min(h - 3, base + 2) }; for (auto& [i, v] : x) r.box[i] = { w / 2 + (v - (lo + hi) / 2) * step, base - gap / 2 - (float)depth[i] * gap }; return r;
}
struct OpKnobs : Part {
    Ctx& c; std::shared_ptr<int> sel; juce::OwnedArray<Knob> k; int built = 0;
    OpKnobs(Ctx& x, std::shared_ptr<int> s) : c(x), sel(std::move(s)) { for (const char* id : { "r", "t", "l", "a", "d", "s", "rl" }) { auto* q = k.add(new Knob(c.s, c.path(id + std::string("1")))); q->colour = juce::Colour(0xff7f8fd0); addAndMakeVisible(q); } built = 1; }
    int heightFor(int) override { return 62; }
    void resized() override { const int w = std::min(72, getWidth() / 7); for (int i = 0; i < k.size(); i++) k[i]->setBounds((getWidth() - w * 7) / 2 + i * w, 4, w, 56); }
    void paint(juce::Graphics& g) override { g.setColour(col::panel2); g.fillRoundedRectangle(getLocalBounds().toFloat(), 5); }
    void refresh() override { if (built != *sel) { built = *sel; const char* ids[] { "r", "t", "l", "a", "d", "s", "rl" }; for (int i = 0; i < 7; i++) k[i]->setPath(c.path(ids[i] + std::to_string(built))); } for (auto* q : k) q->refresh(); }
};
struct OpTabs : Part {
    Ctx& c; std::shared_ptr<int> sel; juce::OwnedArray<juce::TextButton> b;
    OpTabs(Ctx& x, std::shared_ptr<int> s) : c(x), sel(std::move(s)) { for (int i = 1; i <= 6; i++) { auto* q = b.add(new juce::TextButton()); q->setWantsKeyboardFocus(false); q->setTitle("Operator " + juce::String(i)); addAndMakeVisible(q); } }
    int heightFor(int) override { return 24; }
    void resized() override { const int w = getWidth() / 6; for (int i = 0; i < 6; i++) b[i]->setBounds(i * w, 0, w - 3, 24); }
    void refresh() override { for (int i = 0; i < 6; i++) { b[i]->setButtonText(juce::String(i + 1) + "  ×"_u + juce::String(c.get("r" + std::to_string(i + 1)), 2).trimCharactersAtEnd("0").trimCharactersAtEnd(".")); b[i]->setToggleState(*sel == i + 1, juce::dontSendNotification); } }
};
void fm(Ctx& c, Layout& l) {
    l.width = 640; l.colour = argb(0x7f8fd0); auto sel = std::make_shared<int>(1);
    for (int i = 1; i <= 6; i++) for (const char* id : { "r", "t", "l", "a", "d", "s", "rl" }) l.covered.push_back(id + std::to_string(i));
    auto* g = new Graph(c, 136, "Operator-Pegel"); g->setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
    g->draw = [&c, sel](juce::Graphics& q, float w, float h) {
        const auto& A = algs()[(size_t)juce::jlimit(0, 10, c.index("alg"))]; const auto L = opLayout(A, w, h);
        q.setColour(col::ink3); for (auto& [m, k] : A.e) { const auto a = L.box.at(m), b = L.box.at(k); const float y = (a.y + b.y) / 2; juce::Path p; p.startNewSubPath(a); p.lineTo(a.x, y); p.lineTo(b.x, y); p.lineTo(b); q.strokePath(p, juce::PathStrokeType(1.5f)); }
        for (int k : A.c) { const auto b = L.box.at(k); q.drawLine(b.x, b.y, b.x, L.out, 1.5f); }
        if (c.get("fb") > 0) { const auto b = L.box.at(6); q.setColour(col::warn); q.drawRect(b.x + 4, b.y - L.bh / 2 - 4, L.bw / 2 + 2, L.bh / 2 + 4, 1.5f); }
        for (auto& [i, p] : L.box) {
            const auto r = juce::Rectangle<float>(L.bw, L.bh).withCentre(p); const bool car = std::find(A.c.begin(), A.c.end(), i) != A.c.end(); const float lv = c.get("l" + std::to_string(i));
            q.setColour(col::btn); q.fillRoundedRectangle(r, 4); q.setColour((car ? argb(0x7f8fd0) : col::warn).withAlpha(.75f)); q.fillRect(r.withTop(r.getBottom() - r.getHeight() * lv));
            if (i == *sel) { q.setColour(col::ink); q.drawRoundedRectangle(r, 4, 2); } q.setColour(col::ink); q.setFont(font(12, true)); q.drawText(juce::String(i), r, juce::Justification::centred, false);
        }
    };
    // the handle list is rebuilt during a drag, so the drag keeps its own origin
    auto origin = std::make_shared<std::pair<float, float>>(0.f, 0.f);
    g->handles = [&c, origin](float w, float h) {
        const auto& A = algs()[(size_t)juce::jlimit(0, 10, c.index("alg"))]; const auto L = opLayout(A, w, h); std::vector<Handle> r;
        for (auto& [i, p] : L.box) { const auto id = "l" + std::to_string(i); r.push_back({ p, col::warn, { id }, [&c, id, origin, p](float, float y, Session::Gesture& s) { c.set(id, origin->second - (y - p.y) / 90, &s); }, {}, false, true }); }
        return r;
    };
    auto tabs = std::make_unique<OpTabs>(c, sel); auto knobs = std::make_unique<OpKnobs>(c, sel);
    auto* spec = new Graph(c, 136, "Spektrum");
    auto env = adsrCell(c, std::function<Ids()>([sel] { const auto n = std::to_string(*sel); return Ids { "a" + n, "d" + n, "s" + n, "rl" + n }; }), l.colour, "Operator", 92);
    env->titleFn = [&c, sel] { return "Operator " + juce::String(*sel) + ", Pegel " + c.fmt("l" + std::to_string(*sel)); };
    auto* envP = env.get(); auto* tabsP = tabs.get(); auto* knobsP = knobs.get();
    auto choose = [g, envP, tabsP, knobsP] { envP->refresh(); tabsP->refresh(); knobsP->refresh(); g->repaint(); };
    for (int i = 0; i < 6; i++) tabs->b[i]->onClick = [sel, i, choose] { *sel = i + 1; choose(); };
    g->picked = [&c, sel, origin, choose](int h) { const auto& A = algs()[(size_t)juce::jlimit(0, 10, c.index("alg"))]; const auto L = opLayout(A, 100, 100); int k = 0; for (auto& [i, p] : L.box) if (k++ == h) *sel = i; origin->second = c.get("l" + std::to_string(*sel)); choose(); };
    spec->draw = [&c](juce::Graphics& q, float w, float h) {   // short synthesis at note start, DFT over two cycles
        grid(q, w, h, 8, 4); const auto& A = algs()[(size_t)juce::jlimit(0, 10, c.index("alg"))]; constexpr int N = 512; std::array<float, N> out {}; const float ix = c.get("index"), fb = c.get("fb") * .98f;
        float ratio[7], lvl[7], sus[7]; for (int i = 1; i <= 6; i++) { const auto n = std::to_string(i); ratio[i] = c.get("r" + n); lvl[i] = c.get("l" + n); sus[i] = c.get("s" + n); }
        float y6 = 0; for (int n = 0; n < N; n++) { float v[7] {}; for (int i = 6; i >= 1; i--) { float m = 0; for (auto& [a, k] : A.e) if (k == i) m += v[a] * 11 * std::pow(lvl[a], 2.4f) * ix; if (i == 6) m += y6 * fb; v[i] = std::sin(TAU * (float)n / N * 4 * ratio[i] + m) * (.35f + .65f * sus[i]); } y6 = v[6]; for (int k : A.c) out[(size_t)n] += v[k] * lvl[k] * lvl[k]; }
        const int K = juce::jlimit(1, 64, (int)(w / 5)); std::vector<float> amp; float top = .02f;
        for (int k = 1; k <= K; k++) { float a = 0, b = 0; for (int n = 0; n < N; n++) { const float win = .5f - .5f * std::cos(TAU * (float)n / N), t = TAU * (float)(k * 2 * n) / N; a += out[(size_t)n] * win * std::cos(t); b += out[(size_t)n] * win * std::sin(t); } amp.push_back(std::hypot(a, b)); top = std::max(top, amp.back()); }
        const float bw = (w - 8) / (float)K; q.setGradientFill(juce::ColourGradient(argb(0x7f8fd0).withAlpha(.35f), 0, h, argb(0x7f8fd0), 0, 0, false)); for (int i = 0; i < K; i++) { const float d = std::max(0.f, 1 + 20 * std::log10(amp[(size_t)i] / top + 1e-6f) / 54) * (h - 10); q.fillRect(4 + (float)i * bw + 1, h - d, std::max(1.f, bw - 2), d); }
    };
    auto algCell = cellOf("Algorithmus", g); algCell->addTool(makeControl(c.s, c.path("alg")), 64);
    l.row(std::move(algCell), cellOf("Spektrum", spec)); l.row(std::move(tabs)); l.row(std::move(env)); l.row(std::move(knobs));
}
// ------------------------------------------------------------ Acid
void acid(Ctx& c, Layout& l) {
    l.width = 560; l.colour = argb(0xcdbf6a);
    auto level = [&c](float t, float k) { return std::min(1.f, c.norm("fCut") * .62f + c.get("fEnv") * .55f * k * std::exp(-t * 4 / (.12f + c.norm("fD") * 1.3f))); };
    auto* sweep = new Graph(c, 100, "Filterverlauf"); sweep->anywhere = true;
    sweep->draw = [&c, level](juce::Graphics& q, float w, float h) { grid(q, w, h, 8, 4); fn(q, w, col::acc, [&](float x) { return h - 8 - level(x / w, 1 + c.get("acc") * .5f) * (h - 16); }, -1e9f, 1.3f, 2); fn(q, w, argb(0xcdbf6a), [&](float x) { return h - 8 - level(x / w, 1) * (h - 16); }, h, 2, 2); label(q, "mit Akzent", w - 6, 14, col::acc, juce::Justification::right); };
    sweep->handles = [&c, level](float w, float h) { const float x = 8 + c.norm("fD") * (w - 60); std::vector<Handle> r; r.push_back({ { x, h - 8 - level(x / w, 1) * (h - 16) }, argb(0xcdbf6a), { "fD", "fEnv" }, [&c, w, h](float mx, float my, Session::Gesture& s) { c.setN("fD", (mx - 8) / (w - 60), &s); c.set("fEnv", ((h - 8 - my) / (h - 16) - c.norm("fCut") * .62f) / .55f / std::exp(-mx / w * 4 / (.12f + c.norm("fD") * 1.3f)), &s); } }); return r; };
    auto* osc = new Graph(c, 56, "Welle");
    osc->draw = [&c](juce::Graphics& q, float w, float h) { grid(q, w, h, 4, 2); const float d = 1 + c.get("drive") * 6, sub = c.get("sub"); const int wv = c.on("wave") ? 3 : 2; fn(q, w, argb(0xcdbf6a), [&](float x) { const float u = x / w; return h / 2 - std::tanh((waveShape(wv, u * 3) + sub * waveShape(3, u * 1.5f)) * .7f * d) / std::tanh(d) * (h / 2 - 6); }, h / 2, 1.6f, 1); };
    l.row(cellOf("Filterverlauf", sweep, [&c] { return "Decay " + c.fmt("fD") + "  Tiefe " + c.fmt("fEnv"); }), filterCell(c, 100, 1));
    auto cell = cellOf("Welle nach Drive", osc); cell->addTool(makeControl(c.s, c.path("wave")), 100); l.row(std::move(cell));
}
// ------------------------------------------------------------ Sub Bass
void subbass(Ctx& c, Layout& l) {
    l.width = 560; l.colour = argb(0xe8705f); auto* g = new Graph(c, 118, "Punch"); g->anywhere = true;
    auto pitchY = [&c](float x, float w, float h) { return h - 6 - c.get("punch") / 48 * std::exp(-(x / w * .3f) * 3 / c.get("pDec")) * (h - 14); };
    g->draw = [&c, pitchY](juce::Graphics& q, float w, float h) {
        grid(q, w, h, 8, 4); const float T = .3f, drv = c.get("drive"), d = 1 + drv * drv * 18, pd = c.get("pDec"), pu = c.get("punch"), dec = c.get("d"), sus = c.get("s"), a = std::max(c.get("a"), .001f), oct = c.get("oct"); const int sh = c.index("shape");
        auto harm = [sh](int n) -> float { switch (sh) { case 0: return n == 1 ? 1.f : 0; case 1: return (n & 1) ? (n % 4 == 1 ? 1 : -1) / (float)(n * n) : 0; case 2: return (n & 1) && n < 14 ? std::pow((float)n, -1.35f) : 0; default: return n < 9 ? std::pow((float)n, -2.f) : 0; } };
        float hv[14]; for (int n = 1; n < 14; n++) hv[n] = harm(n);
        std::vector<juce::Point<float>> p; float ph = 0; const float dt = T / (w * 2);
        for (int i = 0; i < (int)(w * 2); i++) { const float t = (float)i * dt; ph += 48 * std::pow(2.f, pu / 12 * std::exp(-t * 3 / pd)) * dt; const float e = (sus + (1 - sus) * std::exp(-t * 4 / dec)) * std::min(1.f, t / a); float s = 0; for (int n = 1; n < 14; n++) if (hv[n] != 0) s += hv[n] * std::sin(TAU * (float)n * ph); p.push_back({ (float)i / 2, h / 2 - std::tanh((s + oct * .5f * std::sin(2 * TAU * ph)) * e * d) / std::tanh(d) * (h / 2 - 8) }); }
        curve(q, p, argb(0xe8705f), h / 2);
        fn(q, w, col::warn, [&](float x) { return pitchY(x, w, h); }, -1e9f, 1.4f, 2); label(q, "Tonhöhe"_u, w - 6, h - 9, col::warn, juce::Justification::right);
    };
    g->handles = [&c, pitchY](float w, float h) { const float x = 10 + c.norm("pDec") * w * .5f; std::vector<Handle> r; r.push_back({ { x, pitchY(x, w, h) }, col::warn, { "punch", "pDec" }, [&c, w, h](float mx, float my, Session::Gesture& s) { c.setN("pDec", (mx - 10) / (w * .5f), &s); c.set("punch", (h - 6 - my) / (h - 14) * 48 / std::exp(-(mx / w * .3f) * 3 / c.get("pDec")), &s); } }); return r; };
    auto cell = cellOf("Erste 300 ms", g, [&c] { return "Punch " + c.fmt("punch") + " in " + c.fmt("pDec"); }); cell->addTool(makeControl(c.s, c.path("shape")), 130);
    l.row(std::move(cell)); l.row(adsrCell(c, { "a", "d", "s", "r" }, l.colour));
}
// ------------------------------------------------------------ Pluck
void pluck(Ctx& c, Layout& l) {
    l.width = 540; l.colour = argb(0x8fb573); auto* g = new Graph(c, 112, "Anschlagpunkt"); g->anywhere = true;
    g->draw = [&c](juce::Graphics& q, float w, float h) {
        const float x0 = 14, W = w - 28, m = h / 2 + 2, b = c.get("body"), sz = c.get("size"), pk = c.get("pick"); const auto col = argb(0x8fb573);
        const float R = h * .42f * std::min(1.3f, .6f + sz * .3f) * (.4f + b * .6f); q.setColour(col.withAlpha(.09f)); q.fillEllipse(x0, m - R, W * .4f, 2 * R); q.fillEllipse(x0 + W * .37f, m - R * .7f, W * .26f, 1.4f * R);
        q.setColour(col::ink3); q.fillRect(x0 - 4, m - 18, 4.f, 36.f); q.fillRect(x0 + W, m - 18, 4.f, 36.f); const float A = h * .34f, amps[] { .62f, .3f, 1.f }, alpha[] { .19f, .33f, 1.f };
        for (int i = 0; i < 3; i++) { std::vector<juce::Point<float>> p; for (float x = 0; x <= W; x += 3) { const float f = x / W; float y = 0; for (int n = 1; n < 14; n++) y += std::sin((float)n * PI * pk) / (float)(n * n) * std::sin((float)n * PI * f) * (i == 2 ? 1.f : std::cos((float)n * (float)(2 - i) * 1.1f)); p.push_back({ x0 + x, m - y / (pk * (1 - pk) * PI * PI / 2) * A * amps[i] }); } curve(q, p, col.withAlpha(alpha[i]), -1e9f, i == 2 ? 2.2f : 1.2f); }
        label(q, "Steg", x0, h - 6, col::ink3); label(q, "Sattel", x0 + W, h - 6, col::ink3, juce::Justification::right);
    };
    g->handles = [&c](float w, float h) { std::vector<Handle> r; r.push_back({ { 14 + c.get("pick") * (w - 28), h / 2 + 2 - h * .34f }, argb(0x8fb573), { "pick" }, [&c, w](float x, float, Session::Gesture& s) { c.set("pick", (x - 14) / (w - 28), &s); }, {}, true }); return r; };
    auto* d = new Graph(c, 96, "Ausklang"); d->anywhere = true;
    d->draw = [&c](juce::Graphics& q, float w, float h) { grid(q, w, h, 8, 4); const auto col = argb(0x8fb573); for (int n = 9; n >= 1; n--) { const float T = c.get("decay") / (1 + c.get("damp") * (float)(n * n) * .22f), a = std::pow((float)n, -2 + c.get("bright") * 1.6f); fn(q, w, n == 1 ? col : col.withAlpha(.33f), [&](float x) { return h - 5 - (h - 12) * a * std::exp(-x / w * 18 / T); }, n == 1 ? h : -1e9f, n == 1 ? 2.f : 1.f, 4); } label(q, "6 s", w - 5, 14, col::ink3, juce::Justification::right); };
    d->handles = [&c](float w, float h) { std::vector<Handle> r; r.push_back({ { 8 + c.norm("decay") * (w - 16), h - 8 - c.norm("bright") * (h - 16) }, argb(0x8fb573), { "decay", "bright" }, [&c, w, h](float x, float y, Session::Gesture& s) { c.setN("decay", (x - 8) / (w - 16), &s); c.set("bright", (h - 8 - y) / (h - 16), &s); } }); return r; };
    l.row(cellOf("Saite", g, [&c] { return "Anschlagpunkt " + c.fmt("pick"); })); l.row(cellOf("Obertöne im Ausklang"_u, d, [&c] { return c.fmt("decay"); }));
}
// ------------------------------------------------------------ Tasten
/** partial k of piano model m at MIDI key: ratio, amplitude, T60; false = none */
bool partial(int m, int k, int key, float& ratio, float& amp, float& t60) {
    const float o = (float)(key - 60) / 12, T = 7 * std::pow(2.f, -o * .75f), B = 2.6e-4f * std::pow(2.f, o * 1.1f) * (m == 1 ? 2.f : 1.f), fk = (float)k, inh = fk * std::sqrt(1 + B * fk * fk);
    switch (m) {
        case 0: ratio = inh; amp = std::pow(fk, -1.05f - .3f * std::max(0.f, o)) * (.12f + std::abs(std::sin(PI * fk / 7.6f))); t60 = T * .75f / (1 + .16f * fk); return true;
        case 1: ratio = inh; amp = std::pow(fk, -.92f - .25f * std::max(0.f, o)) * (.15f + std::abs(std::sin(PI * fk / 6.3f))) * (k % 3 == 2 ? 1.25f : 1.f); t60 = T * .5f / (1 + .15f * fk); return true;
        case 2: ratio = inh; amp = std::pow(fk, -2.3f) * (k == 1 ? 1.f : 1.2f); t60 = T * .5f / (1 + .3f * fk); return true;
        case 3: { static const float t[6][3] { { 1, 1, .8f }, { 2, .3f, .4f }, { 3, .1f, .25f }, { 4, .06f, .18f }, { 6.27f, .2f, 0 }, { 17.55f, .1f, 0 } }; if (k > 6) return false; ratio = t[k - 1][0]; amp = t[k - 1][1]; t60 = k == 5 ? .5f : k == 6 ? .12f : T * t[k - 1][2]; return true; }
        case 4: if (k > 14) return false; ratio = fk * (1 + 2e-5f * fk * fk); amp = std::pow(fk, -1.15f) * ((k & 1) ? 1.f : .6f); t60 = T * .38f / (1 + .12f * fk); return true;
        case 5: ratio = inh; amp = std::pow(fk, -.62f) * std::abs(std::sin(PI * fk * .09f)) * (.4f + std::abs(std::cos(PI * fk * .21f))); t60 = T * .32f / (1 + .09f * fk); return true;
        default: ratio = fk * (1 + 4e-5f * fk * fk); amp = std::pow(fk, -.55f) * std::abs(std::sin(PI * fk * .13f)); t60 = T * .42f / (1 + .07f * fk); return true;
    }
}
void keysView(Ctx& c, Layout& l) {
    l.width = 560; l.colour = argb(0xd9c3a5);
    l.row(std::make_unique<Chips>(c, "model"));
    auto* g = new Graph(c, 128, "Ausklang und Helligkeit"); g->anywhere = true;
    g->draw = [&c](juce::Graphics& q, float w, float h) {
        grid(q, w, h, 8, 4); const int m = c.index("model"); const float tn = c.get("tone"), dc = c.get("decay"), cut = 500 * std::pow(2.f, tn * 5.2f); const auto col = argb(0xd9c3a5);
        for (int k = 20; k >= 1; k--) { float r, a0, t60; if (!partial(m, k, 48, r, a0, t60)) continue; const float x = 130 * r / cut, a = std::min(1.f, std::sqrt(a0)) / (1 + x * x), y0 = h - 8 - (float)(k - 1) * (h - 72) / 20, x0 = 10 + (float)(k - 1) * 3.2f, W = w - 80;
            juce::Path p; p.startNewSubPath(x0, y0); std::vector<juce::Point<float>> line; for (int i = 0; i <= 60; i++) { const float t = (float)i / 60 * 5; const juce::Point<float> pt { x0 + (float)i / 60 * W, y0 - 62 * a * std::exp(-t * 4 / (t60 * dc)) }; p.lineTo(pt); line.push_back(pt); } p.lineTo(x0 + W, y0); p.closeSubPath(); q.setColour(col::well); q.fillPath(p); curve(q, line, k == 1 ? col : col.withAlpha(k < 6 ? .67f : .4f), -1e9f, k == 1 ? 2.f : 1.2f); }
    };
    g->handles = [&c](float w, float h) { std::vector<Handle> r; r.push_back({ { 8 + c.norm("decay") * (w - 16), h - 8 - c.norm("tone") * (h - 16) }, argb(0xd9c3a5), { "decay", "tone" }, [&c, w, h](float x, float y, Session::Gesture& s) { c.setN("decay", (x - 8) / (w - 16), &s); c.setN("tone", (h - 8 - y) / (h - 16), &s); } }); return r; };
    l.row(cellOf("Teiltöne"_u, g, [&c] { return "Ausklang " + c.fmt("decay") + "  Helligkeit " + c.fmt("tone"); }));
}
// ------------------------------------------------------------ Orgel
void organ(Ctx& c, Layout& l) {
    l.width = 540; l.colour = argb(0xcf7fae);
    static const char* FEET[] { "16", "5⅓", "8", "4", "2⅔", "2", "1⅗", "1⅓", "1" }; static const int HARM[] { 1, 3, 2, 4, 6, 8, 10, 12, 16 }; static const uint32_t COL[] { 0x8a5a44, 0x8a5a44, 0xefe9e4, 0xefe9e4, 0x4d464f, 0xefe9e4, 0x4d464f, 0x4d464f, 0xefe9e4 };
    const float top = 18; for (int i = 1; i <= 9; i++) l.covered.push_back("db" + std::to_string(i));
    auto* g = new Graph(c, 168, "Zugriegel"); g->setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
    auto column = [g](float x) { return juce::jlimit(0, 8, (int)(x / std::max(1.f, (float)g->getWidth()) * 9)); };
    g->draw = [&c, top](juce::Graphics& q, float w, float h) {
        const float cw = w / 9, u = (h - top - 40) / 8;
        for (int i = 0; i < 9; i++) { const float v = c.get("db" + std::to_string(i + 1)), x = cw * (float)i + cw / 2, bw = std::min(30.f, cw - 6), y = top + u * v; label(q, juce::String::fromUTF8(FEET[i]) + "′"_u, x, 13, col::ink2, juce::Justification::horizontallyCentred, 12); q.setColour(juce::Colour(0xff0a090a)); q.fillRect(x - 4, top, 8.f, h - top - 6); q.setColour(juce::Colour(0xffc9bfb8)); q.fillRect(x - 5, top, 10.f, y - top + 2); q.setColour(juce::Colour(0xff6b6266)); for (int k = 1; k <= (int)v; k++) q.fillRect(x - 5, top + u * ((float)k - .5f), 10.f, 1.f);
            const auto k = argb(COL[i]); q.setGradientFill(juce::ColourGradient(k, x, y, k.withAlpha(.73f), x, y + 30, false)); q.fillRoundedRectangle(x - bw / 2, y, bw, 30, 4); q.setColour(k.getBrightness() > .6f ? col::well : col::ink); q.setFont(font(12, true)); q.drawText(juce::String((int)v), juce::Rectangle<float>(x - bw / 2, y, bw, 30), juce::Justification::centred, false); }
    };
    auto setAt = [&c, g, column, top](juce::Point<float> p, Session::Gesture& s) { c.set("db" + std::to_string(column(p.x) + 1), std::round((p.y - top - 15) / (((float)g->getHeight() - top - 40) / 8)), &s); };
    g->paintDrag = setAt;
    g->wheel = [&c, column](int, int dir, juce::Point<float> p, Session::Gesture& s) { const auto id = "db" + std::to_string(column(p.x) + 1); c.set(id, c.val(id) - (float)dir, &s); };
    g->menu = [&c, column](Menu& m, int, juce::Point<float> p) { m.m = handleMenu(c, { "db" + std::to_string(column(p.x) + 1) }); };
    auto* wv = new Graph(c, 72, "Wellenform");
    wv->draw = [&c](juce::Graphics& q, float w, float h) { grid(q, w, h, 4, 2); float b[9]; for (int i = 0; i < 9; i++) { const float x = c.get("db" + std::to_string(i + 1)); b[i] = x > 0 ? std::pow(10.f, (x - 8) * 3 / 20) : 0; } std::vector<float> y; float m = .01f; for (int x = 0; x <= (int)w; x++) { float s = 0; for (int i = 0; i < 9; i++) if (b[i] > 0) s += b[i] * std::sin(TAU * (float)HARM[i] * (float)x / w * 2); y.push_back(s); m = std::max(m, std::abs(s)); } std::vector<juce::Point<float>> p; for (size_t x = 0; x < y.size(); x++) p.push_back({ (float)x, h / 2 - y[x] / m * (h / 2 - 6) }); curve(q, p, argb(0xcf7fae), h / 2, 1.6f); };
    l.row(cellOf("Zugriegel", g, [&c] { juce::String t; for (int i = 1; i <= 9; i++) { t << (int)c.get("db" + std::to_string(i)); if (i == 2 || i == 6) t << " "; } return t; }));
    auto rotor = std::make_unique<Strip>(c); rotor->control("les"); auto cell = std::make_unique<Cell>("Rotor", rotor.release(), 48); cell->info = [&c] { const int v = c.index("les"); return juce::String(v == 2 ? "6,7 Hz" : v ? "0,8 Hz" : "steht"); };
    l.row(cellOf("Wellenform", wv), std::move(cell));
}
// ------------------------------------------------------------ Drum Synth
void drumsynth(Ctx& c, Layout& l) {
    l.width = 600; l.colour = argb(0xcf7fae);
    auto chips = std::make_unique<Chips>(c, "model");
    // one undo step: the model and its settings together
    chips->picked = [&c](int i) {
        const int mi = c.def->index("model"); std::vector<float> v;
        for (auto& p : c.def->presets) { int m = 0; for (auto& [k, x] : p.params) if (k == mi) m = (int)x; if (m != i) continue; v = c.def->defaults(); for (auto& [k, x] : p.params) v[(size_t)k] = x; break; }
        if (v.empty()) c.set("model", (float)i); else { v[(size_t)mi] = (float)i; c.apply("Modell", [&](tk::Project&, tk::PChannel* ch, tk::PFx*) { ch->params = v; }); }
        c.audition(60, .85f);
    };
    l.row(std::move(chips)); l.covered.push_back("model");
    auto span = [&c] { return juce::jlimit(.12f, 2.5f, std::max({ c.get("body") > 0 ? c.get("dec") : 0.f, c.get("noise") > 0 ? c.get("nDec") : 0.f, c.get("metal") > 0 ? c.get("dec") : 0.f }) * 1.05f); };
    auto* pre = new Graph(c, 120, "Vorschau"); pre->setTooltip("Klicken zum Anhören"_u); pre->press = [&c](juce::Point<float>) { c.audition(60, .85f); };
    pre->draw = [&c, span](juce::Graphics& q, float w, float h) {
        grid(q, w, h, 8, 4); const float T = span(), m = h / 2; auto e = [](float d, float t) { return std::exp(-4 * t / d); }; const int mod = c.index("model"); const float noise = c.get("noise"), metal = c.get("metal"), body = c.get("body"), dec = c.get("dec"), nDec = c.get("nDec"), burst = c.get("burst") / 1000, f = c.get("freq"), k = c.get("pDec") / 3, amt = std::pow(2.f, c.get("pEnv") / 12) - 1;
        const float nA = noise * .9f + metal * .7f;
        if (nA > 0) { juce::Path p; std::vector<float> env; for (int x = 0; x <= (int)w; x++) { const float t = (float)x / w * T; float en = noise * (mod == 2 ? (t < burst * 3 ? std::exp(-std::fmod(t, burst) / burst * 3) : e(nDec, t - burst * 3)) : e(nDec, t)) + metal * .8f * e(dec, t); const float r = std::fmod(std::abs(std::sin((float)x * 127.1f) * 43758.5f), 1.f) * .5f + .5f; env.push_back(std::min(1.f, en) * r * (m - 8)); } p.startNewSubPath(0, m - env[0]); for (size_t x = 1; x < env.size(); x++) p.lineTo((float)x, m - env[x]); for (int x = (int)env.size() - 1; x >= 0; x--) p.lineTo((float)x, m + env[(size_t)x]); p.closeSubPath(); q.setColour(col::warn.withAlpha(.4f)); q.fillPath(p); }
        if (body > 0) fn(q, w, argb(0xcf7fae), [&](float x) { const float t = x / w * T, ph = f * t + f * amt * k * (1 - std::exp(-t / k)); return m - std::sin(TAU * ph) * body * e(dec, t) * (m - 8); }, -1e9f, 1.5f, .5f);
        if (body > 0) label(q, "Körper"_u, 8, 15, argb(0xcf7fae)); if (nA > 0) label(q, "Rauschen, Metall", w - 8, 15, col::warn, juce::Justification::right);
    };
    l.row(cellOf("Vorschau", pre, [&c] { return c.fmt("freq"); }));
    auto* pitch = new Graph(c, 90, "Pitch-Verlauf"); pitch->anywhere = true;
    auto py = [&c](float x, float w, float h) { return h - 8 - c.get("pEnv") / 60 * (h - 18) * std::exp(-x / w * 1.2f / c.get("pDec")); };
    pitch->draw = [py](juce::Graphics& q, float w, float h) { grid(q, w, h, 8, 4); fn(q, w, argb(0xcf7fae), [&](float x) { return py(x, w, h); }, h, 1.8f, 2); };
    pitch->handles = [&c, py](float w, float h) { const float x = 10 + c.norm("pDec") * w * .6f; std::vector<Handle> r; r.push_back({ { x, py(x, w, h) }, argb(0xcf7fae), { "pDec", "pEnv" }, [&c, w, h](float mx, float my, Session::Gesture& s) { c.setN("pDec", (mx - 10) / (w * .6f), &s); c.set("pEnv", (h - 8 - my) / (h - 18) * 60 / std::exp(-mx / w * 1.2f / c.get("pDec")), &s); } }); return r; };
    auto* decs = new Graph(c, 90, "Pegel und Decay");
    decs->draw = [&c](juce::Graphics& q, float w, float h) { grid(q, w, h, 8, 4); const char* id[] { "dec", "nDec" }; const char* a[] { "body", "noise" }; const juce::Colour k[] { argb(0xcf7fae), col::warn }; for (int i = 0; i < 2; i++) fn(q, w, k[i], [&](float x) { return h - 6 - (h - 14) * c.get(a[i]) * std::exp(-8 * x / w / c.get(id[i])); }, h, 1.8f, 2); };
    decs->handles = [&c](float w, float h) { std::vector<Handle> r; const char* id[] { "dec", "nDec" }; const char* a[] { "body", "noise" }; const juce::Colour k[] { argb(0xcf7fae), col::warn }; for (int i = 0; i < 2; i++) { const std::string d = id[i], l = a[i]; r.push_back({ { 8 + c.norm(d) * (w - 16), h - 8 - c.get(l) * (h - 18) }, k[i], { d, l }, [&c, d, l, w, h](float x, float y, Session::Gesture& s) { c.setN(d, (x - 8) / (w - 16), &s); c.set(l, (h - 8 - y) / (h - 18), &s); } }); } return r; };
    l.row(cellOf("Pitch-Verlauf", pitch, [&c] { return c.fmt("pEnv") + " in " + c.fmt("pDec"); }), cellOf("Pegel und Decay", decs));
}
} // namespace

void instrumentView(Ctx& c, Layout& l) {
    static const std::map<std::string, void (*)(Ctx&, Layout&)> views { { "triosc", triosc }, { "supersaw", supersaw }, { "wavetable", wavetable }, { "fm", fm }, { "acid", acid }, { "subbass", subbass }, { "pluck", pluck }, { "keys", keysView }, { "organ", organ }, { "drumsynth", drumsynth } };
    if (const auto i = views.find(c.type); i != views.end()) i->second(c, l);
}
} // namespace ui::plug
