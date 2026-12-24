#include "Base.h"

namespace ui::plug {
Ctx::Ctx(Session& x, const PluginRef& r) : s(x), ref(r), isCh(!r.channel.empty()) {
    if (isCh) { if (auto* ch = channel()) type = ch->type; def = s.instrument(type); }
    else { if (auto* f = fx()) type = f->type; def = s.effect(type); }
}
const tk::PChannel* Ctx::channel() const { const int i = isCh ? s.channel(ref.channel) : -1; return i < 0 || (!type.empty() && s.p().channels[(size_t)i].type != type) ? nullptr : &s.p().channels[(size_t)i]; }
const tk::PFx* Ctx::fx() const {
    if (isCh || ref.insert < 0 || ref.insert >= (int)s.p().inserts.size()) return nullptr;
    for (auto& f : s.p().inserts[(size_t)ref.insert].fx) if (f.id == ref.fx && !f.type.empty() && (type.empty() || f.type == type)) return &f;
    return nullptr;
}
std::string Ctx::path(const std::string& id) const { return isCh ? "ch/" + ref.channel + "/p/" + id : "mx/" + std::to_string(ref.insert) + "/fx/" + ref.fx + "/" + id; }
const tk::ParamDef& Ctx::pd(const std::string& id) const { static const tk::ParamDef none; const int i = def ? def->index(id) : -1; return i < 0 ? none : def->params[(size_t)i]; }
float Ctx::val(const std::string& id) const {
    const int i = def ? def->index(id) : -1; if (i < 0) return 0;
    const std::vector<float>* v = nullptr; if (isCh) { if (auto* ch = channel()) v = &ch->params; } else if (auto* f = fx()) v = &f->params;
    return v && i < (int)v->size() ? (*v)[(size_t)i] : def->params[(size_t)i].def;
}
float Ctx::get(const std::string& id) const { return s.playing() && s.ui.song && !s.p().autos.empty() ? s.shown(path(id)) : val(id); }
void Ctx::set(const std::string& id, float v, Session::Gesture* g) {
    if (!has(id) || !alive() || !std::isfinite(v)) return; const auto& d = pd(id);
    v = juce::jlimit(d.min, d.max, v); if (!d.options.empty()) v = std::round(v); else if (d.step > 0) v = std::round(v / d.step) * d.step;
    if (v != val(id)) s.setValue(path(id), v, g);
}
void Ctx::one(const juce::String& label, const std::function<void(Session::Gesture&)>& f) { auto g = s.gesture(label); f(*g); }
const juce::var& Ctx::data() const {
    std::string t; if (isCh) { if (auto* ch = channel()) t = ch->data; } else if (auto* f = fx()) t = f->data;
    if (t.empty() || t == "{}") t = def ? def->data : std::string();
    if (!cached || t != cacheText) { cached = true; cacheText = t; cache = juce::JSON::parse(str(t)); }
    return cache;
}
juce::var copyOf(const juce::var& v) {
    if (auto* a = v.getArray()) { juce::Array<juce::var> r; for (auto& x : *a) r.add(copyOf(x)); return r; }
    if (auto* o = v.getDynamicObject()) { auto* n = new juce::DynamicObject; for (auto& p : o->getProperties()) n->setProperty(p.name, copyOf(p.value)); return n; }
    return v;
}
void Ctx::apply(const juce::String& label, const std::function<void(tk::Project&, tk::PChannel*, tk::PFx*)>& f) {
    if (!alive()) return;
    s.edit(label, what(), [&](tk::Project& p) {
        if (isCh) { for (auto& ch : p.channels) if (ch.id == ref.channel) f(p, &ch, nullptr); }
        else for (auto& x : p.inserts[(size_t)ref.insert].fx) if (x.id == ref.fx) f(p, nullptr, &x);
    });
}
void Ctx::editData(const juce::String& label, const std::function<void(juce::DynamicObject&)>& f, Session::Gesture* g) {
    if (!alive()) return;
    auto v = copyOf(data()); if (!v.getDynamicObject()) v = new juce::DynamicObject;
    f(*v.getDynamicObject()); const auto text = utf8(juce::JSON::toString(v, true));
    const std::string before = isCh ? channel()->data : fx()->data; if (text == before || juce::JSON::toString(data(), true) == juce::JSON::toString(v, true)) return;
    auto change = [&](tk::Project& p) {
        if (isCh) { for (auto& ch : p.channels) if (ch.id == ref.channel) ch.data = text; }
        else for (auto& x : p.inserts[(size_t)ref.insert].fx) if (x.id == ref.fx) x.data = text;
    };
    if (g) g->add(what(), change); else s.edit(label, what(), change);
   
}
void Ctx::audition(float key, float vel) {
    if (!isCh) return; s.noteOn(ref.channel, key, vel);
    juce::Timer::callAfterDelay(350, [&s = s, ch = ref.channel, key, w = std::weak_ptr<int>(token)] { if (!w.expired()) s.noteOff(ch, key); });
}

juce::PopupMenu handleMenu(Ctx& c, const Ids& ids) {
    Menu m;
    for (auto& id : ids) {
        if (!c.has(id)) continue; const auto path = c.path(id); const auto d = c.pd(id);
        m.head(str(d.name) + "  " + c.fmt(id)).item("Zurücksetzen"_u, [&c, id, def = d.def] { c.set(id, def); });
        paramMenu(m.m, c.s, path);
    }
    return m.m;
}

Graph::Graph(Ctx& x, int h, juce::String n) : height(h), c(x), name(std::move(n)) { setMouseCursor(juce::MouseCursor::PointingHandCursor); setTitle(name); }
std::vector<Handle> Graph::list() const { return handles && c.alive() && getWidth() > 0 ? handles((float)getWidth(), (float)getHeight()) : std::vector<Handle>(); }
int Graph::pick(juce::Point<float> p) const {
    int best = -1; float bd = anywhere ? 1e9f : reach; const auto l = list();
    for (int i = 0; i < (int)l.size(); i++) { if (!l[(size_t)i].move && !menu && !picked) continue; const float d = l[(size_t)i].xOnly ? std::abs(l[(size_t)i].at.x - p.x) : l[(size_t)i].at.getDistanceFrom(p); if (d < bd) { bd = d; best = i; } }
    return best;
}
void Graph::paint(juce::Graphics& g2) {
    const auto r = getLocalBounds().toFloat(); g2.setColour(col::well); g2.fillRoundedRectangle(r, 4);
    if (!c.alive()) return;
    { juce::Graphics::ScopedSaveState ss(g2); g2.reduceClipRegion(getLocalBounds()); if (draw) draw(g2, r.getWidth(), r.getHeight()); }
    const auto l = list();
    for (int i = 0; i < (int)l.size(); i++) {
        const auto& h = l[(size_t)i]; if (h.hidden) continue; const bool on = i == hot; const float rr = h.label.isNotEmpty() ? 8.5f : h.radius + (on ? 1.5f : 0);
        if (on) { g2.setColour(h.colour.withAlpha(.25f)); g2.fillEllipse(juce::Rectangle<float>(2 * rr + 9, 2 * rr + 9).withCentre(h.at)); }
        g2.setColour(on || h.label.isNotEmpty() ? h.colour : col::panel); g2.fillEllipse(juce::Rectangle<float>(2 * rr, 2 * rr).withCentre(h.at));
        g2.setColour(h.label.isNotEmpty() ? col::well : h.colour); g2.drawEllipse(juce::Rectangle<float>(2 * rr, 2 * rr).withCentre(h.at), 2.f);
        if (h.label.isNotEmpty()) { g2.setColour(col::well); g2.setFont(cond(11, true)); g2.drawText(h.label, juce::Rectangle<float>(2 * rr, 2 * rr).withCentre(h.at), juce::Justification::centred, false); }
    }
}
void Graph::tell(const Ids& ids) { juce::StringArray t; for (auto& id : ids) if (c.has(id)) t.add(str(c.pd(id).name) + ": " + c.fmt(id)); if (!t.isEmpty()) c.s.hint(t.joinIntoString("   ")); }
juce::PopupMenu Graph::menuAtPoint(juce::Point<float> p) {
    const int h = pick(p); Menu m;
    if (menu) menu(m, h, p);
    else { const auto l = list(); Ids ids; if (h >= 0) ids = l[(size_t)h].ids; else for (auto& x : l) for (auto& id : x.ids) if (std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id); return handleMenu(c, ids); }
    return m.m;
}
void Graph::mouseDown(const juce::MouseEvent& e) {
    if (!c.alive()) return; pos = last = e.position;
    if (onKey) grabKeyboardFocus();
    if (e.mods.isPopupMenu()) { auto m = menuAtPoint(e.position); if (m.getNumItems()) m.showMenuAsync({}); return; }
    act = pick(e.position);
    if (act >= 0) { auto l = list(); auto& h = l[(size_t)act]; hot = act; if (picked) picked(act); if (h.move) { g = c.s.gesture(name); pos = h.at.getDistanceFrom(e.position) < 26 || h.xOnly ? h.at : e.position; if (h.xOnly && std::abs(h.at.x - e.position.x) > reach) pos.x = e.position.x; if (anywhere && h.at.getDistanceFrom(e.position) >= 26) h.move(pos.x, pos.y, *g); tell(h.ids); } else act = -1; }
    else if (paintDrag) { g = c.s.gesture(name); painting = true; paintDrag(e.position, *g); }
    else if (press) press(e.position);
    repaint();
}
void Graph::mouseDrag(const juce::MouseEvent& e) {
    if (!g) return; const auto d = e.position - last; last = e.position;
    if (painting) { paintDrag(e.position, *g); repaint(); return; }
    pos += d * (e.mods.isShiftDown() ? .15f : 1.f);
    const auto l = list(); if (act < 0 || act >= (int)l.size() || !l[(size_t)act].move) return;
    l[(size_t)act].move(pos.x, pos.y, *g); tell(l[(size_t)act].ids); repaint();
}
void Graph::mouseUp(const juce::MouseEvent&) { g.reset(); act = -1; painting = false; if (released) released(); repaint(); }
void Graph::mouseMove(const juce::MouseEvent& e) { const int h = pick(e.position); if (h != hot) { hot = h; repaint(); } const auto l = list(); if (h >= 0 && h < (int)l.size()) tell(l[(size_t)h].ids); }
void Graph::mouseExit(const juce::MouseEvent&) { if (act < 0 && hot >= 0) { hot = -1; repaint(); } }
void Graph::mouseDoubleClick(const juce::MouseEvent& e) {
    if (e.mods.isPopupMenu() || !c.alive()) return; g.reset(); act = -1; const int h = pick(e.position);
    if (dbl) dbl(h, e.position);
    else if (h >= 0) { const auto ids = list()[(size_t)h].ids; c.one(name, [&](Session::Gesture& q) { for (auto& id : ids) c.set(id, c.pd(id).def, &q); }); }
    repaint();
}
void Graph::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) {
    if (!wheel || !c.alive()) { juce::Component::mouseWheelMove(e, w); return; }
    { auto q = c.s.gesture(name); wheel(pick(e.position), (w.deltaY > 0) != w.isReversed ? 1 : -1, e.position, *q); } repaint();
}

void grid(juce::Graphics& g, float w, float h, int nx, int ny) { g.setColour(juce::Colour(0x0effffff)); for (int i = 1; i < nx; i++) g.fillRect(std::floor(w * (float)i / (float)nx), 0.f, 1.f, h); for (int i = 1; i < ny; i++) g.fillRect(0.f, std::floor(h * (float)i / (float)ny), w, 1.f); }
void curve(juce::Graphics& g, const std::vector<juce::Point<float>>& p, juce::Colour c, float fillTo, float width) {
    if (p.size() < 2) return; juce::Path q; q.startNewSubPath(p[0]); for (size_t i = 1; i < p.size(); i++) q.lineTo(p[i]);
    if (fillTo > -1e8f) { auto f = q; f.lineTo(p.back().x, fillTo); f.lineTo(p[0].x, fillTo); f.closeSubPath(); g.setColour(c.withMultipliedAlpha(.15f)); g.fillPath(f); }
    g.setColour(c); g.strokePath(q, juce::PathStrokeType(width, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}
void fn(juce::Graphics& g, float w, juce::Colour c, const std::function<float(float)>& y, float fillTo, float width, float step) { std::vector<juce::Point<float>> p; for (float x = 0; x < w; x += step) p.push_back({ x, y(x) }); p.push_back({ w, y(w) }); curve(g, p, c, fillTo, width); }
void label(juce::Graphics& g, const juce::String& t, float x, float y, juce::Colour c, juce::Justification j, float size) {
    g.setColour(c); g.setFont(cond(size)); const float w = 240, left = j.testFlags(juce::Justification::right) ? x - w : j.testFlags(juce::Justification::horizontallyCentred) ? x - w / 2 : x;
    g.drawText(t, juce::Rectangle<float>(left, y - 11, w, 14), juce::Justification(j.getOnlyHorizontalFlags() | juce::Justification::verticallyCentred), false);
}
void freqGrid(juce::Graphics& g, float w, float h, bool labels) {
    for (int f : { 50, 100, 200, 500, 1000, 2000, 5000, 10000 }) { const float x = std::floor(fx((float)f, w)); g.setColour(juce::Colour(0xff2a262d)); g.fillRect(x, 0.f, 1.f, h); if (labels && (w > 300 || (f != 50 && f != 500 && f != 5000))) label(g, f >= 1000 ? juce::String(f / 1000) + "k" : juce::String(f), x + 3, h - 5, col::ink3); }
}
void dbGrid(juce::Graphics& g, float w, float h, float lo, float hi, float step, bool labels) {
    for (float d = std::ceil(lo / step) * step; d <= hi; d += step) { const float y = std::floor(dy(d, h, lo, hi)); g.setColour(std::abs(d) < .01f ? col::line2 : juce::Colour(0xff2a262d)); g.fillRect(0.f, y, w, 1.f); if (labels && y > 10 && y < h - 16) label(g, (d > 0 ? "+" : "") + juce::String((int)d), w - 4, y - 4, col::ink3, juce::Justification::right); }
}

Cell::Cell(juce::String t, juce::Component* b, int h) : title(std::move(t)), body(b), bodyH(h) { addAndMakeVisible(*body); }
void Cell::addTool(std::unique_ptr<juce::Component> x, int w) { addAndMakeVisible(*x); tools.push_back({ std::move(x), w }); }
void Cell::setTitleControl(std::unique_ptr<juce::Component> x, int w) { titleControl = std::move(x); titleW = w; addAndMakeVisible(*titleControl); }
void Cell::paint(juce::Graphics& g) {
    g.setColour(col::panel2); g.fillRoundedRectangle(getLocalBounds().toFloat(), 5);
    if (!head()) return; auto r = getLocalBounds().removeFromTop(24).reduced(8, 0); for (auto& [t, w] : tools) r.removeFromRight(w + 4);
    const auto name = titleFn ? titleFn() : title; int used = titleW;
    if (!titleControl) { g.setColour(col::ink); g.setFont(cond(12.5f, true)); used = (int)std::ceil(juce::GlyphArrangement::getStringWidth(cond(12.5f, true), name)); g.drawText(name, r.withWidth(std::min(r.getWidth(), used + 4)), juce::Justification::centredLeft, true); }
    r.removeFromLeft(std::min(r.getWidth(), used + 10));
    if (info && r.getWidth() > 24) { g.setColour(col::ink2); g.setFont(cond(12)); g.drawText(shownInfo, r, juce::Justification::centredRight, true); }
}
void Cell::resized() {
    auto r = getLocalBounds().reduced(4); if (head()) { auto t = r.removeFromTop(20); t.translate(0, -2); if (titleControl) titleControl->setBounds(t.removeFromLeft(std::min(titleW, getWidth() / 2)).withHeight(20)); for (auto i = tools.rbegin(); i != tools.rend(); ++i) { i->first->setBounds(t.removeFromRight(i->second).withHeight(20)); t.removeFromRight(4); } r.removeFromTop(2); }
    body->setBounds(r); refresh();
}
void Cell::refresh() {
    if (info) shownInfo = info(); repaint();
    for (auto& [t, w] : tools) { refreshControl(*t); if (auto* p = dynamic_cast<Pick*>(t.get())) p->refresh(); }
    if (auto* p = dynamic_cast<Pick*>(titleControl.get())) p->refresh();
    body->repaint(); for (auto* k : body->getChildren()) k->repaint();
}

namespace { struct Caption : juce::Component { juce::String t; std::unique_ptr<juce::Component> c; Caption(juce::String x, std::unique_ptr<juce::Component> y) : t(std::move(x)), c(std::move(y)) { addAndMakeVisible(*c); } void paint(juce::Graphics& g) override { g.setColour(col::ink2); g.setFont(cond(12)); g.drawText(t, 0, 0, getWidth(), 14, juce::Justification::centredLeft, true); } void resized() override { c->setBounds(getLocalBounds().withTrimmedTop(16).withHeight(24)); } }; }
Strip& Strip::control(const std::string& id, int width) {
    if (!c.has(id)) return *this; auto x = makeControl(c.s, c.path(id)); auto* raw = x.get(); const auto name = str(c.pd(id).name);
    if (dynamic_cast<juce::ComboBox*>(raw)) return add(std::make_unique<Caption>(name, std::move(x)), width ? width : 112, 40, [raw] { refreshControl(*raw); });
    if (dynamic_cast<Knob*>(raw)) return add(std::move(x), width ? width : 56, 56, [raw] { refreshControl(*raw); });
    return add(std::move(x), width ? width : std::max(92, (int)std::ceil(juce::GlyphArrangement::getStringWidth(font(13), name)) + 22), 24, [raw] { refreshControl(*raw); });
}
Strip& Strip::add(std::unique_ptr<juce::Component> x, int w, int h, std::function<void()> f) { addAndMakeVisible(*x); items.push_back({ std::move(x), w, h, std::move(f) }); return *this; }
int Strip::place(int width, bool doIt) {
    int y = 4, x = 0, rowH = 0; size_t start = 0;
    auto flush = [&](size_t end) {
        if (doIt) { int used = 0, gaps = 0; for (size_t i = start; i < end; i++) { if (items[i].c) used += items[i].w + 8; else gaps++; } const int extra = gaps ? std::max(0, width - std::max(0, used - 8)) / gaps : 0; int cx = 0; for (size_t i = start; i < end; i++) { auto& it = items[i]; if (!it.c) { cx += extra; continue; } it.c->setBounds(cx, y + (rowH - it.h) / 2, std::min(it.w, width), it.h); cx += it.w + 8; } }
        y += rowH + 6; rowH = 0; start = end; x = 0;
    };
    for (size_t i = 0; i < items.size(); i++) { auto& it = items[i]; if (!it.c) continue; if (x && x + it.w > width) flush(i); x += it.w + 8; rowH = std::max(rowH, it.h); }
    flush(items.size()); return y;
}
int Strip::heightFor(int w) { return place(w, false); }
void Strip::resized() { place(getWidth(), true); }
void Strip::refresh() { for (auto& i : items) { if (i.refresh) i.refresh(); if (auto* p = dynamic_cast<Pick*>(i.c.get())) p->refresh(); if (i.c) i.c->repaint(); } }

Pick::Pick(std::function<juce::String()> t, std::function<void(Menu&)> f) : Button({}), text(std::move(t)), fill(std::move(f)) { setWantsKeyboardFocus(false); setTitle(text()); }
juce::PopupMenu Pick::build() const { Menu m; fill(m); return m.m; }
void Pick::clicked() { Menu m; fill(m); m.show(this); }
void Pick::paintButton(juce::Graphics& g, bool over, bool) {
    const auto r = getLocalBounds().toFloat(); g.setColour(accent ? col::acc : over ? col::btnHi : col::btn); g.fillRoundedRectangle(r, 4); const auto ink = accent ? col::accInk : col::ink;
    g.setColour(ink); g.setFont(font(12.5f)); g.drawText(text(), r.withTrimmedLeft(8).withTrimmedRight(18), juce::Justification::centredLeft, true); icon(g, "down", { r.getRight() - 17, r.getCentreY() - 6, 12, 12 }, ink);
}

Chips::Chips(Ctx& x, std::string i) : c(x), id(std::move(i)) {
    const auto& d = c.pd(id); for (int k = 0; k < (int)d.options.size(); k++) { auto* q = b.add(new juce::TextButton(str(d.options[(size_t)k]))); q->setWantsKeyboardFocus(false); q->onClick = [this, k] { select(k); }; addAndMakeVisible(q); } refresh();
}
void Chips::select(int k) { if (picked) picked(k); else c.set(id, (float)k); refresh(); }
int Chips::place(int width, bool doIt) { int x = 0, y = 0; for (auto* q : b) { const int w = (int)std::ceil(juce::GlyphArrangement::getStringWidth(font(13), q->getButtonText())) + 22; if (x && x + w > width) { x = 0; y += 28; } if (doIt) q->setBounds(x, y, w, 24); x += w + 4; } return y + 26; }
int Chips::heightFor(int w) { return place(w, false); }
void Chips::resized() { place(getWidth(), true); }
void Chips::refresh() { const int v = c.index(id); for (int i = 0; i < b.size(); i++) b[i]->setToggleState(i == v, juce::dontSendNotification); }

const std::vector<Builtin>& builtins() {
    static std::vector<Builtin> list; static std::string from;
    if (from != tk::assetsDir()) { from = tk::assetsDir(); list.clear(); const auto v = juce::JSON::parse(juce::File(str(from)).getChildFile("samples/index.json")); if (auto* a = v.getArray()) for (auto& x : *a) list.push_back({ utf8(x["id"].toString()), utf8(x["name"].toString()), utf8(x["cat"].toString()), (int)x["bpm"], (int)x["bars"] }); }
    return list;
}
juce::String sampleName(Ctx& c, const std::string& id) {
    if (id.empty()) return "Kein Sample"; for (auto& b : builtins()) if (b.id == id) return str(b.name);
    const auto x = c.s.p().sample(id); return x ? str(x->name) : juce::String("Sample fehlt");
}
void sampleMenu(Menu& m, Ctx& c, const std::string& cur, std::function<void(std::string)> pick) {
    m.item("Datei laden …"_u, [&c, pick, w = std::weak_ptr<int>(c.token)] {
        auto ch = std::make_shared<juce::FileChooser>("Sample laden", juce::File(), "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3;*.m4a");
        ch->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [&c, pick, ch, w](const juce::FileChooser& f) { if (w.expired() || f.getResult() == juce::File()) return; const auto id = c.s.importAudio(f.getResult()); if (!id.empty()) pick(id); });
    }).sep();
    if (!c.s.p().samples.empty()) { juce::PopupMenu sub; for (auto& [id, x] : c.s.p().samples) sub.addItem(str(x->name), true, id == cur, [pick, id = id] { pick(id); }); m.sub("Eigene Samples", std::move(sub)); }
    std::vector<std::string> cats; for (auto& b : builtins()) if (std::find(cats.begin(), cats.end(), b.cat) == cats.end()) cats.push_back(b.cat);
    for (auto& k : cats) { juce::PopupMenu sub; for (auto& b : builtins()) if (b.cat == k) sub.addItem(str(b.name), true, b.id == cur, [pick, id = b.id] { pick(id); }); m.sub(str(k), std::move(sub)); }
}
} // namespace ui::plug
