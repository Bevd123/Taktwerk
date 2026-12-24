#include "RackParts.h"
#include "SampleEditor.h"
namespace ui::rack {
namespace {
std::vector<tk::PNote> clipboard;                                              // copied notes of one channel
const char* const kOrder[] = { "sampler", "drumpad", "drumsynth", "slicer", "triosc", "supersaw", "wavetable", "fm", "acid", "subbass", "pluck", "keys", "organ", "granular" };   // registry order of the web version
/** instrument entries grouped by category, in registry order */
void instrumentItems(Menu& m, Session& s, const std::function<void(std::string)>& run) {
    std::vector<const tk::ModuleDef*> l; for (auto* id : kOrder) if (auto* d = s.instrument(id)) l.push_back(d);
    for (auto& [id, d] : tk::Defs::get().instruments) if (std::find(std::begin(kOrder), std::end(kOrder), id) == std::end(kOrder)) l.push_back(&d);
    std::vector<std::string> cats; for (auto* d : l) if (std::find(cats.begin(), cats.end(), d->cat) == cats.end()) cats.push_back(d->cat);
    for (auto& c : cats) { m.head(c.empty() ? juce::String("Weitere") : str(c)); for (auto* d : l) if (d->cat == c) m.item(str(d->name), [run, id = d->id] { run(id); }); }
}
juce::String withSample(const std::string& data, const std::string& sample) {
    auto v = juce::JSON::parse(str(data)); if (!v.isObject()) v = juce::var(new juce::DynamicObject()); v.getDynamicObject()->setProperty("sample", str(sample)); return juce::JSON::toString(v, true);
}
bool isAudio(const juce::String& f) { return juce::File(f).hasFileExtension("wav;mp3;ogg;flac;m4a;aac;aif;aiff") && !tk::isStemFile(utf8(juce::File(f).getFileName())); }
std::string nextName(const std::string& name, const std::vector<std::string>& all) {
    auto base = str(name); const auto tail = base.fromLastOccurrenceOf(" ", false, false).trimCharactersAtStart("#");
    if (base.containsChar(' ') && tail.isNotEmpty() && tail.containsOnly("0123456789")) base = base.upToLastOccurrenceOf(" ", false, false);
    for (int i = 2;; i++) { const auto x = utf8(base + " " + juce::String(i)); if (std::find(all.begin(), all.end(), x) == all.end()) return x; }
}
struct PatButton : juce::Button {
    juce::Colour colour; PatButton() : Button("") { setWantsKeyboardFocus(false); setTooltip("Pattern wählen (Rechtsklick: Menü)"_u); setTitle("Pattern wählen"_u); }
    void paintButton(juce::Graphics& g, bool over, bool) override { g.setColour(over ? col::btnHi : col::well); g.fillRoundedRectangle(getLocalBounds().toFloat(), 4); g.setColour(colour); g.fillRoundedRectangle(8, (float)getHeight() / 2 - 4.5f, 9, 9, 2); g.setColour(col::ink); g.setFont(font(13)); g.drawText(getButtonText(), 23, 0, getWidth() - 27, getHeight(), juce::Justification::centredLeft, true); }
    void mouseDown(const juce::MouseEvent& e) override { if (e.mods.isPopupMenu()) { if (onClick) onClick(); return; } Button::mouseDown(e); }
};
}

/** the scrolled list of channel rows with the drop markers */
struct RackView::Content : juce::Component {
    RackView& r; explicit Content(RackView& v) : r(v) {}
    int stepsWidth() const { return std::max(0, getWidth() - r.lw); }
    void paint(juce::Graphics& g) override {
        g.fillAll(col::panel);
        if (!r.rows.empty()) return; const int cy = std::max(80, getHeight() / 2);
        g.setColour(col::ink); g.setFont(font(14)); g.drawText("Noch keine Channels.", 8, cy - 46, getWidth() - 16, 20, juce::Justification::centred, true);
        g.setColour(col::ink3); g.drawFittedText("Wähle ein Instrument oder ziehe einen Sound aus dem Browser hierher."_u, 8, cy - 24, getWidth() - 16, 36, juce::Justification::centred, 2);
    }
    void paintOverChildren(juce::Graphics& g) override {
        const auto d = r.drop; if (!d.on) return; g.setColour(col::acc);
        if (d.row < 0) { g.drawRoundedRectangle(juce::Rectangle<int>(0, 3 + (int)r.rows.size() * kRowH, getWidth(), getHeight() - 3 - (int)r.rows.size() * kRowH).reduced(4).toFloat(), 6, 2); return; }
        const auto b = r.rows[(size_t)d.row]->getBounds();
        if (d.side == 0) g.drawRoundedRectangle(r.rows[(size_t)d.row]->zone(Row::Name).translated(0, b.getY()).toFloat().expanded(1), 5, 2); else g.fillRect(0, d.side < 0 ? b.getY() - 1 : b.getBottom() - 1, getWidth(), 3);
    }
    void mouseDown(const juce::MouseEvent& e) override { if (e.mods.isPopupMenu()) r.addMenu().show(); }
};

struct RackView::Bar : juce::Component {
    RackView& r; Btn prev, next, plus, graph, strip, pageL, pageR, add; PatButton pat; juce::ComboBox len; Knob swing; juce::Label swingText, pageText; std::vector<int> lengths;
    explicit Bar(RackView& v) : r(v),
        prev("left", "", "Vorheriges Pattern", [&v] { v.stepPattern(-1); }), next("right", "", "Nächstes Pattern"_u, [&v] { v.stepPattern(1); }), plus("plus", "", "Neues Pattern", [&v] { v.addPattern(false); }),
        graph("auto", "", "Graph-Editor: Velocity, Pan, Pitch und Shift je Step", [&v] { v.setGraph(!v.graphOn); }), strip("gear", "", "Regler ein- oder ausblenden", [&v] { v.setStrip(!v.stripOn); }),
        pageL("left", "", "Vorherige Steps", [&v] { v.setScrollX((std::round(v.off / (v.sw * 16)) - 1) * v.sw * 16); }), pageR("right", "", "Nächste Steps"_u, [&v] { v.setScrollX((std::round(v.off / (v.sw * 16)) + 1) * v.sw * 16); }),
        add("plus", "Channel", "Channel hinzufügen"_u, [this] { r.addMenu().show(&add); }), swing(v.s, "swing", "") {
        for (auto* b : { &prev, &next, &plus, &graph, &strip, &pageL, &pageR }) { b->ghost = true; addAndMakeVisible(b); }
        pat.onClick = [this] { r.patternMenu().show(&pat); }; len.setTooltip("Patternlänge"_u); len.setTitle("Patternlänge"_u); len.setWantsKeyboardFocus(false); len.onChange = [this] { const int i = len.getSelectedId() - 1; if (i >= 0 && i < (int)lengths.size()) r.setLength(lengths[(size_t)i]); };
        swingText.setText("Swing", juce::dontSendNotification); swingText.setFont(font(13)); swingText.setColour(juce::Label::textColourId, col::ink2); swing.setTitle("Swing");
        pageText.setFont(font(12)); pageText.setColour(juce::Label::textColourId, col::ink3); pageText.setJustificationType(juce::Justification::centred);
        for (auto* c : std::initializer_list<juce::Component*> { &pat, &len, &swing, &swingText, &pageText, &add }) addAndMakeVisible(c);
    }
    void sync() {
        const auto& p = r.s.p(); const int q = r.s.curPattern(); if (q < 0) return; const auto& pp = p.patterns[(size_t)q];
        if (pat.getButtonText() != str(pp.name) || pat.colour != hex(pp.color, col::acc)) { pat.setButtonText(str(pp.name)); pat.colour = hex(pp.color, col::acc); pat.repaint(); }
        const double bar = p.barTicks(); const int per = (int)(bar / tk::kStep), bars = juce::roundToInt(pp.len / bar);
        std::vector<int> l { 0, 1, 2, 3, 4 }; if (std::find(l.begin(), l.end(), bars) == l.end()) l.push_back(bars);
        if (l != lengths || len.getItemText(1) != juce::String(per) + " Steps") { lengths = l; len.clear(juce::dontSendNotification); for (size_t i = 0; i < l.size(); i++) len.addItem(l[i] ? juce::String(l[i] * per) + " Steps" : juce::String("Auto"), (int)i + 1); }
        len.setSelectedId((int)(std::find(lengths.begin(), lengths.end(), bars) - lengths.begin()) + 1, juce::dontSendNotification); swing.refresh();
    }
    void page() {
        const bool over = (float)r.nSteps * r.sw > (float)(r.getWidth() - r.lw) + 6 && getWidth() >= 540; for (auto* c : std::initializer_list<juce::Component*> { &pageL, &pageR, &pageText }) c->setVisible(over); if (!over) return;
        const int a = (int)std::floor(r.off / r.sw + .3f) + 1; pageText.setText(juce::String(a) + "–"_u + juce::String(std::min(r.nSteps, a + (int)((float)r.content->stepsWidth() / r.sw) - 1)), juce::dontSendNotification);
    }
    void resized() override;
    void paint(juce::Graphics& g) override { g.fillAll(col::panel); g.setColour(col::line); g.fillRect(0, getHeight() - 1, getWidth(), 1); }
};

void RackView::Bar::resized() {
    const int w = getWidth(), h = 26, y = (getHeight() - h) / 2 - 0; const bool small = w < 540; int x = 4;
    auto put = [&](juce::Component& c, int width, int gap = 2) { c.setBounds(x, y, width, h); x += width + gap; };
    put(prev, small ? 20 : 24); put(pat, small ? std::max(60, std::min(100, w - 300)) : std::min(170, std::max(104, w / 6))); put(next, small ? 20 : 24); put(plus, small ? 22 : 24, small ? 2 : 10);
    put(len, small ? 76 : 96, small ? 2 : 8); put(swing, 26, small ? 2 : 4); swingText.setVisible(!small); if (!small) put(swingText, 46, 10);
    put(graph, small ? 24 : 28); strip.setVisible(small); if (small) put(strip, 24);
    add.setButtonText(small ? juce::String() : juce::String("Channel")); const int aw = small ? 28 : add.idealWidth() + 6; add.setBounds(w - aw - 4, y, aw, h);
    pageL.setBounds(x + 8, y, 22, h); pageText.setBounds(x + 30, y, 54, h); pageR.setBounds(x + 84, y, 22, h);
}

RackView::RackView(Session& session) : View(session) {
    setName("Channel Rack"); setTitle("Channel Rack");
    bar = std::make_unique<Bar>(*this); content = std::make_unique<Content>(*this); vp = std::make_unique<juce::Viewport>(); graph = std::make_unique<Graph>(*this); hbar = std::make_unique<juce::ScrollBar>(false);
    vp->setViewedComponent(content.get(), false); vp->setScrollBarsShown(true, false); vp->setScrollBarThickness(11); vp->setWantsKeyboardFocus(false); hbar->setAutoHide(false); hbar->addListener(this);
    emptyAdd = std::make_unique<Btn>("plus", "Channel hinzufügen"_u, "Channel hinzufügen"_u, [this] { addMenu().show(emptyAdd.get()); }); content->addChildComponent(*emptyAdd);
    addAndMakeVisible(*bar); addAndMakeVisible(*vp); addChildComponent(*graph); addChildComponent(*hbar);
    live.reserve(128); sync();
}
RackView::~RackView() { arp.reset(); rows.clear(); vp->setViewedComponent(nullptr, false); }
void RackView::paint(juce::Graphics& g) { g.fillAll(col::panel); }
std::string RackView::channelAt(int i) const { return i >= 0 && i < (int)s.p().channels.size() ? s.p().channels[(size_t)i].id : std::string(); }

void RackView::syncRows() {
    const auto& ch = s.p().channels; bool same = rows.size() == ch.size(); for (size_t i = 0; same && i < ch.size(); i++) same = rows[i]->id == ch[i].id;
    if (!same) {
        std::map<std::string, std::unique_ptr<Row>> old; for (auto& row : rows) { auto key = row->id; old[key] = std::move(row); } rows.clear();
        for (auto& c : ch) { auto i = old.find(c.id); if (i != old.end() && i->second) rows.push_back(std::move(i->second)); else { rows.push_back(std::make_unique<Row>(*this, c.id)); content->addAndMakeVisible(*rows.back()); } }
        drop = {};
    }
    for (auto& row : rows) row->sync();
}
void RackView::sync() { syncRows(); bar->sync(); if (arp) { if (s.channel(arp->id) < 0) closeArp(); else arp->refresh(); } layout(); }

void RackView::changed(uint32_t what) {
    if (what & (Whole | Channels | Patterns | Mixer | Samples | State)) { if ((what & Whole) || playStep >= (int)nSteps) playStep = -1; sync(); graph->sync(); return; }
    if (what & Notes) { for (auto& row : rows) row->sync(); layout(); graph->repaint(); }
    if (what & (Params | Autos | Transport)) { for (auto& row : rows) row->refreshKnobs(); bar->swing.refresh(); if (arp) arp->refresh(); }
}

void RackView::resized() { layout(); }
void RackView::layout() {
    const int W = getWidth(), H = getHeight(); if (W <= 0 || H <= 0) return; const int q = s.curPattern(); if (q < 0) return;
    const bool wasNarrow = narrow; narrow = W < 540; const bool strip = !narrow || stripOn;
    const int oldLw = lw, oldN = nSteps; const float oldSw = sw, oldOff = off;
    lw = narrow ? (strip ? 232 : 136) : W < 760 ? 252 : 282;
    nSteps = hold ? hold : std::max(1, (int)std::lround(s.p().patLen(s.p().patterns[(size_t)q]) / tk::kStep));
    const bool g = graphOn && !rows.empty(); const int gh = g ? std::min(kGraphH, std::max(0, H - kBarH - kRowH - 11)) : 0;
    const int listH = 3 + (int)rows.size() * kRowH + kRowH; const bool vbar = listH > H - kBarH - gh; const int avail = W - lw - 3 - (vbar ? 11 : 0);
    sw = (float)avail / (float)nSteps >= 20 ? std::min(38.f, (float)avail / (float)nSteps) : juce::jlimit(20.f, 32.f, (float)avail / (float)std::max(1, (int)std::lround((double)avail / 26 / 4)) / 4);
    sw = juce::jlimit(14.f, 96.f, sw * zoom);
    const bool over = (float)nSteps * sw > (float)avail + 3; off = over ? juce::jlimit(0.f, (float)nSteps * sw - (float)avail, off) : 0;
    const int hh = over ? 11 : 0;
    bar->setBounds(0, 0, W, kBarH); vp->setBounds(0, kBarH, W, std::max(0, H - kBarH - gh - hh));
    hbar->setVisible(over); hbar->setBounds(lw, H - gh - hh, W - lw, hh);
    if (over) { hbar->setRangeLimits({ 0.0, (double)nSteps * sw }, juce::dontSendNotification); hbar->setCurrentRange({ (double)off, (double)off + avail }, juce::dontSendNotification); }
    graph->setVisible(g); graph->setBounds(0, H - gh, W - (vbar ? 11 : 0), gh);
    const int cw = W - (vbar ? 11 : 0); content->setSize(cw, std::max(vp->getHeight(), listH));
    for (size_t i = 0; i < rows.size(); i++) { rows[i]->setBounds(0, 3 + (int)i * kRowH, cw, kRowH); if (wasNarrow != narrow || oldLw != lw) rows[i]->place(); }
    emptyAdd->setVisible(rows.empty()); emptyAdd->setBounds(cw / 2 - 90, std::max(80, content->getHeight() / 2) + 20, 180, 30);
    if (oldSw != sw || oldOff != off || oldN != nSteps || oldLw != lw) { content->repaint(); graph->repaint(); }
    if (oldLw != lw) graph->resized();
    bar->graph.setToggleState(graphOn, juce::dontSendNotification); bar->strip.setToggleState(stripOn, juce::dontSendNotification); bar->page();
    if (arp) { const bool low = H - 8 < kArpH; const int w = std::min(low ? 480 : 360, W - 8), h = std::min(kArpH - (low ? 90 : 0), H - 8); arp->setBounds((W - w) / 2, std::max(4, (H - h) / 2), w, h); }
}
void RackView::setScrollX(float x) { const float max = std::max(0.f, (float)nSteps * sw - (float)(content->getWidth() - lw) + 3); x = juce::jlimit(0.f, max, x); if (x == off) return; off = x; hbar->setCurrentRangeStart(off, juce::dontSendNotification); content->repaint(); graph->repaint(); bar->page(); }
void RackView::scrollBarMoved(juce::ScrollBar*, double start) { setScrollX((float)start); }
void RackView::zoomAt(float x, float factor) { const float at = (off + x) / sw; const float old = sw; zoom = juce::jlimit(.5f, 3.f, zoom * factor); layout(); if (sw != old) setScrollX(at * sw - x); }
void RackView::showStep(int i) { const float x = (float)i * sw, w = (float)content->stepsWidth(); if (x < off) setScrollX(x); else if (x + sw > off + w) setScrollX(x + sw - w + 3); }
void RackView::scrollToChannel(int i) { const int y = 3 + i * kRowH, top = vp->getViewPositionY(); if (y < top) vp->setViewPosition(0, std::max(0, y - 3)); else if (y + kRowH > top + vp->getHeight()) vp->setViewPosition(0, y + kRowH - vp->getHeight()); }
juce::Rectangle<int> RackView::rowBounds(int i) const { return i >= 0 && i < (int)rows.size() ? getLocalArea(content.get(), rows[(size_t)i]->getBounds()) : juce::Rectangle<int>(); }
juce::Rectangle<int> RackView::graphArea() const { return graph->isVisible() ? graph->getBounds() : juce::Rectangle<int>(); }
juce::Rectangle<int> RackView::scrollArea() const { return vp->getBounds(); }
void RackView::setGraph(bool b) { graphOn = b; layout(); graph->sync(); }
void RackView::setGraphProperty(int i) { prop = juce::jlimit(0, 3, i); graph->sync(); }
void RackView::setStrip(bool b) { stripOn = b; layout(); for (auto& row : rows) row->place(); content->repaint(); }

// ---------- channel commands ----------
void RackView::select(const std::string& id) { if (s.ui.channel == id || s.channel(id) < 0) return; s.ui.channel = id; s.uiChanged(); }
std::string RackView::addChannel(const std::string& type, int at, int preset) {
    const auto* d = s.instrument(type); if (!d) return {}; std::string id;
    s.edit("Channel hinzufügen"_u, Channels | Notes | Patterns, [&](tk::Project& p) { const int i = tk::ops::addChannel(p, type, at); auto& c = p.channels[(size_t)i]; if (preset >= 0 && preset < (int)d->presets.size()) { tk::ops::applyPreset(c, *d, d->presets[(size_t)preset]); c.name = d->presets[(size_t)preset].name; } id = c.id; });
    select(id); scrollToChannel(s.channel(id)); return id;
}
std::string RackView::addSample(const std::string& sample, int at) {
    const auto smp = s.p().sample(sample); if (!smp || !s.instrument("sampler")) return {}; std::string id;
    s.edit("Sample als Channel", Channels | Notes | Patterns, [&](tk::Project& p) { auto& c = p.channels[(size_t)tk::ops::addChannel(p, "sampler", at)]; c.name = smp->name.empty() ? std::string("Sample") : smp->name; c.data = utf8(withSample(c.data, sample)); id = c.id; });
    select(id); scrollToChannel(s.channel(id)); return id;
}
namespace {
/** keeps id, colour, mixing and notes; automation of parameters the new instrument does not have is removed */
void swapInstrument(tk::Project& p, int i, const tk::ModuleDef& d, int preset) {
    auto& c = p.channels[(size_t)i]; const auto old = tk::Defs::get().instruments.find(c.type); const bool named = old != tk::Defs::get().instruments.end() && c.name != old->second.name;
    c.type = d.id; c.params = d.defaults(); c.data = d.data;
    if (preset >= 0 && preset < (int)d.presets.size()) { tk::ops::applyPreset(c, d, d.presets[(size_t)preset]); c.name = d.presets[(size_t)preset].name; } else if (!named) c.name = d.name;
    for (int a = (int)p.autos.size(); a-- > 0;) { p.autos[(size_t)a].addr = p.resolve(p.autos[(size_t)a].target); if (p.autos[(size_t)a].addr.kind == tk::ParamAddr::None) tk::ops::removeAuto(p, a); }
}
}
void RackView::replaceInstrument(const std::string& id, const std::string& type, int preset) {
    const auto* d = s.instrument(type); const int i = s.channel(id); if (!d || i < 0) return;
    s.edit("Instrument ersetzen", Channels | Autos | Playlist, [&](tk::Project& p) { swapInstrument(p, i, *d, preset); });
}
void RackView::useSample(const std::string& id, const std::string& sample) {
    const auto smp = s.p().sample(sample); const auto* d = s.instrument("sampler"); const int i = s.channel(id); if (!smp || !d || i < 0) return;
    s.edit("Sample ersetzen", Channels | Autos | Playlist, [&](tk::Project& p) { if (p.channels[(size_t)i].type != "sampler") swapInstrument(p, i, *d, -1); auto& c = p.channels[(size_t)i]; c.name = smp->name.empty() ? c.name : smp->name; c.data = utf8(withSample(c.data, sample)); });
}
void RackView::importFiles(const juce::StringArray& files, const std::string& onto, int at) {
    std::vector<std::shared_ptr<tk::Sample>> loaded; juce::String failed;
    for (auto& f : files) {
        if (!isAudio(f)) continue;
        try { auto a = s.decode(juce::File(f)); auto smp = std::make_shared<tk::Sample>(); smp->id = tk::ops::freshId("s"); smp->name = utf8(juce::File(f).getFileNameWithoutExtension()); smp->sampleRate = a.sampleRate; const bool mono = a.l == a.r; smp->ch[0] = std::move(a.l); if (!mono) smp->ch[1] = std::move(a.r); loaded.push_back(std::move(smp)); }
        catch (const std::exception&) { failed = juce::File(f).getFileName(); }
    }
    if (failed.isNotEmpty()) s.toast("„"_u + failed + "“ lässt sich nicht lesen"_u); else if (loaded.empty()) s.toast("Das ist keine Audiodatei");
    const auto* d = s.instrument("sampler"); if (loaded.empty() || !d) return; std::string last; const int target = s.channel(onto);
    s.edit(loaded.size() > 1 ? "Samples als Channels" : "Sample als Channel", Channels | Notes | Patterns | Samples | Autos | Playlist, [&](tk::Project& p) {
        int pos = at, k = 0;
        for (auto& smp : loaded) {
            const auto sid = tk::ops::addSample(p, smp); int i = k == 0 ? target : -1;
            if (i >= 0) { if (p.channels[(size_t)i].type != "sampler") swapInstrument(p, i, *d, -1); } else { i = tk::ops::addChannel(p, "sampler", pos); if (pos >= 0) pos = i + 1; }
            auto& c = p.channels[(size_t)i]; c.name = smp->name; c.data = utf8(withSample(c.data, sid)); last = c.id; k++;
        }
    });
    select(last); scrollToChannel(s.channel(last));
}
void RackView::deleteChannel(const std::string& id) {
    const int i = s.channel(id); if (i < 0) return; const bool sel = s.ui.channel == id;
    s.edit("Channel löschen"_u, Channels | Notes | Patterns | Autos | Playlist, [&](tk::Project& p) { tk::ops::removeChannel(p, i); });
    if (sel && !s.p().channels.empty()) select(s.p().channels[0].id);
}
void RackView::cloneChannel(const std::string& id, bool withNotes) {
    const int i = s.channel(id); if (i < 0) return; std::string copy;
    s.edit("Channel klonen", Channels | Notes | Patterns, [&](tk::Project& p) {
        std::vector<std::string> names; for (auto& c : p.channels) names.push_back(c.name); const auto name = nextName(p.channels[(size_t)i].name, names);
        const int k = tk::ops::cloneChannel(p, i); p.channels[(size_t)k].name = name; copy = p.channels[(size_t)k].id; if (!withNotes) for (auto& q : p.patterns) q.notes[(size_t)k].clear();
    });
    select(copy);
}
void RackView::moveChannel(const std::string& id, int to) {
    const int i = s.channel(id); if (i < 0) return; const int k = juce::jlimit(0, (int)s.p().channels.size() - 1, to > i ? to - 1 : to); if (k == i) return;
    s.edit("Channel verschieben", Channels | Notes, [&](tk::Project& p) { tk::ops::moveChannel(p, i, k); });
}
void RackView::nudge(const std::string& id, int dir) { const int i = s.channel(id); if (i < 0) return; moveChannel(id, dir > 0 ? i + 2 : i - 1); scrollToChannel(s.channel(id)); }
void RackView::setInsert(const std::string& id, int insert) {
    const int i = s.channel(id); if (i < 0) return; const int v = juce::jlimit(0, (int)s.p().inserts.size() - 1, insert); if (v == s.p().channels[(size_t)i].insert) return;
    s.edit("Mixer-Insert", Channels | Mixer, [&](tk::Project& p) { p.channels[(size_t)i].insert = v; }); s.hint(str(s.p().channels[(size_t)i].name + " → " + s.p().inserts[(size_t)v].name));
}
void RackView::routeToFreeInsert(const std::string& id) {
    const int ci = s.channel(id); if (ci < 0) return; const auto& p = s.p(); int free = -1;
    for (int i = 1; i < (int)p.inserts.size() && free < 0; i++) {
        bool used = false; for (auto& c : p.channels) used |= c.insert == i; for (auto& c : p.clips) used |= c.type == tk::PClip::Audio && c.insert == i; for (auto& f : p.inserts[(size_t)i].fx) used |= !f.type.empty(); for (auto& m : p.inserts) used |= m.sends.count(i) > 0;
        if (!used) free = i;
    }
    if (free < 0) return s.toast("Kein freier Mixer-Insert mehr");
    s.edit("Freiem Insert zuweisen", Channels | Mixer, [&](tk::Project& q) { auto& c = q.channels[(size_t)ci]; c.insert = free; q.inserts[(size_t)free].name = c.name; q.inserts[(size_t)free].color = c.color; });
    s.toast(str(s.p().channels[(size_t)ci].name) + " läuft jetzt über Insert "_u + juce::String(free));
}
void RackView::toggleMute(const std::string& id) { const int i = s.channel(id); if (i >= 0) s.edit("Stummschalten", Channels, [&](tk::Project& p) { p.channels[(size_t)i].mute = !p.channels[(size_t)i].mute; }); }
void RackView::solo(const std::string& id) { const int i = s.channel(id); if (i >= 0) s.edit("Solo", Channels, [&](tk::Project& p) { const bool v = !p.channels[(size_t)i].solo; for (auto& c : p.channels) c.solo = false; p.channels[(size_t)i].solo = v; }); }
void RackView::rename(const std::string& id, const juce::String& name) { const int i = s.channel(id); if (i >= 0 && name.trim().isNotEmpty()) s.edit("Channel umbenennen", Channels, [&](tk::Project& p) { p.channels[(size_t)i].name = utf8(name.trim()); }); }
void RackView::setColour(const std::string& id, const std::string& colour) { const int i = s.channel(id); if (i >= 0) s.edit("Channelfarbe", Channels | Notes, [&](tk::Project& p) { p.channels[(size_t)i].color = colour; }); }
void RackView::setCut(const std::string& id, int group) { const int i = s.channel(id); if (i >= 0) s.edit("Cut-Gruppe", Channels, [&](tk::Project& p) { p.channels[(size_t)i].cut = group; }); }

// ---------- notes ----------
void RackView::setNotes(const std::string& id, const juce::String& label, const std::function<void(std::vector<tk::PNote>&, double)>& f) {
    const int c = s.channel(id), q = s.curPattern(); if (c < 0 || q < 0) return;
    s.edit(label, Notes, [&](tk::Project& p) { auto& pp = p.patterns[(size_t)q]; f(pp.notes[(size_t)c], p.patLen(pp)); nt::sortByTime(pp.notes[(size_t)c]); });
}
void RackView::fill(const std::string& id, int every, int offset) { const int n = nSteps; setNotes(id, "Steps füllen"_u, [=](auto& v, double) { v = nt::everySteps(std::max(1, every), n, offset); }); }
void RackView::clearNotes(const std::string& id) { setNotes(id, "Noten leeren", [](auto& v, double) { v.clear(); }); }
void RackView::rotate(const std::string& id, int by) { setNotes(id, "Steps drehen", [by](auto& v, double len) { v = nt::rotate(v, by * (double)tk::kStep, len); }); }
void RackView::randomise(const std::string& id, float density, uint32_t seed) { if (!seed) seed = 1 + (uint32_t)juce::Random::getSystemRandom().nextInt(1000000); const int n = nSteps; setNotes(id, "Zufällige Steps"_u, [=](auto& v, double) { v = nt::randomSteps(n, seed, density); }); }
void RackView::copyNotes(const std::string& id) { const int c = s.channel(id), q = s.curPattern(); if (c < 0 || q < 0) return; clipboard = s.p().patterns[(size_t)q].notes[(size_t)c]; s.hint(juce::String((int)clipboard.size()) + " Noten kopiert"); }
void RackView::cutNotes(const std::string& id) { copyNotes(id); setNotes(id, "Noten ausschneiden", [](auto& v, double) { v.clear(); }); }
void RackView::pasteNotes(const std::string& id) { if (!clipboard.empty()) setNotes(id, "Noten einfügen"_u, [](auto& v, double) { v = nt::copyNotes(clipboard); }); }
void RackView::toggleStep(const std::string& id, int i) { if (i >= 0) setNotes(id, "Steps", [i](auto& v, double) { steps::put(v, i, !steps::has(v, i)); }); }

// ---------- patterns ----------
void RackView::selectPattern(const std::string& id) {
    if (s.pattern(id) < 0 || s.ui.pattern == id) return; s.ui.pattern = id; s.ui.source = { tk::PClip::Pattern, id }; off = 0;
    s.flush();
    s.uiChanged();
}
void RackView::stepPattern(int dir) { const int n = (int)s.p().patterns.size(), i = s.curPattern(); if (n > 0) selectPattern(s.p().patterns[(size_t)(((i + dir) % n + n) % n)].id); }
void RackView::addPattern(bool clone) {
    const int i = s.curPattern(); std::string id;
    s.edit(clone ? "Pattern klonen" : "Neues Pattern", Patterns | Notes | Playlist, [&](tk::Project& p) {
        std::vector<std::string> names; for (auto& q : p.patterns) names.push_back(q.name);
        if (clone && i >= 0) { const auto name = nextName(p.patterns[(size_t)i].name, names); const int k = tk::ops::clonePattern(p, i); p.patterns[(size_t)k].name = name; id = p.patterns[(size_t)k].id; }
        else { int n = (int)p.patterns.size() + 1; while (std::find(names.begin(), names.end(), "Pattern " + std::to_string(n)) != names.end()) n++; id = p.patterns[(size_t)tk::ops::addPattern(p, "Pattern " + std::to_string(n))].id; }
    });
    selectPattern(id);
}
void RackView::renamePattern(const juce::String& name) { const int i = s.curPattern(); if (i >= 0 && name.trim().isNotEmpty()) s.edit("Pattern umbenennen", Patterns | Playlist, [&](tk::Project& p) { p.patterns[(size_t)i].name = utf8(name.trim()); }); }
void RackView::colourPattern(const std::string& c) { const int i = s.curPattern(); if (i >= 0) s.edit("Patternfarbe", Patterns | Playlist, [&](tk::Project& p) { p.patterns[(size_t)i].color = c; }); }
void RackView::setLength(int bars) { const int i = s.curPattern(); if (i < 0) return; const double len = bars * s.p().barTicks(); if (s.p().patterns[(size_t)i].len != len) s.edit("Patternlänge"_u, Patterns | Notes | Playlist, [&](tk::Project& p) { p.patterns[(size_t)i].len = len; }); }
void RackView::clearPattern() { const int i = s.curPattern(); if (i >= 0) s.edit("Pattern leeren", Notes, [&](tk::Project& p) { for (auto& l : p.patterns[(size_t)i].notes) l.clear(); }); }
void RackView::deletePattern(bool confirm) {
    const int i = s.curPattern(); if (i < 0) return; int used = 0; for (auto& c : s.p().clips) used += c.type == tk::PClip::Pattern && c.ref == i;
    auto run = [v = juce::Component::SafePointer<RackView>(this), id = s.ui.pattern] {
        if (!v) return; const int k = v->s.pattern(id); if (k < 0) return;
        v->s.edit("Pattern löschen"_u, Patterns | Notes | Playlist, [&](tk::Project& p) { tk::ops::removePattern(p, k); });
        v->selectPattern(v->s.p().patterns[(size_t)juce::jlimit(0, (int)v->s.p().patterns.size() - 1, k)].id); v->s.flush(); v->sync();
    };
    if (used && confirm) sure("Pattern löschen?"_u, "„"_u + str(s.p().patterns[(size_t)i].name) + "“ liegt "_u + juce::String(used) + "-mal in der Playlist. Diese Clips werden mit entfernt.", "Löschen"_u, run); else run();
}

// ---------- menus ----------
Menu RackView::addMenu() {
    Menu m; instrumentItems(m, s, [this](const std::string& t) { addChannel(t); }); m.sep();
    m.item("Audiodatei laden …"_u, [this] { chooser = std::make_unique<juce::FileChooser>("Audiodatei laden"_u, juce::File(), "*.wav;*.mp3;*.ogg;*.flac;*.m4a;*.aif;*.aiff"); chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::canSelectMultipleItems, [this](const auto& c) { juce::StringArray l; for (auto& f : c.getResults()) l.add(f.getFullPathName()); if (!l.isEmpty()) importFiles(l); }); });
    m.item("Samples im Browser", [this] { s.openView("browser"); });
    return m;
}
Menu RackView::insertMenu(const std::string& id) {
    Menu m; const int c = s.channel(id); if (c < 0) return m;
    m.item("Freiem Insert zuweisen", [this, id] { routeToFreeInsert(id); }).sep();
    for (int i = 0; i < (int)s.p().inserts.size(); i++) m.item((i ? juce::String(i) + "  " : juce::String()) + str(s.p().inserts[(size_t)i].name), [this, id, i] { setInsert(id, i); }, true, s.p().channels[(size_t)c].insert == i);
    return m;
}
Menu RackView::channelMenu(const std::string& id) {
    Menu m; const int i = s.channel(id), q = s.curPattern(); if (i < 0 || q < 0) return m; const auto& c = s.p().channels[(size_t)i]; const bool notes = !s.p().patterns[(size_t)q].notes[(size_t)i].empty();
    m.head(str(c.name)).item("Piano Roll", [this, id] { select(id); s.openView("pianoroll"); }).item("Plug-in öffnen"_u, [this, id] { select(id); s.openPlugin({ id }); });
    if (const auto sample = juce::JSON::parse(str(c.data)).getProperty("sample", {}).toString(); sample.isNotEmpty() && openSampleEditorHook && s.p().sample(utf8(sample)))
        m.item("Sample bearbeiten", [this, sample] { if (openSampleEditorHook) openSampleEditorHook(s, utf8(sample), 0); });
    m.sep();
    Menu st;
    for (int e : { 2, 4, 8 }) st.item("Alle " + juce::String(e) + " Steps füllen"_u, [this, id, e] { fill(id, e); });
    st.item("Offbeat füllen"_u, [this, id] { fill(id, 4, 2); }).item("Jeden Step füllen"_u, [this, id] { fill(id, 1); }).sep().item("Nach links drehen", [this, id] { rotate(id, -1); }, notes).item("Nach rechts drehen", [this, id] { rotate(id, 1); }, notes).sep()
      .item("Zufall, sparsam", [this, id] { randomise(id, .2f); }).item("Zufall, mittel", [this, id] { randomise(id, .4f); }).item("Zufall, dicht", [this, id] { randomise(id, .65f); });
    m.sub("Steps", st.m);
    m.item("Noten kopieren", [this, id] { copyNotes(id); }, notes, false, "Strg+C").item("Noten einfügen"_u, [this, id] { pasteNotes(id); }, !clipboard.empty(), false, "Strg+V").item("Noten leeren", [this, id] { clearNotes(id); }, notes, false, "Entf").sep();
    m.item("Umbenennen …"_u, [this, id] { const int k = s.channel(id); if (k >= 0) ask("Channel umbenennen", str(s.p().channels[(size_t)k].name), [v = juce::Component::SafePointer<RackView>(this), id](juce::String t) { if (v) v->rename(id, t); }); });
    m.colours([this, id](std::string colour) { setColour(id, colour); });
    m.item("Klonen", [this, id] { cloneChannel(id, false); }).item("Klonen mit Noten", [this, id] { cloneChannel(id, true); });
    Menu rep; instrumentItems(rep, s, [this, id](const std::string& t) { replaceInstrument(id, t); }); m.sub("Instrument ersetzen", rep.m);
    Menu pos; pos.item("Nach oben", [this, id] { nudge(id, -1); }, i > 0, false, "Alt+↑"_u).item("Nach unten", [this, id] { nudge(id, 1); }, i < (int)s.p().channels.size() - 1, false, "Alt+↓"_u); m.sub("Position", pos.m).sep();
    m.sub("Mixer-Insert", insertMenu(id).m);
    Menu cut; for (int g = 0; g <= 8; g++) { juce::StringArray with; for (auto& x : s.p().channels) if (g && x.cut == g && with.size() < 2) with.add(str(x.name)); cut.item(g ? "Gruppe " + juce::String(g) : juce::String("Keine"), [this, id, g] { setCut(id, g); }, true, c.cut == g, with.joinIntoString(", ")); }
    m.sub("Cut-Gruppe: " + (c.cut ? juce::String(c.cut) : juce::String("aus")), cut.m);
    Menu mute; mute.item("Stumm", [this, id] { toggleMute(id); }, true, c.mute); paramMenu(mute.m, s, "ch/" + id + "/on"); m.sub("Stummschalten", mute.m);   // the led's right click is solo
    m.item("Arpeggio und Echo …"_u, [this, id] { showArp(id); }).item("Solo", [this, id] { solo(id); }, true, c.solo).sep().item("Löschen"_u, [this, id] { deleteChannel(id); });
    return m;
}
Menu RackView::patternMenu() {
    Menu m; const int q = s.curPattern(); if (q < 0) return m; const auto& p = s.p(); const auto& pp = p.patterns[(size_t)q]; const double bar = p.barTicks(); const int bars = juce::roundToInt(pp.len / bar);
    for (int i = 0; i < std::min(60, (int)p.patterns.size()); i++) m.item(str(p.patterns[(size_t)i].name), [this, id = p.patterns[(size_t)i].id] { selectPattern(id); }, true, i == q);
    m.sep().item("Neues Pattern", [this] { addPattern(false); }).item("Klonen", [this] { addPattern(true); })
     .item("Umbenennen …"_u, [this] { const int k = s.curPattern(); if (k >= 0) ask("Pattern umbenennen", str(s.p().patterns[(size_t)k].name), [v = juce::Component::SafePointer<RackView>(this)](juce::String t) { if (v) v->renamePattern(t); }); });
    Menu len; for (int b : { 0, 1, 2, 3, 4, 6, 8, 12, 16, 32 }) len.item(b ? juce::String(b) + (b == 1 ? " Takt" : " Takte") : juce::String("Automatisch"), [this, b] { setLength(b); }, true, bars == b);
    m.sub("Länge: "_u + (bars ? juce::String(bars) + (bars == 1 ? " Takt" : " Takte") : juce::String("Auto")), len.m);
    Menu colour; colour.colours([this](std::string c) { colourPattern(c); }); m.sub("Farbe", colour.m);
    m.item("Pattern leeren", [this] { clearPattern(); }).item("Löschen"_u, [this] { deletePattern(); });
    return m;
}
void RackView::showArp(const std::string& id) { if (s.channel(id) < 0) return; select(id); arp = std::make_unique<ArpPanel>(*this, id); addAndMakeVisible(*arp); layout(); }
void RackView::closeArp() { arp.reset(); }
juce::Component* RackView::arpPanel() const { return arp.get(); }

// ---------- keyboard ----------
bool RackView::key(const juce::KeyPress& k) {
    const auto mods = k.getModifiers(); const int code = k.getKeyCode(); const bool ctrl = mods.isCommandDown(), alt = mods.isAltDown();
    if (arp && code == juce::KeyPress::escapeKey) { closeArp(); return true; }
    const int i = s.curChannel(), n = (int)s.p().channels.size(); if (i < 0) return false; const std::string id = s.ui.channel;
    if (code == juce::KeyPress::upKey || code == juce::KeyPress::downKey) {
        const int d = code == juce::KeyPress::upKey ? -1 : 1; if (ctrl) return false;
        if (i + d >= 0 && i + d < n) { if (alt) nudge(id, d); else { select(channelAt(i + d)); scrollToChannel(i + d); } } return true;
    }
    if ((code == juce::KeyPress::leftKey || code == juce::KeyPress::rightKey) && !ctrl) {
        cursor = juce::jlimit(0, nSteps - 1, cursor + (code == juce::KeyPress::leftKey ? -1 : 1)); showStep(cursor); rows[(size_t)i]->sync(); s.hint(str(s.p().channels[(size_t)i].name) + " · Step "_u + juce::String(cursor + 1)); return true;
    }
    if (code == juce::KeyPress::returnKey) { if (cursor < 0 || rows[(size_t)i]->isRoll()) s.openView("pianoroll"); else toggleStep(id, cursor); return true; }
    if (code == juce::KeyPress::deleteKey || code == juce::KeyPress::backspaceKey) { const int q = s.curPattern(); if (q >= 0 && !s.p().patterns[(size_t)q].notes[(size_t)i].empty()) clearNotes(id); return true; }
    if (ctrl && !mods.isShiftDown() && !alt) {
        const int c = juce::CharacterFunctions::toUpperCase((juce::juce_wchar)code);
        if (c == 'C') { copyNotes(id); return true; } if (c == 'X') { cutNotes(id); return true; } if (c == 'V') { pasteNotes(id); return true; }
    }
    return false;
}

// ---------- playback ----------
void RackView::frame(double tick, bool playing) {
    const auto& p = s.p(); const int q = s.curPattern(); if (q < 0) return; const auto& pp = p.patterns[(size_t)q];
    live.clear(); double local = -1;
    if (playing) {
        if (const auto t = nt::localTick(p, s.ui.song, q, p.patLen(pp), tick)) local = s.ui.song ? *t : std::fmod(*t, p.patLen(pp));
        if (!s.ui.song) live.emplace_back(q, local);
        else for (auto& c : p.clips) if (c.type == tk::PClip::Pattern && !c.mute && c.ref >= 0 && c.ref < (int)p.patterns.size() && tick >= c.t && tick < c.t + c.d && live.size() < live.capacity())
            if (const auto t = nt::localTick(p, true, c.ref, p.patLen(p.patterns[(size_t)c.ref]), tick)) live.emplace_back(c.ref, *t);
    }
    const int step = local < 0 ? -1 : (int)(local / tk::kStep), was = playStep; const double before = playTick; playStep = step; playTick = local;
    const auto area = vp->getViewArea(); const int first = std::max(0, (area.getY() - 3) / kRowH), last = std::min((int)rows.size(), (area.getBottom() - 3) / kRowH + 1);
    bool any = false; for (auto& c : p.channels) any |= c.solo;
    for (int i = first; i < last && i < (int)p.channels.size(); i++) {
        auto& row = *rows[(size_t)i]; const auto& c = p.channels[(size_t)i];
        if (step != was) row.stepChanged(was, step);
        if (local != before) row.headChanged(before, local);
        float v = 0;
        if (!c.mute && (!any || c.solo)) for (auto& [pi, t] : live) for (auto& n : p.patterns[(size_t)pi].notes[(size_t)i]) { if (n.t > t) break; if (!n.mute && t < n.t + std::max(n.d, (double)tk::kStep)) v = std::max(v, n.vel); }
        row.light(std::max(v, row.level() - .08f));
    }
    if (step != was) {
        if (graph->isVisible()) for (int i : { was, step }) if (i >= 0) graph->repaint((int)((float)lw + (float)i * sw - off) - 2, 0, (int)sw + 5, graph->getHeight());
        if (s.ui.follow && !hold && step >= 0 && (float)nSteps * sw > (float)content->stepsWidth() + 6) { const float x = (float)step * sw; if (x < off || x + sw > off + (float)content->stepsWidth()) setScrollX((float)(step / 16) * 16 * sw); }
    }
    if ((playing && s.ui.song && !p.autos.empty()) || (wasPlaying && !playing)) { for (int i = first; i < last; i++) rows[(size_t)i]->refreshKnobs(); bar->swing.refresh(); if (arp) arp->refresh(); }
    wasPlaying = playing;
}

// ---------- drag & drop ----------
RackView::Drop RackView::dropAt(juce::Point<int> at, bool channelDrag) const {
    Drop d; d.on = true; const auto q = content->getLocalPoint(this, at); const int i = q.y >= 3 ? (q.y - 3) / kRowH : 0;
    if (i >= (int)rows.size()) { if (channelDrag && !rows.empty()) { d.row = (int)rows.size() - 1; d.side = 1; } return d; }
    const float f = (float)(q.y - 3 - i * kRowH) / kRowH; d.row = i; d.side = channelDrag ? (f < .5f ? -1 : 1) : f < .18f ? -1 : f > .82f ? 1 : 0; return d;
}
void RackView::setDrop(Drop d) { if (d.on == drop.on && d.row == drop.row && d.side == drop.side) return; drop = d; content->repaint(); }
int RackView::insertIndex(Drop d) const { return d.row < 0 ? -1 : d.row + (d.side > 0 ? 1 : 0); }
bool RackView::isInterestedInDragSource(const SourceDetails& d) { return dnd::is(d.description, "channel") || dnd::is(d.description, "instrument") || dnd::is(d.description, "preset") || dnd::is(d.description, "sample"); }
void RackView::itemDragMove(const SourceDetails& d) {
    const auto q = vp->getLocalPoint(this, d.localPosition); if (vp->autoScroll(q.x, q.y, 24, 12)) content->repaint();
    setDrop(dropAt(d.localPosition, dnd::is(d.description, "channel")));
}
void RackView::itemDragExit(const SourceDetails&) { setDrop({}); }
void RackView::itemDropped(const SourceDetails& src) {
    const bool channel = dnd::is(src.description, "channel"); const auto d = dropAt(src.localPosition, channel); setDrop({});
    const auto id = utf8(dnd::id(src.description)); const int at = insertIndex(d); const std::string onto = d.row >= 0 && d.side == 0 ? channelAt(d.row) : std::string();
    if (channel) return moveChannel(id, at < 0 ? (int)s.p().channels.size() : at);
    if (dnd::is(src.description, "sample")) { if (onto.empty()) addSample(id, at); else { useSample(onto, id); select(onto); } return; }
    const int preset = dnd::preset(src.description); if (onto.empty()) addChannel(id, at, preset); else { replaceInstrument(onto, id, preset); select(onto); }
}
bool RackView::isInterestedInFileDrag(const juce::StringArray& f) { return !f.isEmpty() && std::all_of(f.begin(), f.end(), [](const juce::String& x) { return isAudio(x); }); }
void RackView::fileDragMove(const juce::StringArray&, int x, int y) { setDrop(dropAt({ x, y }, false)); }
void RackView::fileDragExit(const juce::StringArray&) { setDrop({}); }
void RackView::filesDropped(const juce::StringArray& f, int x, int y) { const auto d = dropAt({ x, y }, false); setDrop({}); importFiles(f, d.row >= 0 && d.side == 0 ? channelAt(d.row) : std::string(), insertIndex(d)); }
} // namespace ui::rack

namespace ui { std::unique_ptr<View> makeRack(Session& s) { return std::make_unique<rack::RackView>(s); } }
