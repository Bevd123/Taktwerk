#include "PluginView.h"
#include "Live.h"

namespace ui::plug {
// ---------------------------------------------------------------- own presets on disk
static juce::File presetOverride;
juce::File presetFile() { return presetOverride != juce::File() ? presetOverride : juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Taktwerk/presets.json"); }
void setPresetFile(const juce::File& f) { presetOverride = f; }
/** the stored presets. A file that cannot be read is put aside, never overwritten */
static juce::var readAll(Session* s) {
    const auto file = presetFile(); auto v = juce::JSON::parse(file);
    if (v.getDynamicObject()) return v;
    if (file.existsAsFile() && file.loadFileAsString().trim().isNotEmpty()) {
        auto bak = file.getSiblingFile(file.getFileName() + ".bak"); if (bak.existsAsFile()) bak = bak.getNonexistentSibling();
        if (file.moveFileTo(bak) && s) s->toast("Die Preset-Datei war beschädigt und liegt jetzt als "_u + bak.getFileName() + " daneben."_u);
    }
    return juce::var(new juce::DynamicObject);
}
static bool writeAll(const juce::var& v) { return presetFile().getParentDirectory().createDirectory().wasOk() && presetFile().replaceWithText(juce::JSON::toString(v)); }
std::vector<OwnPreset> ownPresets(const tk::ModuleDef& d, Session* s) {
    std::vector<OwnPreset> r; const auto all = readAll(s);
    if (auto* a = all.getProperty(juce::Identifier(str(d.id)), {}).getArray()) for (auto& x : *a) {
        OwnPreset p; p.name = x["name"].toString(); p.preset.name = utf8(p.name); p.preset.data = utf8(x["data"].toString());
        if (auto* o = x["params"].getDynamicObject()) for (auto& q : o->getProperties()) if (const int i = d.index(utf8(q.name.toString())); i >= 0) p.preset.params.push_back({ i, (float)q.value });
        r.push_back(std::move(p));
    }
    return r;
}

// ---------------------------------------------------------------- knob groups
namespace {
struct Groups final : Part {
    struct Item { std::unique_ptr<juce::Component> c; int w, h; std::function<void()> refresh; };
    struct Group { juce::String name; std::vector<Item> items; juce::Rectangle<int> box; };
    std::vector<Group> list;
    static constexpr int kPad = 8, kHead = 19, kGap = 6;
    Group& group(const juce::String& n) { list.push_back({ n, {}, {} }); return list.back(); }
    void add(Group& g, std::unique_ptr<juce::Component> x, int w, int h, std::function<void()> f = {}) { addAndMakeVisible(*x); g.items.push_back({ std::move(x), w, h, std::move(f) }); }
    /** positions of one group's items inside a box of the given width; returns its height */
    int inside(Group& g, int width, juce::Point<int> at, bool doIt) {
        int x = 0, y = 0; for (auto& it : g.items) { const int w = std::min(it.w, width - 2 * kPad); if (x && x + w > width - 2 * kPad) { x = 0; y += 60; } if (doIt) it.c->setBounds(at.x + kPad + x, at.y + kHead + y + (56 - it.h) / 2, w, it.h); x += w + 4; }
        return kHead + y + 56 + 6;
    }
    int natural(const Group& g) const { int w = 0; for (auto& it : g.items) w += it.w + 4; return std::max(w - 4, (int)std::ceil(juce::GlyphArrangement::getStringWidth(cond(12, true), g.name))) + 2 * kPad; }
    int place(int width, bool doIt) {
        int y = 0; size_t i = 0;
        while (i < list.size()) {
            size_t j = i; int used = 0; while (j < list.size()) { const int w = std::min(width, natural(list[j])); if (j > i && used + kGap + w > width) break; used += (j > i ? kGap : 0) + w; j++; }
            const int extra = (width - used) / (int)(j - i); int x = 0, h = 0;
            for (size_t k = i; k < j; k++) { const int w = k + 1 == j ? width - x : std::min(width, natural(list[k])) + extra; h = std::max(h, inside(list[k], w, {}, false)); if (doIt) { list[k].box = { x, y, w, 0 }; inside(list[k], w, { x, y }, true); } x += w + kGap; }
            if (doIt) for (size_t k = i; k < j; k++) list[k].box.setHeight(h);
            y += h + kGap; i = j;
        }
        return std::max(0, y - kGap);
    }
    int heightFor(int w) override { return place(w, false); }
    void resized() override { place(getWidth(), true); repaint(); }
    void paint(juce::Graphics& g) override { for (auto& x : list) { g.setColour(col::panel2); g.fillRoundedRectangle(x.box.toFloat(), 5); g.setColour(col::ink2); g.setFont(cond(12, true)); g.drawText(x.name, x.box.reduced(kPad, 0).withHeight(kHead), juce::Justification::centredLeft, true); } }
    void refresh() override { for (auto& g : list) for (auto& it : g.items) if (it.refresh) it.refresh(); }
};
struct Combo final : juce::ComboBox { std::function<void()> fill; juce::String shown; };
struct Captioned final : juce::Component { juce::String t; std::unique_ptr<juce::Component> c; Captioned(juce::String x, std::unique_ptr<juce::Component> y) : t(std::move(x)), c(std::move(y)) { addAndMakeVisible(*c); } void paint(juce::Graphics& g) override { g.setColour(col::ink2); g.setFont(cond(12)); g.drawText(t, 0, 0, getWidth(), 14, juce::Justification::centredLeft, true); } void resized() override { c->setBounds(getLocalBounds().withTrimmedTop(16).withHeight(24)); } };

void addParam(Groups& gs, Groups::Group& g, Session& s, const std::string& path) {
    const auto d = s.p().resolve(path).def; auto x = makeControl(s, path); auto* raw = x.get(); const auto f = [raw] { refreshControl(*raw); };
    if (dynamic_cast<juce::ComboBox*>(raw)) gs.add(g, std::make_unique<Captioned>(str(d.name), std::move(x)), 112, 40, f);
    else if (dynamic_cast<Knob*>(raw)) gs.add(g, std::move(x), 56, 56, f);
    else gs.add(g, std::move(x), std::max(92, (int)std::ceil(juce::GlyphArrangement::getStringWidth(font(13), str(d.name))) + 22), 24, f);
}
void addCombo(Groups& gs, Groups::Group& g, const juce::String& name, const juce::String& title, std::function<std::vector<std::pair<int, juce::String>>()> items, std::function<int()> value, std::function<void(int)> set) {
    auto box = std::make_unique<Combo>(); auto* b = box.get(); b->setTitle(title); b->setWantsKeyboardFocus(false);
    b->fill = [b, items, value] { const auto l = items(); juce::String sig; for (auto& [v, n] : l) sig << v << n << '|'; if (sig != b->shown) { b->shown = sig; b->clear(juce::dontSendNotification); for (auto& [v, n] : l) b->addItem(n, v + 1); } b->setSelectedId(value() + 1, juce::dontSendNotification); };
    b->onChange = [b, value, set] { const int v = b->getSelectedId() - 1; if (v >= 0 && v != value()) set(v); };
    b->fill(); gs.add(g, std::make_unique<Captioned>(name, std::move(box)), 140, 40, [b] { b->fill(); });
}

struct DefGroup { juce::String name; Ids params; };
const std::vector<DefGroup>& defGroups(const std::string& type, bool instrument) {
    static std::map<std::string, std::vector<DefGroup>> all; static std::string from;
    if (from != tk::assetsDir()) {
        from = tk::assetsDir(); all.clear(); const auto v = juce::JSON::parse(juce::File(str(from)).getChildFile("defs.json"));
        for (const char* kind : { "instruments", "effects" }) if (auto* a = v[kind].getArray()) for (auto& m : *a) if (auto* gs = m["groups"].getArray()) for (auto& g : *gs) { DefGroup d { g["name"].toString(), {} }; if (auto* ps = g["params"].getArray()) for (auto& p : *ps) d.params.push_back(utf8(p.toString())); all[std::string(kind[0] == 'i' ? "i:" : "e:") + utf8(m["id"].toString())].push_back(std::move(d)); }
    }
    return all[(instrument ? "i:" : "e:") + type];
}
juce::String description(const std::string& type) {
    const auto v = juce::JSON::parse(juce::File(str(tk::assetsDir())).getChildFile("defs.json")); if (auto* a = v["instruments"].getArray()) for (auto& m : *a) if (utf8(m["id"].toString()) == type) return m["desc"].toString(); return {};
}
} // namespace

// ---------------------------------------------------------------- header, keyboard, body
struct PluginView::Header final : juce::Component {
    PluginView& v; Led led; std::unique_ptr<Fader> mix; Btn prev, next; Pick preset;
    explicit Header(PluginView& x) : v(x), prev("left", "", "Voriges Preset", [this] { v.stepPreset(-1); }), next("right", "", "Nächstes Preset"_u, [this] { v.stepPreset(1); }),
        preset([this] { return v.presetName(); }, [this](Menu& m) { m.m = v.presetMenu(); }) {
        prev.ghost = next.ghost = true; for (auto* c : std::initializer_list<juce::Component*> { &prev, &preset, &next }) addAndMakeVisible(c);
        preset.setName("Preset wählen"_u);
        if (!v.ctx.isCh) {
            led.setTooltip("Effekt ein/aus"); led.setTitle("Effekt ein/aus"); addAndMakeVisible(led);
            led.click = [this] { v.ctx.apply("Effekt ein/aus", [](tk::Project&, tk::PChannel*, tk::PFx* f) { f->on = !f->on; }); };
            mix = std::make_unique<Fader>(v.s, v.ctx.path("~mix"), true); mix->setTitle("Mix"); addAndMakeVisible(*mix);
        }
        setSize(230, 24); refresh();
    }
    juce::Rectangle<int> insertArea;
    juce::String insertName() const { return v.ctx.fx() ? str(v.s.p().inserts[(size_t)v.ctx.ref.insert].name) : juce::String(); }
    void paint(juce::Graphics& g) override { if (insertArea.isEmpty()) return; g.setColour(col::ink2); g.setFont(cond(12)); g.drawFittedText(insertName(), insertArea, juce::Justification::centredLeft, 1, .8f); }
    void refresh() { if (auto* f = v.ctx.fx()) led.set(f->on); if (mix) mix->refresh(); preset.refresh(); repaint(); }
    void resized() override {
        auto r = getLocalBounds(); r.removeFromRight(2); if (mix) { led.setBounds(r.removeFromLeft(18)); mix->setBounds(r.removeFromLeft(getWidth() > 300 ? 90 : 60)); r.removeFromLeft(4); }
        insertArea = mix && r.getWidth() >= 190 ? r.removeFromLeft(std::min(84, r.getWidth() - 130)) : juce::Rectangle<int>();
        const int w = std::min(r.getWidth(), 230); r = r.removeFromRight(w); prev.setBounds(r.removeFromLeft(22)); next.setBounds(r.removeFromRight(22)); preset.setBounds(r.reduced(2, 1));
    }
};
struct PluginView::Keys final : juce::Component {
    Ctx& c; int down = -1, lo = 48; std::vector<int> whites;
    explicit Keys(Ctx& x) : c(x) { setTitle("Tastatur"); setMouseCursor(juce::MouseCursor::PointingHandCursor); }
    ~Keys() override { release(); }
    static bool black(int k) { const int n = k % 12; return n == 1 || n == 3 || n == 6 || n == 8 || n == 10; }
    void resized() override { const int n = juce::jlimit(10, 35, getWidth() / 24); lo = n > 28 ? 36 : n > 16 ? 48 : 60; whites.clear(); for (int k = lo; (int)whites.size() < n; k++) if (!black(k)) whites.push_back(k); }
    juce::Rectangle<float> keyRect(int k) const {
        const float ww = (float)getWidth() / (float)whites.size(), h = (float)getHeight();
        for (size_t i = 0; i < whites.size(); i++) { if (whites[i] == k) return { (float)i * ww, 0, ww, h }; if (black(k) && whites[i] == k - 1 && i + 1 < whites.size()) return { (float)(i + 1) * ww - ww * .3f, 0, ww * .6f, h * .62f }; }
        return {};
    }
    int at(juce::Point<float> p) const { for (auto k : whites) if (black(k + 1) && keyRect(k + 1).contains(p)) return k + 1; const int i = juce::jlimit(0, (int)whites.size() - 1, (int)(p.x / std::max(1.f, (float)getWidth()) * (float)whites.size())); return whites[(size_t)i]; }
    void paint(juce::Graphics& g) override {
        g.fillAll(col::line);
        for (auto k : whites) { const auto r = keyRect(k).reduced(.5f, 0); g.setColour(k == down ? col::acc : juce::Colour(0xffe9e2dc)); g.fillRect(r); if (k % 12 == 0) { g.setColour(juce::Colour(0xff6b6266)); g.setFont(cond(11)); g.drawText("C" + juce::String(k / 12), r.withTrimmedTop(r.getHeight() - 16), juce::Justification::centred, false); } }
        for (auto k : whites) if (const auto r = keyRect(k + 1); black(k + 1) && !r.isEmpty()) { g.setColour(k + 1 == down ? col::acc : juce::Colour(0xff211d22)); g.fillRoundedRectangle(r, 2); }
    }
    void play(const juce::MouseEvent& e) { const int k = at(e.position); if (k == down) return; release(); down = k; c.s.noteOn(c.ref.channel, (float)k, juce::jlimit(.25f, 1.f, .35f + .7f * e.position.y / (float)std::max(1, getHeight()))); repaint(); }
    void release() { if (down >= 0) c.s.noteOff(c.ref.channel, (float)down); down = -1; repaint(); }
    void mouseDown(const juce::MouseEvent& e) override { if (!e.mods.isPopupMenu()) play(e); }
    void mouseDrag(const juce::MouseEvent& e) override { if (down >= 0) play(e); }
    void mouseUp(const juce::MouseEvent&) override { release(); }
};
struct PluginView::Body final : juce::Component {
    std::vector<std::vector<Part*>> rows; std::vector<int> weights; std::vector<std::unique_ptr<Part>> parts;
    Part* add(std::unique_ptr<Part> p) { addAndMakeVisible(*p); parts.push_back(std::move(p)); return parts.back().get(); }
    /** parts of a row sit side by side from 420 px width, else below each other */
    int place(int width, bool doIt) {
        const int inner = width - 12; int y = 6;
        for (auto& row : rows) {
            const bool stack = inner < 420; const int n = (int)row.size(); int total = 0; for (int i = 0; i < n; i++) total += i < (int)weights.size() ? weights[(size_t)i] : 1;
            int x = 0, h = 0; std::vector<int> w((size_t)n);
            for (int i = 0; i < n; i++) { w[(size_t)i] = stack ? inner : i + 1 == n ? inner - x : (inner - 6 * (n - 1)) * (i < (int)weights.size() ? weights[(size_t)i] : 1) / total; x += w[(size_t)i] + 6; h = std::max(h, row[(size_t)i]->heightFor(w[(size_t)i])); }
            x = 0; for (int i = 0; i < n; i++) { const int hh = stack ? row[(size_t)i]->heightFor(inner) : h; if (doIt) row[(size_t)i]->setBounds(6 + x, y, w[(size_t)i], hh); if (stack) y += hh + 6; else x += w[(size_t)i] + 6; }
            if (!stack) y += h + 6;
        }
        return y;
    }
    void resized() override { place(getWidth(), true); }
    void refresh() { for (auto& p : parts) p->refresh(); }
};

// ---------------------------------------------------------------- the view
PluginView::PluginView(Session& x, const PluginRef& r) : View(x), ctx(x, r) { build(); }
PluginView::~PluginView() { ctx.token.reset(); }
juce::Component* PluginView::header() { return head.get(); }
void PluginView::build() {
    Layout l; if (ctx.isCh) { instrumentView(ctx, l); sampleView(ctx, l); } else { effectView(ctx, l); dynamicsView(ctx, l); }
    body = std::make_unique<Body>();
    for (auto& row : l.rows) for (auto& p : row) if (auto* cell = dynamic_cast<Cell*>(p.get())) if (auto* g = dynamic_cast<Graph*>(cell->content()); g && g->live) liveGraphs.push_back(g);
    for (auto& row : l.rows) { std::vector<Part*> v; for (auto& p : row) v.push_back(body->add(std::move(p))); body->rows.push_back(std::move(v)); }
    // knob groups of everything the dedicated view does not edit itself
    auto groups = std::make_unique<Groups>(); std::set<std::string> seen(l.covered.begin(), l.covered.end());
    auto param = [&](Groups::Group& g, const std::string& id) {
        if (id == "sc") addCombo(*groups, g, "Sidechain", "Sidechain-Quelle", [this] { std::vector<std::pair<int, juce::String>> q { { 0, "Aus" } }; const auto& m = s.p().inserts; for (int i = 1; i < (int)m.size(); i++) if (i != ctx.ref.insert) q.push_back({ i, juce::String(i) + " · "_u + str(m[(size_t)i].name) }); return q; }, [this] { return ctx.index("sc"); }, [this](int v) { ctx.set("sc", (float)v); });
        else addParam(*groups, g, s, ctx.path(id));
    };
    auto fill = [&](const juce::String& name, const Ids& ids) { Ids use; for (auto& id : ids) if (ctx.has(id) && !seen.count(id)) { seen.insert(id); use.push_back(id); } if (use.empty()) return; auto& g = groups->group(name); for (auto& id : use) param(g, id); };
    const auto& defs = defGroups(ctx.type, ctx.isCh); for (auto& g : defs) fill(g.name, g.params);
    Ids rest; for (auto& p : ctx.def->params) if (!seen.count(p.id)) rest.push_back(p.id);
    if (!rest.empty()) fill(defs.empty() ? "Regler" : "Weitere", rest);
    if (!groups->list.empty()) body->rows.push_back({ body->add(std::move(groups)) });

    if (ctx.isCh) {
        chan = std::make_unique<Body>(); auto gs = std::make_unique<Groups>(); const auto base = "ch/" + ctx.ref.channel + "/";
        auto& k = gs->group("Kanal"); for (const char* id : { "vol", "pan", "pitch" }) addParam(*gs, k, s, base + id);
        addCombo(*gs, k, "Mixer-Insert", "Mixer-Insert", [this] { std::vector<std::pair<int, juce::String>> q; const auto& m = s.p().inserts; for (int i = 0; i < (int)m.size(); i++) q.push_back({ i, i ? juce::String(i) + ": " + str(m[(size_t)i].name) : juce::String("Master") }); return q; }, [this] { auto* c = ctx.channel(); return c ? c->insert : 0; }, [this](int v) { ctx.apply("Routing", [v](tk::Project&, tk::PChannel* c, tk::PFx*) { c->insert = v; }); });
        addCombo(*gs, k, "Cut-Gruppe", "Cut-Gruppe", [] { std::vector<std::pair<int, juce::String>> q { { 0, "Keine" } }; for (int i = 1; i < 9; i++) q.push_back({ i, "Gruppe " + juce::String(i) }); return q; }, [this] { auto* c = ctx.channel(); return c ? c->cut : 0; }, [this](int v) { ctx.apply("Cut-Gruppe", [v](tk::Project&, tk::PChannel* c, tk::PFx*) { c->cut = v; }); });
        auto& a = gs->group("Arpeggiator"); for (const char* id : { "arpMode", "arpRate", "arpOct", "arpGate" }) addParam(*gs, a, s, base + id);
        auto& e = gs->group("Echo"); for (const char* id : { "echoN", "echoTime", "echoFb", "echoPitch" }) addParam(*gs, e, s, base + id);
        chan->rows.push_back({ chan->add(std::move(gs)) });
        const char* names[] = { "Klang", "Kanal, Arp, Echo" };
        for (int i = 0; i < 2; i++) { tabs.push_back(std::make_unique<Btn>(nullptr, names[i], names[i], [this, i] { showTab(i); })); tabs.back()->ghost = true; tabs.back()->onColour = col::btnHi; addAndMakeVisible(*tabs.back()); }
        tabs[0]->setToggleState(true, juce::dontSendNotification); tabs[0]->setTooltip(description(ctx.type));
        keys = std::make_unique<Keys>(ctx); addAndMakeVisible(*keys);
    }
    head = std::make_unique<Header>(*this);
    view.setViewedComponent(body.get(), false); view.setScrollBarsShown(true, false); addAndMakeVisible(view);
    setSize(juce::jlimit(ctx.isCh ? 340 : 520, 640, l.width), 100); refresh(); layoutContent();
}
int PluginView::contentHeight() const { auto* b = page ? chan.get() : body.get(); return b->place(getWidth(), false); }
void PluginView::layoutContent() {
    const int top = ctx.isCh ? 30 : 0, bottom = ctx.isCh ? 64 : 0; const int want = std::min(maxH, top + contentHeight() + bottom);
    if (want != getHeight()) setSize(getWidth(), want); else resized();
}
void PluginView::resized() {
    if (!body) return; auto r = getLocalBounds();
    if (ctx.isCh) { auto t = r.removeFromTop(30).reduced(6, 3); for (auto& b : tabs) { b->setBounds(t.removeFromLeft(b->idealWidth() + 4)); t.removeFromLeft(4); } keys->setBounds(r.removeFromBottom(64)); }
    view.setBounds(r); auto* b = page ? chan.get() : body.get(); int w = r.getWidth(); if (b->place(w, false) > r.getHeight()) w -= view.getScrollBarThickness();
    b->setSize(w, std::max(b->place(w, false), 1));
}
void PluginView::parentHierarchyChanged() {
    auto* top = getTopLevelComponent(); if (top == this || !top->getHeight()) return;
    const int m = juce::jlimit(240, 780, top->getHeight() - 90); if (m != maxH) { maxH = m; layoutContent(); }
}
void PluginView::paint(juce::Graphics& g) { g.fillAll(col::panel); if (ctx.isCh) { g.setColour(col::line); g.fillRect(0, 29, getWidth(), 1); if (auto* c = ctx.channel()) { g.setColour(hex(c->color)); g.fillRect(0, 0, getWidth(), 2); } } }
void PluginView::showTab(int i) {
    if (!ctx.isCh) return; page = i; for (int k = 0; k < 2; k++) tabs[(size_t)k]->setToggleState(k == i, juce::dontSendNotification);
    view.setViewedComponent(i ? chan.get() : body.get(), false); refresh(); layoutContent();
}
void PluginView::refresh() {
    // gone, or another instrument in the same channel: nothing of this window may touch it (until an undo brings it back)
    const bool mine = ctx.alive(); view.setVisible(mine); if (head) head->setVisible(mine); if (keys) keys->setVisible(mine); for (auto& t : tabs) t->setVisible(mine);
    if (!mine) return;
    if (auto* c = ctx.channel()) setName(c->name == ctx.def->name ? str(c->name) : str(c->name) + " · "_u + str(ctx.def->name));
    else setName(str(ctx.def->name));
    (page ? chan.get() : body.get())->refresh(); if (head) head->refresh(); if (keys) keys->repaint();
}
void PluginView::changed(uint32_t w) { if (!(w & (Channels | Mixer | Params | Samples | Autos | Whole | Patterns))) return; followUndo(); refresh(); if (getParentComponent()) getParentComponent()->repaint(0, 0, getParentWidth(), 28); }
bool PluginView::visibleOnScreen() const {
    for (const juce::Component* k = this; k; k = k->getParentComponent()) { if (!k->isVisible()) return false; if (auto* peer = k->isOnDesktop() ? k->getPeer() : nullptr; peer && peer->isMinimised()) return false; }
    return true;
}
void PluginView::liveFrame() {
    if (liveGraphs.empty() || page || !visibleOnScreen()) return;
    const double now = juce::Time::getMillisecondCounterHiRes(); const float dt = (float)juce::jlimit(.001, .1, (now - lastFrame) / 1000); lastFrame = now;
    for (auto* g : liveGraphs) if (g->live(dt)) g->repaint();
}
void PluginView::frame(double, bool playing) {
    if (!ctx.alive()) return;
    liveFrame();
    if (!playing && shown.empty()) return;
    bool moved = false; const size_t n = ctx.def->params.size();
    if (!playing) { shown.clear(); refresh(); return; }
    if (shown.size() != n) { shown.assign(n, 0); for (size_t i = 0; i < n; i++) shown[i] = ctx.val(ctx.def->params[i].id); }
    if (s.ui.song && !s.p().autos.empty()) for (size_t i = 0; i < n; i++) { const float x = ctx.get(ctx.def->params[i].id); if (std::abs(x - shown[i]) > 1e-5f * (1 + std::abs(x))) { shown[i] = x; moved = true; } }
    if (moved) refresh(); else if (head && head->mix) head->mix->refresh();
}
bool PluginView::key(const juce::KeyPress& k) { if (k == juce::KeyPress::pageUpKey) return stepPreset(-1), true; if (k == juce::KeyPress::pageDownKey) return stepPreset(1), true; return false; }

// ---------------------------------------------------------------- presets
int PluginView::presetCount() const { return (int)(ctx.def->presets.size() + ownPresets(*ctx.def, &s).size()); }
/** own presets are remembered by name, so deleting an earlier one does not move the choice */
int PluginView::presetIndex() const {
    if (choice.own.isEmpty()) return choice.factory;
    const auto own = ownPresets(*ctx.def, &s); for (size_t i = 0; i < own.size(); i++) if (own[i].name == choice.own) return (int)(ctx.def->presets.size() + i);
    return -1;
}
juce::String PluginView::presetName() const {
    const int i = presetIndex(), n = (int)ctx.def->presets.size();
    return i >= n ? choice.own : i >= 0 ? str(ctx.def->presets[(size_t)i].name) : juce::String("Preset");
}
PluginView::Sound PluginView::sound() const {
    Sound r; if (auto* c = ctx.channel()) r = { c->params, c->data }; else if (auto* f = ctx.fx()) r = { f->params, f->data }; return r;
}
/** undo and redo of a preset change also bring back its name */
void PluginView::followUndo() {
    if (applying || steps.empty()) return; const auto now = sound();
    if (at > 0 && now == steps[at - 1].before && !(now == steps[at - 1].after)) choice = steps[--at].from;
    else if (at < steps.size() && now == steps[at].after && !(now == steps[at].before)) choice = steps[at++].to;
}
void PluginView::applyPreset(int i) {
    const int n = (int)ctx.def->presets.size(); tk::Preset q; q.name = "Init"; Choice to;
    if (i >= 0 && i < n) { q = ctx.def->presets[(size_t)i]; to.factory = i; }
    else if (i >= n) { const auto own = ownPresets(*ctx.def, &s); if (i - n >= (int)own.size()) return; q = own[(size_t)(i - n)].preset; to.own = own[(size_t)(i - n)].name; }
    if (!ctx.alive()) return;
    Step step { choice, to, sound(), {} }; applying = true;
    ctx.apply("Preset " + str(q.name), [&](tk::Project&, tk::PChannel* c, tk::PFx* f) { if (c) tk::ops::applyPreset(*c, *ctx.def, q); else tk::ops::applyPreset(*f, *ctx.def, q); });
    applying = false; choice = to; step.after = sound(); steps.resize(at); steps.push_back(std::move(step)); at = steps.size();
    head->refresh();
}
void PluginView::stepPreset(int d) { const int n = presetCount(), cur = presetIndex(); if (n) applyPreset(cur < 0 ? (d > 0 ? 0 : n - 1) : (cur + d + n) % n); }
bool PluginView::hasOwnPreset(const juce::String& name) const { for (auto& p : ownPresets(*ctx.def, &s)) if (p.name == name.trim()) return true; return false; }
bool PluginView::savePreset(const juce::String& name) {
    const auto n = name.trim(); if (n.isEmpty() || !ctx.alive()) return false;
    auto all = readAll(&s); const juce::Identifier type(str(ctx.def->id)); juce::Array<juce::var> list; if (auto* a = all.getProperty(type, {}).getArray()) list = *a;
    auto* o = new juce::DynamicObject; auto* ps = new juce::DynamicObject; for (auto& p : ctx.def->params) ps->setProperty(juce::Identifier(str(p.id)), ctx.val(p.id));
    o->setProperty("name", n); o->setProperty("params", juce::var(ps)); o->setProperty("data", str(ctx.isCh ? ctx.channel()->data : ctx.fx()->data));
    int at_ = -1; for (int i = 0; i < list.size(); i++) if (list[i]["name"].toString() == n) at_ = i;
    if (at_ < 0) list.add(juce::var(o)); else list.set(at_, juce::var(o));
    all.getDynamicObject()->setProperty(type, list);
    if (!writeAll(all)) { s.toast("Das Preset ließ sich nicht speichern."_u); return false; }
    choice = { -1, n }; head->refresh(); s.toast("Preset „"_u + n + "“ gespeichert"_u); return true;
}
void PluginView::askToSave() {
    ask("Preset speichern", presetIndex() < 0 ? str(ctx.def->name) : presetName(), [this, w = std::weak_ptr<int>(ctx.token)](juce::String t) {
        if (w.expired() || t.trim().isEmpty()) return;
        if (!hasOwnPreset(t)) { savePreset(t); return; }
        sure("Preset ersetzen", "„"_u + t.trim() + "“ gibt es schon."_u, "Ersetzen", [this, w, t] { if (!w.expired()) savePreset(t); });
    });
}
void PluginView::removePreset(int i) {
    auto all = readAll(&s); const juce::Identifier type(str(ctx.def->id)); if (auto* a = all.getProperty(type, {}).getArray()) if (i >= 0 && i < a->size()) { if ((*a)[i]["name"].toString() == choice.own) choice = {}; a->remove(i); writeAll(all); head->refresh(); }
}
void PluginView::randomise() {
    auto& rnd = juce::Random::getSystemRandom();
    ctx.apply("Klang variieren", [&](tk::Project&, tk::PChannel* c, tk::PFx* f) {
        auto& v = c ? c->params : f->params; v.resize(ctx.def->params.size());
        for (size_t i = 0; i < v.size(); i++) { const auto& d = ctx.def->params[i]; if (!d.options.empty() || d.id == "sc" || rnd.nextFloat() >= .5f) continue; float x = d.curve == tk::ParamDef::Exp ? v[i] * std::pow(2.f, rnd.nextFloat() - .5f) : v[i] + (rnd.nextFloat() - .5f) * .3f * (d.max - d.min); if (d.step > 0) x = std::round(x / d.step) * d.step; v[i] = juce::jlimit(d.min, d.max, x); }
    });
}
juce::PopupMenu PluginView::presetMenu() {
    Menu m; const auto own = ownPresets(*ctx.def, &s); const int n = (int)ctx.def->presets.size(), cur = presetIndex();
    std::vector<std::string> cats; for (auto& p : ctx.def->presets) if (std::find(cats.begin(), cats.end(), p.cat) == cats.end()) cats.push_back(p.cat);
    for (auto& k : cats) { Menu sub; for (int i = 0; i < n; i++) if (ctx.def->presets[(size_t)i].cat == k) sub.item(str(ctx.def->presets[(size_t)i].name), [this, i] { applyPreset(i); }, true, i == cur); if (cats.size() > 1) m.sub(k.empty() ? juce::String("Presets") : str(k), std::move(sub.m)); else m.m = std::move(sub.m); }
    if (!own.empty()) { m.sep().head("Eigene Presets"); for (int i = 0; i < (int)own.size(); i++) m.item(own[(size_t)i].name, [this, i, n] { applyPreset(n + i); }, true, n + i == cur); }
    m.sep().item("Als eigenes Preset speichern …"_u, [this] { askToSave(); });
    if (!own.empty()) { Menu sub; for (int i = 0; i < (int)own.size(); i++) sub.item(own[(size_t)i].name, [this, i] { removePreset(i); }); m.sub("Eigenes Preset löschen"_u, std::move(sub.m)); }
    m.item("Grundeinstellung", [this] { applyPreset(-1); }).item("Zufällig variieren"_u, [this] { randomise(); });
    return m.m;
}
} // namespace ui::plug
