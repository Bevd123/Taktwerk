// Sampler, drum pads, slicer and granular, after js/audio/instruments/{sampler,drumpad,slicer,granular}.js.
#include "SamplerViews.h"
#include "../views/SampleEditor.h"

namespace ui::plug {
namespace {
juce::Colour argb(uint32_t c) { return juce::Colour(0xff000000u | c); }
const Builtin* builtin(const std::string& id) { for (auto& b : builtins()) if (b.id == id) return &b; return nullptr; }
/** loop length in quarter notes: known for built-ins, else the power of two that lands nearest to 80..170 BPM */
int beatsOf(const std::string& id, const tk::Sample* x) {
    if (auto* b = builtin(id); b && b->bars > 0) return b->bars * 4; if (!x || x->seconds() <= 0) return 4;
    int best = 4; double bd = 9; for (int q : { 1, 2, 4, 8, 16, 32, 64 }) { const double d = std::abs(std::log2(q * 60 / x->seconds() / 118)); if (d < bd) { bd = d; best = q; } } return best;
}
std::vector<double> evenSlices(int n) { std::vector<double> r; for (int i = 0; i < n; i++) r.push_back((double)i / n); return r; }
juce::String sampleInfo(Ctx& c, const std::string& id, double part) { const auto x = c.s.p().sample(id); return x ? juce::String(x->seconds() * part, 2) + " s, " + (x->ch[1].empty() ? "Mono" : "Stereo") : juce::String(); }

std::unique_ptr<Cell> sampleCell(Ctx& c, Graph* g, const char* what) {
    struct Holder final : DropZone { std::unique_ptr<Graph> graph; using DropZone::DropZone; };
    auto* h = new Holder(c); h->graph.reset(g); h->addAndMakeVisible(g); h->dropped = [&c](std::string id) { loadSample(c, id); };
    auto cell = std::make_unique<Cell>("", h, g->height);
    cell->setTitleControl(std::make_unique<Pick>([&c] { return sampleName(c, utf8(c.text("sample"))); }, [&c](Menu& m) { sampleMenu(m, c, utf8(c.text("sample")), [&c](std::string id) { loadSample(c, id); }); }), 190);
    // only offered when the window manager can show the editor
    if (openSampleEditorHook) cell->addTool(std::make_unique<Btn>("wave", "Bearbeiten", "Im Sample-Editor öffnen"_u, [&c] { if (const auto id = utf8(c.text("sample")); !id.empty()) openSampleEditorHook(c.s, id, 0); }), 112);
    cell->content()->setTitle(what); return cell;
}

// ------------------------------------------------------------ Sampler
void sampler(Ctx& c, Layout& l) {
    l.width = 600; l.colour = col::cool; constexpr float P0 = 8;
    auto* g = new Graph(c, 132, "Sample-Bereich"); g->reach = 12; g->setMouseCursor(juce::MouseCursor::PointingHandCursor); g->setTooltip("Klick: Sample anhören. Marken ziehen: Bereich ändern. Audiodatei oder Sample hierher ziehen."_u);
    auto X = [](float f, float w) { return P0 + f * (w - 2 * P0); };
    g->draw = [&c, X](juce::Graphics& q, float w, float h) {
        const auto id = utf8(c.text("sample")); const float a = c.get("start"), b = c.get("end"); const bool rev = c.on("rev"); grid(q, w, h, 8, 2);
        const juce::Rectangle<float> area(P0, 18, w - 2 * P0, h - 24);
        if (!sampleWave(q, c, id, area, juce::Colour(0x33ffffff), rev)) label(q, "Sample oder Audiodatei hierher ziehen", w / 2, h / 2 - 8, col::ink2, juce::Justification::horizontallyCentred, 12);
        { juce::Graphics::ScopedSaveState ss(q); q.reduceClipRegion(juce::Rectangle<float>(X(a, w), 0, std::max(1.f, X(b, w) - X(a, w)), h).getSmallestIntegerContainer()); if (c.on("loop")) { const float x = X(std::max(a, c.get("lStart")), w); q.setColour(col::warn.withAlpha(.13f)); q.fillRect(x, 18.f, w - x, h - 18); } sampleWave(q, c, id, area, col::cool, rev); }
    };
    g->handles = [&c, X](float w, float h) {
        std::vector<Handle> r; auto mark = [&](const std::string& pid, juce::Colour k) { r.push_back({ { X(c.get(pid), w), pid == "lStart" ? h - 9 : 9.f }, k, { pid }, [&c, pid, w](float x, float, Session::Gesture& s) { float f = (x - P0) / (w - 2 * P0); if (pid == "start") f = std::min(f, c.val("end") - .005f); if (pid == "end") f = std::max(f, c.val("start") + .005f); if (pid == "lStart") f = juce::jlimit(c.val("start"), std::max(c.val("start"), c.val("end") - .005f), f); c.set(pid, f, &s); }, {}, true, true }); };
        mark("start", col::cool); mark("end", col::cool); if (c.on("loop")) mark("lStart", col::warn); return r;
    };
    auto base = g->draw; g->draw = [&c, X, base](juce::Graphics& q, float w, float h) {
        base(q, w, h);
        const std::pair<const char*, const char*> marks[] { { "start", "Start" }, { "end", "Ende" }, { "lStart", "Loop" } };
        for (auto& [pid, text] : marks) { if (juce::String(pid) == "lStart" && !c.on("loop")) continue; const float x = std::floor(X(c.get(pid), w)); const bool loop = juce::String(pid) == "lStart", flip = juce::String(pid) == "end" || (juce::String(pid) != "start" && x > w - 50); const auto k = loop ? col::warn : col::cool; q.setColour(k); q.fillRect(x, 0.f, 1.5f, h); const float tw = juce::GlyphArrangement::getStringWidth(cond(12), text) + 8; const juce::Rectangle<float> flag(flip ? x - tw : x, loop ? h - 16 : 0, tw, 16); q.fillRect(flag); q.setColour(col::well); q.setFont(cond(12)); q.drawText(text, flag, juce::Justification::centred, false); }
    };
    g->press = [&c](juce::Point<float>) { c.audition(60); };
    auto cell = sampleCell(c, g, "Wellenform"); cell->info = [&c] { return sampleInfo(c, utf8(c.text("sample")), c.get("end") - c.get("start")); };
    l.row(std::move(cell)); l.row(adsrCell(c, { "a", "d", "s", "r" }, l.colour), filterCell(c));
}

// ------------------------------------------------------------ Granular
void granular(Ctx& c, Layout& l) {
    l.width = 600; l.colour = argb(0xa883c9); auto* g = new Graph(c, 140, "Position und Streuung"); g->setTooltip("Position und Streuung ziehen"_u);
    g->draw = [&c](juce::Graphics& q, float w, float h) {
        grid(q, w, h, 8, 2); if (!sampleWave(q, c, utf8(c.text("sample")), { 8, 6, w - 16, h - 12 }, juce::Colour(0x2effffff))) label(q, "Sample oder Audiodatei hierher ziehen", w / 2, h / 2, col::ink2, juce::Justification::horizontallyCentred, 12);
        const float W = w - 16, a = c.get("pos"), s = c.get("spray"), x0 = 8 + std::max(0.f, a - s / 2) * W, x1 = 8 + std::min(1.f, a + s / 2) * W; q.setColour(argb(0xa883c9).withAlpha(.13f)); q.fillRect(x0, 0.f, x1 - x0, h);
        // a representative cloud: the same spread, density and variation as the voices, from a fixed seed
        juce::Random rnd(7); const float len = juce::jlimit(3.f, 60.f, c.get("size") / 14), spread = c.get("spread"), rev = c.get("revP"), shim = c.get("shim"), scan = c.get("scan");
        for (int i = 0; i < std::min(90, (int)std::lround(c.get("dens")) * 14); i++) {
            const float t = rnd.nextFloat(), p = juce::jlimit(0.f, 1.f, a + (rnd.nextFloat() - .5f) * s + t * scan * .25f), pan = (rnd.nextFloat() * 2 - 1) * spread, amp = .4f + .6f * rnd.nextFloat(); const bool back = rnd.nextFloat() < rev, high = rnd.nextFloat() < shim * .5f;
            q.setColour((back ? col::warn : argb(0xa883c9)).withAlpha(.15f + amp * .5f)); q.fillEllipse(8 + p * W - len / 2, h / 2 + pan * (h / 2 - 12) - (high ? 4.1f : 2.6f), len, high ? 8.2f : 5.2f);
        }
    };
    g->handles = [&c](float w, float h) {
        const float W = w - 16, a = c.get("pos"); std::vector<Handle> r;
        r.push_back({ { 8 + a * W, h / 2 }, argb(0xa883c9), { "pos" }, [&c, W](float x, float, Session::Gesture& s) { c.set("pos", (x - 8) / W, &s); } });
        r.push_back({ { 8 + std::min(1.f, a + c.get("spray") / 2) * W, h - 10 }, col::warn, { "spray" }, [&c, W](float x, float, Session::Gesture& s) { c.set("spray", ((x - 8) / W - c.val("pos")) * 2, &s); } });
        return r;
    };
    auto cell = sampleCell(c, g, "Wolke"); cell->info = [&c] { return "Körner "_u + c.fmt("size"); };
    l.row(std::move(cell)); l.row(adsrCell(c, { "a", "d", "s", "r" }, l.colour), filterCell(c));
}

// ------------------------------------------------------------ Slicer
void slicer(Ctx& c, Layout& l) {
    l.width = 640; l.colour = argb(0x8fb573); constexpr float P0 = 6; auto sel = std::make_shared<int>(0);
    auto* g = new Graph(c, 150, "Scheibe verschieben"); g->reach = 6; g->setTooltip("Klick spielt, Linie ziehen verschiebt, Doppelklick setzt eine Scheibe, Rechtsklick öffnet das Menü"_u);
    auto X = [](double f, float w) { return P0 + (float)f * (w - 2 * P0); };
    auto fraction = [g](juce::Point<float> p) { return juce::jlimit(0.0, 1.0, (double)(p.x - P0) / std::max(1.f, (float)g->getWidth() - 2 * P0)); };
    auto at = [&c](double f) { const auto s = slices(c); int k = 0; for (int i = 0; i < (int)s.size(); i++) if (s[(size_t)i] <= f) k = i; return k; };
    g->draw = [&c, sel, X, g](juce::Graphics& q, float w, float h) {
        const auto s = slices(c); grid(q, w, h, 16, 2); *sel = juce::jlimit(0, (int)s.size() - 1, *sel);
        const double end = *sel + 1 < (int)s.size() ? s[(size_t)*sel + 1] : 1.0; q.setColour(argb(0x8fb573).withAlpha(.15f)); q.fillRect(X(s[(size_t)*sel], w), 18.f, X(end, w) - X(s[(size_t)*sel], w), h);
        if (!sampleWave(q, c, utf8(c.text("sample")), { P0, 20, w - 2 * P0, h - 24 }, argb(0x8fb573))) label(q, "Loop oder Audiodatei hierher ziehen", w / 2, h / 2, col::ink2, juce::Justification::horizontallyCentred, 12);
        float lx = -99; for (int i = 0; i < (int)s.size(); i++) { const float x = std::floor(X(s[(size_t)i], w)); const bool on = i == *sel, hot = i > 0 && i - 1 == g->hot; q.setColour(on || hot ? col::ink : juce::Colour(0x66ffffff)); q.fillRect(x, 0.f, hot ? 2.f : 1.f, h); if (x - lx > 21) { lx = x; label(q, juce::String(i + 1), x + 3, 13, on ? col::ink : col::ink3); } }
    };
    g->handles = [&c, X](float w, float h) {
        const auto s = slices(c); std::vector<Handle> r;
        for (size_t i = 1; i < s.size(); i++) r.push_back({ { X(s[i], w), h / 2 }, col::ink, {}, [&c, i, w](float x, float, Session::Gesture& q) { auto v = slices(c); if (i >= v.size()) return; const double lo = v[i - 1] + .002, hi = (i + 1 < v.size() ? v[i + 1] : 1.0) - .002; v[i] = std::max(lo, std::min(hi, (double)(x - P0) / (w - 2 * P0))); setSlices(c, "Scheibe verschieben", v, &q); c.s.hint("Scheibe " + juce::String((int)i + 1) + ": " + juce::String(v[i] * 100, 1) + " %"); }, {}, true, true });
        return r;
    };
    auto play = [&c, sel, g] { c.audition((float)(60 + *sel)); g->repaint(); };
    auto remove = [&c, sel](int i) { auto v = slices(c); if (i <= 0 || i >= (int)v.size()) return; v.erase(v.begin() + i); *sel = i - 1; setSlices(c, "Scheibe löschen"_u, v); };
    auto add = [&c, sel, at](double f) { auto v = slices(c); if (v.size() >= 64) return; v.push_back(f); std::sort(v.begin(), v.end()); setSlices(c, "Scheibe setzen", v); *sel = at(f + 1e-6); };
    g->picked = [sel](int h) { *sel = h + 1; };
    g->press = [sel, at, fraction, play](juce::Point<float> p) { *sel = at(fraction(p)); play(); };
    g->dbl = [add, fraction](int h, juce::Point<float> p) { if (h < 0) add(fraction(p)); };
    g->menu = [sel, at, fraction, add, remove](Menu& m, int h, juce::Point<float> p) { const double f = fraction(p); *sel = h >= 0 ? h + 1 : at(f); m.item("Hier teilen", [add, f] { add(f); }).item("Scheibe " + juce::String(*sel + 1) + " mit voriger verbinden", [remove, i = *sel] { remove(i); }, *sel > 0); };
    g->onKey = [&c, sel, play, remove](const juce::KeyPress& k) {
        if (k == juce::KeyPress::leftKey || k == juce::KeyPress::rightKey) { *sel = juce::jlimit(0, (int)slices(c).size() - 1, *sel + (k == juce::KeyPress::leftKey ? -1 : 1)); play(); return true; }
        if (k == juce::KeyPress::deleteKey || k == juce::KeyPress::backspaceKey) { remove(*sel); return true; }
        if (k == juce::KeyPress::returnKey) { play(); return true; }
        return false;
    };
    auto cell = sampleCell(c, g, "Scheiben"); cell->info = [&c] { const auto id = utf8(c.text("sample")); const auto x = c.s.p().sample(id); return x ? juce::String((int)slices(c).size()) + " Scheiben, " + juce::String((int)std::lround(beatsOf(id, x.get()) * 60 / x->seconds())) + " BPM" : juce::String(); };
    l.row(std::move(cell));
    auto tools = std::make_unique<Strip>(c);
    tools->add(std::make_unique<Pick>([] { return juce::String("Zerlegen"); }, [&c, sel](Menu& m) {
        auto cut = [&c, sel](std::vector<double> v) { *sel = 0; setSlices(c, "Loop zerlegen", std::move(v)); };
        auto automatic = [&c, cut](float sens) { if (const auto x = c.s.p().sample(utf8(c.text("sample")))) cut(transients(*x, sens)); };
        m.head("Nach Anschlägen"_u).item("Deutliche", [automatic] { automatic(.25f); }).item("Normal", [automatic] { automatic(.55f); }).item("Auch leise", [automatic] { automatic(.85f); }).head("Gleichmäßig"_u);
        for (int n : { 4, 8, 16, 32, 64 }) m.item(juce::String(n) + " Teile", [cut, n] { cut(evenSlices(n)); });
    }), 100).gap();
    auto to = std::make_unique<Btn>("piano", "Slices ins Pattern", "Schreibt für jede Scheibe eine Note in das aktuelle Pattern"_u, [&c] { slicesToPattern(c); }); to->onColour = col::acc; to->setToggleState(true, juce::dontSendNotification);
    tools->add(std::move(to), 160);
    l.row(std::move(tools)); l.row(filterCell(c, 80));
}
} // namespace

void loadSample(Ctx& c, const std::string& id) {
    const auto x = c.s.p().sample(id); if (!x) return; const auto* b = builtin(id);
    if (c.type == "slicer") { c.editData("Loop laden", [&](juce::DynamicObject& o) { o.setProperty("sample", str(id)); juce::Array<juce::var> a; for (double f : b && b->bars > 0 ? evenSlices(16) : transients(*x, .5f)) a.add(f); o.setProperty("slices", a); }); return; }
    if (c.type != "sampler") { c.editData("Sample laden", [&](juce::DynamicObject& o) { o.setProperty("sample", str(id)); }); c.audition(60); return; }
    auto v = copyOf(c.data()); if (!v.getDynamicObject()) v = new juce::DynamicObject; v.getDynamicObject()->setProperty("sample", str(id));
    const bool oneShot = !b || !juce::String(b->cat).contains("Tonal");
    c.apply("Sample laden", [&](tk::Project&, tk::PChannel* ch, tk::PFx*) {
        ch->data = utf8(juce::JSON::toString(v, true)); ch->params.resize(c.def->params.size());
        auto set = [&](const char* pid, float value) { if (const int i = c.def->index(pid); i >= 0) ch->params[(size_t)i] = value; };
        set("one", oneShot ? 1.f : 0.f); set("start", 0); set("end", 1);
    });
    c.audition(60);
}
std::vector<double> slices(const Ctx& c) {
    std::vector<double> r; if (auto* a = c.data().getProperty("slices", {}).getArray()) for (auto& x : *a) r.push_back((double)x); if (r.empty()) r.push_back(0); return r;
}
void setSlices(Ctx& c, const juce::String& label, std::vector<double> v, Session::Gesture* g) {
    c.editData(label, [&](juce::DynamicObject& o) { juce::Array<juce::var> a; for (double f : v) a.add(std::round(f * 1e6) / 1e6); o.setProperty("slices", a); }, g);
}
// onsets from the rise of log energy in 3 ms hops, as in slicer.js
std::vector<double> transients(const tk::Sample& x, float sens) {
    const float *d = x.left(), *d2 = x.right(); const int H = std::max(1, (int)std::lround(x.sampleRate * .003)), n = x.frames() / H; std::vector<float> e((size_t)n), hf((size_t)n), f((size_t)n, 0.f); float px = 0;
    for (int i = 0; i < n; i++) { float s = 0, q = 0; for (int j = i * H; j < (i + 1) * H; j++) { const float v = d[j] + d2[j], y = v - px; px = v; s += v * v; q += y * y; } e[(size_t)i] = std::log(1e-5f + s / (float)H); hf[(size_t)i] = std::log(1e-5f + q / (float)H); }
    for (int i = 1; i < n; i++) { float a = 0, b = 0; for (int k = 1; k <= 4; k++) { a += e[(size_t)std::max(0, i - k)] / 4; b += hf[(size_t)std::max(0, i - k)] / 4; } f[(size_t)i] = std::max(0.f, e[(size_t)i] - a) + std::max(0.f, hf[(size_t)i] - b); }
    const float th = 5.2f - sens * 4.4f; const int gap = (int)std::lround(.05 / .003); std::vector<double> out { 0 }; int last = -gap;
    for (int i = 2; i < n - 2; i++) if (f[(size_t)i] > th && f[(size_t)i] >= f[(size_t)i - 1] && f[(size_t)i] >= f[(size_t)i + 1] && i - last >= gap) { last = i; const double p = std::max(0.0, i * H - H * .6) / x.frames(); if (p > .008) out.push_back(p); }
    if (out.size() > 64) out.resize(64);
    return out;
}
int slicesToPattern(Ctx& c) {
    const int pat = c.s.curPattern(), ch = c.s.channel(c.ref.channel); if (pat < 0 || ch < 0) return 0;
    const auto id = utf8(c.text("sample")); const auto x = c.s.p().sample(id); const double T = beatsOf(id, x.get()) * (double)tk::kPPQ; const auto v = slices(c); const auto name = str(c.s.p().patterns[(size_t)pat].name); int count = 0;
    c.s.edit("Slices ins Pattern", Notes | Patterns, [&](tk::Project& p) {
        auto& notes = p.patterns[(size_t)pat].notes; if ((int)notes.size() <= ch) notes.resize(p.channels.size()); auto& out = notes[(size_t)ch]; out.clear();
        for (size_t i = 0; i < v.size() && 60 + i < 128; i++) { const double t = std::round(v[i] * T), e = std::round((i + 1 < v.size() ? v[i + 1] : 1.0) * T); tk::PNote n {}; n.t = t; n.d = std::max(6.0, e - t); n.key = (float)(60 + i); n.vel = .8f; n.uid = tk::newUid(); out.push_back(n); count++; }
    });
    c.s.toast(juce::String(count) + " Scheiben in „"_u + name + "“ gesetzt"_u); return count;
}

// ------------------------------------------------------------ Drum pads
class Pads::Value : public juce::Component {
public:
    Value(Pads& x, const char* k, juce::String t, float a, float b, float d) : p(x), key(k), title(std::move(t)), lo(a), hi(b), def(d) { setTitle(title); setMouseCursor(juce::MouseCursor::UpDownResizeCursor); }
    float get() const { const auto v = p.pad(p.selected).getProperty(key, {}); return v.isVoid() ? def : (float)v; }
    void set(float v, Session::Gesture* g) { v = std::round(juce::jlimit(lo, hi, v) * 100) / 100; if (std::abs(v - get()) < 1e-4f) return; p.edit(p.selected, "Pad " + title, [this, v](juce::DynamicObject& o) { o.setProperty(key, v); }, g); repaint(); }
    juce::String text() const { const float v = get(); if (juce::String(key) == "tune") return (v > 0 ? "+" : "") + juce::String(v, 1) + " HT"; if (juce::String(key) == "pan") return std::abs(v) < .005f ? juce::String("Mitte") : juce::String((int)std::lround(std::abs(v) * 100)) + (v < 0 ? " L" : " R"); return juce::String((int)std::lround(v * 100)) + " %"; }
    void paint(juce::Graphics& g) override {
        auto r = getLocalBounds().toFloat(); g.setColour(col::ink2); g.setFont(cond(12)); g.drawText(g_ ? text() : title, r.removeFromBottom(15), juce::Justification::centred, false);
        const float z = std::min(r.getWidth(), r.getHeight()), R = z * .43f, A = 2.4f, n = (get() - lo) / (hi - lo), a = -A + 2 * A * n, zero = lo < 0 ? -A + 2 * A * (-lo / (hi - lo)) : -A; const auto m = r.getCentre(); const juce::PathStrokeType st(z * .11f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
        juce::Path t, w; t.addCentredArc(m.x, m.y, R, R, 0, -A, A, true); g.setColour(col::well); g.strokePath(t, st); if (std::abs(a - zero) > .01f) { w.addCentredArc(m.x, m.y, R, R, 0, std::min(a, zero), std::max(a, zero), true); g.setColour(juce::Colour(0xffe0a35c)); g.strokePath(w, st); }
        const float k = z * .3f; g.setColour(juce::Colour(0xff4c464f)); g.fillEllipse(m.x - k, m.y - k, 2 * k, 2 * k); g.setColour(col::ink); g.drawLine(m.x + std::sin(a) * k * .35f, m.y - std::cos(a) * k * .35f, m.x + std::sin(a) * k * .9f, m.y - std::cos(a) * k * .9f, std::max(1.6f, z * .07f));
    }
    void mouseDown(const juce::MouseEvent& e) override { if (e.mods.isPopupMenu()) return; g_ = p.c.s.gesture("Pad " + title); last = e.position.y; value = get(); repaint(); }
    void mouseDrag(const juce::MouseEvent& e) override { if (!g_) return; value = juce::jlimit(lo, hi, value + (last - e.position.y) * (hi - lo) / 170 * (e.mods.isShiftDown() ? .12f : 1.f)); last = e.position.y; set(value, g_.get()); }
    void mouseUp(const juce::MouseEvent&) override { g_.reset(); repaint(); }
    void mouseDoubleClick(const juce::MouseEvent&) override { g_.reset(); set(def, nullptr); }
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& w) override { set(get() + ((w.deltaY > 0) != w.isReversed ? 1.f : -1.f) * (hi - lo) * .025f, nullptr); }
private: Pads& p; const char* key; juce::String title; float lo, hi, def, value = 0, last = 0; std::unique_ptr<Session::Gesture> g_;
};
static const char* NOTE[] { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "H" };
static juce::String noteName(int k) { return juce::String(NOTE[((k % 12) + 12) % 12]) + juce::String(k / 12); }
static juce::String chokeName(int i) { return i ? "Choke-Gruppe " + juce::String(i) : juce::String("Kein Choke"); }

Pads::Pads(Ctx& x) : c(x) {
    vol = std::make_unique<Value>(*this, "vol", "Pegel", 0.f, 1.f, .8f); pan = std::make_unique<Value>(*this, "pan", "Panorama", -1.f, 1.f, 0.f); tune = std::make_unique<Value>(*this, "tune", "Stimmung", -24.f, 24.f, 0.f);
    sample = std::make_unique<Pick>([this] { return sampleName(c, utf8(pad(selected)["sample"].toString())); }, [this](Menu& m) { sampleMenu(m, c, utf8(pad(selected)["sample"].toString()), [this](std::string id) { load(selected, id); }); });
    choke = std::make_unique<Pick>([this] { return chokeName((int)pad(selected)["cut"]); }, [this](Menu& m) { for (int i = 0; i < 9; i++) m.item(chokeName(i), [this, i] { edit(selected, "Choke-Gruppe", [i](juce::DynamicObject& o) { o.setProperty("cut", i); }); }, true, (int)pad(selected)["cut"] == i); });
    key = std::make_unique<Pick>([this] { return "Taste " + noteName((int)pad(selected)["key"]); }, [this](Menu& m) { for (int k = 36; k < 84; k++) m.item(noteName(k) + " (" + juce::String(k) + ")", [this, k] { edit(selected, "Pad-Taste", [k](juce::DynamicObject& o) { o.setProperty("key", k); }); }, true, (int)pad(selected)["key"] == k); });
    for (juce::Component* q : std::initializer_list<juce::Component*> { vol.get(), pan.get(), tune.get(), sample.get(), choke.get(), key.get() }) addAndMakeVisible(q);
    setTitle("Pads");
}
juce::var Pads::pad(int i) const { if (auto* a = c.data().getProperty("pads", {}).getArray()) if (i >= 0 && i < a->size()) return (*a)[i]; return {}; }
void Pads::edit(int i, const juce::String& label, const std::function<void(juce::DynamicObject&)>& f, Session::Gesture* g) {
    c.editData(label, [&](juce::DynamicObject& o) { if (auto* a = o.getProperty("pads").getArray()) if (i >= 0 && i < a->size()) if (auto* p = (*a)[i].getDynamicObject()) f(*p); }, g); refresh();
}
void Pads::load(int i, const std::string& id) { if (!c.s.p().sample(id)) return; selected = i; edit(i, "Pad-Sample", [&](juce::DynamicObject& o) { o.setProperty("sample", str(id)); o.setProperty("name", sampleName(c, id)); }); c.audition((float)(int)pad(i)["key"], .85f); }
void Pads::select(int i) { selected = i; refresh(); }
void Pads::filesDropped(const juce::StringArray& f, int x, int y) { const int i = padAt({ x, y }); setOver(-1); if (i < 0) return; const auto id = c.s.importAudio(juce::File(f[0])); if (!id.empty()) load(i, id); }
juce::Rectangle<int> Pads::kitArea() const { const int w = getWidth() < 430 ? getWidth() : getWidth() * 58 / 100; return { 0, 0, w, std::min(w, 320) }; }
juce::Rectangle<int> Pads::editorArea() const { const auto k = kitArea(); return getWidth() < 430 ? juce::Rectangle<int>(0, k.getBottom() + 6, getWidth(), 232) : juce::Rectangle<int>(k.getRight() + 6, 0, getWidth() - k.getRight() - 6, k.getHeight()); }
int Pads::heightFor(int w) { const int kw = w < 430 ? w : w * 58 / 100; return w < 430 ? std::min(kw, 320) + 238 : std::max(232, std::min(kw, 320)); }
juce::Rectangle<int> Pads::padRect(int i) const { const auto k = kitArea(); const int cw = k.getWidth() / 4, ch = k.getHeight() / 4; return { k.getX() + (i % 4) * cw, k.getY() + (3 - i / 4) * ch, cw - 4, ch - 4 }; }
int Pads::padAt(juce::Point<int> p) const { for (int i = 0; i < 16; i++) if (padRect(i).contains(p)) return i; return -1; }
void Pads::resized() {
    auto r = editorArea().reduced(8, 6); r.removeFromTop(20 + 48 + 6); sample->setBounds(r.removeFromTop(24)); r.removeFromTop(6);
    auto k = r.removeFromTop(56); const int w = k.getWidth() / 3; vol->setBounds(k.removeFromLeft(w)); pan->setBounds(k.removeFromLeft(w)); tune->setBounds(k);
    r.removeFromTop(6); auto b = r.removeFromTop(24); key->setBounds(b.removeFromLeft(std::min(96, b.getWidth() / 2))); b.removeFromLeft(6); choke->setBounds(b);
}
void Pads::paint(juce::Graphics& g) {
    for (int i = 0; i < 16; i++) {
        const auto p = pad(i); if (p.isVoid()) continue; const auto r = padRect(i).toFloat(); const bool empty = p["sample"].toString().isEmpty(), on = i == selected;
        g.setColour(on ? juce::Colour(0xffe0a35c) : i == over ? col::btnHi : empty ? col::panel2 : col::btn); g.fillRoundedRectangle(r, 5);
        g.setColour(on ? col::well : empty ? col::ink3 : col::ink); g.setFont(cond(12.5f, true)); g.drawFittedText(p["name"].toString(), padRect(i).reduced(5, 3).withTrimmedBottom(14), juce::Justification::centredLeft, 2, .85f);
        g.setColour(on ? col::well : col::ink3); g.setFont(cond(11)); g.drawText(noteName((int)p["key"]), r.reduced(5, 3), juce::Justification::bottomRight, false);
        if (i == over) { g.setColour(col::acc); g.drawRoundedRectangle(r.reduced(1), 5, 2); }
    }
    const auto e = editorArea(); g.setColour(col::panel2); g.fillRoundedRectangle(e.toFloat(), 5); auto r = e.reduced(8, 6); g.setColour(col::ink); g.setFont(font(13, true)); g.drawText(juce::String(selected + 1) + "  " + pad(selected)["name"].toString(), r.removeFromTop(20), juce::Justification::centredLeft, true);
    const auto w = r.removeFromTop(48).toFloat(); g.setColour(col::well); g.fillRoundedRectangle(w, 4); sampleWave(g, c, utf8(pad(selected)["sample"].toString()), w.reduced(3), juce::Colour(0xffe0a35c));
}
void Pads::refresh() { sample->refresh(); choke->refresh(); key->refresh(); vol->repaint(); pan->repaint(); tune->repaint(); repaint(); }
juce::PopupMenu Pads::padMenu(int i) {
    Menu m; juce::PopupMenu samples; { Menu x; sampleMenu(x, c, utf8(pad(i)["sample"].toString()), [this, i](std::string id) { load(i, id); }); samples = std::move(x.m); }
    m.head(pad(i)["name"].toString()).sub("Sample wählen"_u, std::move(samples));
    m.item("Umbenennen …"_u, [this, i, w = std::weak_ptr<int>(c.token)] { ask("Pad umbenennen", pad(i)["name"].toString(), [this, i, w](juce::String n) { if (!w.expired() && n.isNotEmpty()) edit(i, "Pad umbenennen", [n](juce::DynamicObject& o) { o.setProperty("name", n); }); }); });
    if (openSampleEditorHook) m.item("Im Sample-Editor öffnen"_u, [this, i] { openSampleEditorHook(c.s, utf8(pad(i)["sample"].toString()), 0); }, pad(i)["sample"].toString().isNotEmpty());
    m.item("Pad leeren", [this, i] { edit(i, "Pad leeren", [](juce::DynamicObject& o) { o.setProperty("sample", juce::var()); o.setProperty("name", "Leer"); }); });
    return m.m;
}
void Pads::mouseDown(const juce::MouseEvent& e) {
    const int i = padAt(e.getPosition()); if (i < 0) return; select(i);
    if (e.mods.isPopupMenu()) { padMenu(i).showMenuAsync({}); return; }
    const auto r = padRect(i); c.audition((float)(int)pad(i)["key"], juce::jlimit(.4f, 1.f, 1 - (float)(e.y - r.getY()) / (float)r.getHeight() * .5f));
}

void sampleView(Ctx& c, Layout& l) {
    if (c.type == "sampler") sampler(c, l); else if (c.type == "slicer") slicer(c, l); else if (c.type == "granular") granular(c, l);
    else if (c.type == "drumpad") { l.width = 560; l.colour = argb(0xe0a35c); l.row(std::make_unique<Pads>(c)); }
}
} // namespace ui::plug
