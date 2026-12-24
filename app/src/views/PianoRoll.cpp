#include "PianoRollImpl.h"

namespace ui {
using tk::PNote;
static const struct { const char* icon; const char* name; int key; } kToolDefs[PianoRoll::kTools] = {
    { "pencil", "Zeichnen", 'P' }, { "brush", "Malen", 'B' }, { "erase", "Löschen", 'D' }, { "mute", "Stummschalten", 'T' }, { "cut", "Schneiden", 'C' }, { "select", "Auswählen", 'E' }, { "zoom", "Zoom", 'Z' }, { "play", "Abhören", 'Y' } };
static const struct { const char* name; double ticks; } kSnaps[] = { { "Aus", 0 }, { "1/6 Step", 4 }, { "1/4 Step", 6 }, { "1/3 Step", 8 }, { "1/2 Step", 12 }, { "Step (1/16)", 24 }, { "1/16 Triole", 16 }, { "1/8 Triole", 32 }, { "1/4 Triole", 64 }, { "2 Steps (1/8)", 48 }, { "Beat (1/4)", 96 }, { "2 Beats", 192 }, { "Takt", -1 } };

struct PianoRoll::Header : juce::Component {
    PianoRoll& r; juce::ComboBox chan; juce::Label name; juce::String sig; juce::Colour dot;
    explicit Header(PianoRoll& x) : r(x) {
        chan.setTooltip("Channel"); chan.setWantsKeyboardFocus(false); chan.onChange = [this] { auto& s = r.s; const int i = chan.getSelectedId() - 1; if (i >= 0 && i < (int)s.p().channels.size() && s.p().channels[(size_t)i].id != s.ui.channel) { s.ui.channel = s.p().channels[(size_t)i].id; s.uiChanged(); } };
        name.setFont(font(13)); name.setColour(juce::Label::textColourId, col::ink2); name.setMinimumHorizontalScale(1.f); addAndMakeVisible(chan); addAndMakeVisible(name);
    }
    void refresh() {
        auto& s = r.s; juce::String now; for (auto& c : s.p().channels) now << str(c.id) << str(c.name) << "|";
        if (now != sig) { sig = now; chan.clear(juce::dontSendNotification); int i = 1; for (auto& c : s.p().channels) chan.addItem(str(c.name), i++); }
        chan.setSelectedId(s.curChannel() + 1, juce::dontSendNotification); dot = r.channelColour(); const int p = s.curPattern(); name.setText(p >= 0 ? str(s.p().patterns[(size_t)p].name) : juce::String(), juce::dontSendNotification); repaint();
    }
    void resized() override { const int cw = juce::jlimit(0, 150, getWidth() - 16), rest = getWidth() - cw - 22; chan.setBounds(16, (getHeight() - 22) / 2, cw, 22); name.setBounds(cw + 22, 0, std::max(0, rest), getHeight()); name.setVisible(rest > 50); }
    void paint(juce::Graphics& g) override { if (!dot.isTransparent()) { g.setColour(dot); g.fillRoundedRectangle(2.f, (float)getHeight() / 2 - 5, 10, 10, 3); } }
};

/* ---------- construction ---------- */
PianoRoll::PianoRoll(Session& x) : View(x),
    menuBtn("menu", "Werkzeuge", "Noten bearbeiten, Werkzeuge und Generatoren", {}), chordBtn("chord", "Akkord", "Akkord-Stempel", {}), scaleBtn("keys", "Skala", "Skala hervorheben und einrasten", {}),
    slideBtn("auto", "", "Slide-Noten (S)", {}), ghostBtn("note", "", "Ghost-Noten anderer Channels", {}), zoomOut("minus", "", "Herauszoomen", {}), zoomIn("plus", "", "Hineinzoomen", {}), fitBtn("full", "", "Alles einpassen (Umschalt+Z)", {}), propBtn(nullptr, "Vel.", "Eigenschaft im Ereignisbereich", {}) {
    setName("Piano Roll");
    cv = std::make_unique<Canvas>(*this); mini = std::make_unique<Mini>(*this); over = std::make_unique<Overlay>(*this); headLine = std::make_unique<Head>(); hdr = std::make_unique<Header>(*this);
    addAndMakeVisible(*mini); addAndMakeVisible(*cv); addAndMakeVisible(*over); addChildComponent(*headLine);
    for (int i = 0; i < kTools; i++) { auto b = std::make_unique<Btn>(kToolDefs[i].icon, juce::String(), str(kToolDefs[i].name) + " (" + juce::String::charToString((juce::juce_wchar)kToolDefs[i].key) + ")", [this, i] { setTool(i); }); b->ghost = true; addAndMakeVisible(*b); tools.push_back(std::move(b)); }
    for (auto* b : { &menuBtn, &chordBtn, &scaleBtn, &slideBtn, &ghostBtn, &zoomOut, &zoomIn, &fitBtn }) { b->ghost = true; addAndMakeVisible(*b); }
    menuBtn.onClick = [this] { mainMenu(&menuBtn); }; chordBtn.onClick = [this] { chordMenu(&chordBtn); }; scaleBtn.onClick = [this] { scaleMenu(&scaleBtn); };
    slideBtn.onClick = [this] { toggleSlide(); }; ghostBtn.onClick = [this] { v.ghost = !v.ghost; syncBar(); redraw(); };
    zoomOut.onClick = [this] { zoomAt((float)(kw + cv->getWidth()) / 2, (kRuler + gridBottom()) / 2, .75, 1); }; zoomIn.onClick = [this] { zoomAt((float)(kw + cv->getWidth()) / 2, (kRuler + gridBottom()) / 2, 1.33, 1); }; fitBtn.onClick = [this] { fit(true); };
    propBtn.onClick = [this] { propMenu(); }; addAndMakeVisible(propBtn);
    for (int i = 0; i < (int)std::size(kSnaps); i++) snapBox.addItem(str(kSnaps[i].name), i + 1);
    snapBox.setTooltip("Raster"); snapBox.setWantsKeyboardFocus(false); snapBox.onChange = [this] { const int i = snapBox.getSelectedId() - 1; if (i >= 0) { v.snap = kSnaps[i].ticks; redraw(); } }; addAndMakeVisible(snapBox);
    v.snap = tk::kStep; for (auto& q : kSnaps) if (q.ticks == s.ui.snap) v.snap = q.ticks;
    blipTimer.f = [this] { blipTimer.stopTimer(); stopAudition(); }; scrollTimer.f = [this] { autoScroll(); };
    syncBar(); sync();
}
PianoRoll::~PianoRoll() { op.reset(); if (panel) closeTool(true); stopAudition(); }
juce::Component* PianoRoll::header() { return hdr.get(); }
juce::Component& PianoRoll::canvas() { return *cv; } juce::Component& PianoRoll::minimap() { return *mini; } juce::Component& PianoRoll::overlay() { return *over; } juce::Component& PianoRoll::playhead() { return *headLine; }

/* ---------- model access ---------- */
std::string PianoRoll::channelId() const { const int c = s.curChannel(); return c < 0 ? std::string() : s.p().channels[(size_t)c].id; }
std::string PianoRoll::patternId() const { const int p = s.curPattern(); return p < 0 ? std::string() : s.p().patterns[(size_t)p].id; }
const std::vector<PNote>& PianoRoll::notes() const {
    static const std::vector<PNote> none; const int p = s.curPattern(), c = s.curChannel(); if (p < 0 || c < 0) return none;
    const auto& l = s.p().patterns[(size_t)p].notes; return c < (int)l.size() ? l[(size_t)c] : none;
}
const PNote* PianoRoll::note(int64_t uid) const { for (auto& n : notes()) if (n.uid == uid) return &n; return nullptr; }
std::vector<PNote> PianoRoll::selected() const { std::vector<PNote> a; if (v.sel.empty()) return a; for (auto& n : notes()) if (v.sel.count(n.uid)) a.push_back(n); return a; }
std::vector<PNote> PianoRoll::target() const { auto a = selected(); return a.empty() ? notes() : a; }
double PianoRoll::patLen() const { const int p = s.curPattern(); return p < 0 ? bar() : s.p().patLen(s.p().patterns[(size_t)p]); }
const std::vector<int>* PianoRoll::scaleSteps() const { const auto* q = v.scale.empty() ? nullptr : theory::scale(v.scale); return q ? &q->steps : nullptr; }
juce::Colour PianoRoll::channelColour() const { const int c = s.curChannel(); return c < 0 ? juce::Colour() : hex(s.p().channels[(size_t)c].color); }
int PianoRoll::lockKey(int k) const { const auto* st = scaleSteps(); return v.lock && st ? theory::snapKey(k, v.root, *st) : k; }
std::function<void(tk::Project&)> PianoRoll::inList(std::string pid, std::string cid, ListFn f) {
    return [pid = std::move(pid), cid = std::move(cid), f = std::move(f)](tk::Project& p) {
        for (auto& pat : p.patterns) if (pat.id == pid) for (size_t c = 0; c < p.channels.size(); c++) if (p.channels[c].id == cid) { if (pat.notes.size() <= c) pat.notes.resize(p.channels.size()); f(pat.notes[c]); nt::sortByTime(pat.notes[c]); return; }
    };
}
void PianoRoll::change(const juce::String& label, const ListFn& f) { commitPreview(); if (ok()) s.edit(label, Notes, inList(patternId(), channelId(), f)); }
static const std::vector<PNote>* listOf(const tk::Project& p, const std::string& pid, const std::string& cid) {
    for (auto& pat : p.patterns) if (pat.id == pid) for (size_t c = 0; c < p.channels.size() && c < pat.notes.size(); c++) if (p.channels[c].id == cid) return &pat.notes[c];
    return nullptr;
}
bool PianoRoll::same(std::vector<PNote> a, std::vector<PNote> b) {
    if (a.size() != b.size()) return false;
    auto byId = [](const PNote& x, const PNote& y) { return x.uid < y.uid; }; std::sort(a.begin(), a.end(), byId); std::sort(b.begin(), b.end(), byId);
    return std::equal(a.begin(), a.end(), b.begin(), [](const PNote& x, const PNote& y) { return x.uid == y.uid && x.t == y.t && x.d == y.d && x.key == y.key && x.vel == y.vel && x.pan == y.pan && x.fine == y.fine && x.slide == y.slide && x.mute == y.mute && x.step == y.step; });
}
bool PianoRoll::edit(Session::Gesture& g, const std::string& pid, const std::string& cid, const ListFn& f) {
    const auto* now = listOf(s.p(), pid, cid); auto next = now ? *now : std::vector<PNote>(); f(next);
    if (same(now ? *now : std::vector<PNote>(), next)) return false;
    g.add(Notes, inList(pid, cid, [&](std::vector<PNote>& l) { l = next; })); return true;
}
bool PianoRoll::unchanged(const tk::Project& since, const std::string& pid, const std::string& cid) const {
    auto len = [&](const tk::Project& p) { for (auto& x : p.patterns) if (x.id == pid) return x.len; return 0.0; };
    const auto *a = listOf(since, pid, cid), *b = listOf(s.p(), pid, cid);
    return len(since) == len(s.p()) && same(a ? *a : std::vector<PNote>(), b ? *b : std::vector<PNote>());
}
/** replaces the selected notes (or all) with the result of f, one undo step */
void PianoRoll::transform(const juce::String& label, const std::function<std::vector<PNote>(const std::vector<PNote>&)>& f) {
    const auto t = target(); if (t.empty()) { s.toast("Hier sind noch keine Noten"); return; }
    std::unordered_set<int64_t> ids; for (auto& n : t) ids.insert(n.uid);
    const bool had = !v.sel.empty(); const auto r = f(t);
    if (had) { v.sel.clear(); for (auto& n : r) v.sel.insert(n.uid); }
    change(label, [&](std::vector<PNote>& l) { std::erase_if(l, [&](const PNote& n) { return ids.count(n.uid) > 0; }); l.insert(l.end(), r.begin(), r.end()); });
}

/* ---------- geometry ---------- */
double PianoRoll::laneHeight() const { return juce::jlimit(0.0, std::max(0.0, (double)cv->getHeight() - kRuler - kSplit - 70), v.lane); }
float PianoRoll::gridBottom() const { return (float)(cv->getHeight() - laneHeight() - kSplit); }
int PianoRoll::rightEdge() const { return cv->getWidth() - kScroll; }
double PianoRoll::maxT() const { double e = patLen(); for (auto& n : notes()) e = std::max(e, n.t + n.d); return e + bar() * 4; }
void PianoRoll::bound() {
    const double gw = std::max(10.0, (double)rightEdge() - kw), gh = std::max(10.0, (double)gridBottom() - kRuler), m = maxT();
    v.zx = juce::jlimit(std::min(.03, gw / m), 14.0, v.zx); v.zy = juce::jlimit(std::max(4.0, gh / 128), 44.0, v.zy);
    v.sx = juce::jlimit(0.0, std::max(0.0, m * v.zx - gw * .5), v.sx); v.sy = juce::jlimit(0.0, std::max(0.0, 128 * v.zy - gh), v.sy);
}
/** brings the notes into view vertically */
void PianoRoll::centre(bool force) {
    const auto& ns = notes(); const double gh = std::max(10.0, (double)gridBottom() - kRuler); const auto e = nt::extent(ns); const int lo = ns.empty() ? 58 : e.lo, hi = ns.empty() ? 67 : e.hi;
    if (!force && !ns.empty()) { const int a = kAt(kRuler + 2), b = kAt(gridBottom() - 2); for (auto& n : ns) if (n.key <= (float)a && n.key >= (float)b) return; }
    v.sy = (127 - (lo + hi) / 2.0 + .5) * v.zy - gh / 2; bound();
}
void PianoRoll::redraw() { cv->repaint(); mini->repaint(); over->repaint(); updateHead(); propBtn.setButtonText(v.prop == LaneVel ? "Vel." : v.prop == LanePan ? "Pan" : "Pitch"); propBtn.setVisible(laneHeight() >= 26); propBtn.setBounds(cv->getX() + 2, cv->getY() + (int)(gridBottom() + kSplit + std::max(0.0, laneHeight() / 2 - 13)), kw - 4, 26); }
void PianoRoll::zoomAt(float x, float y, double fx, double fy) {
    const double t = tAt(x), r = (y - kRuler + v.sy) / v.zy; v.zx = juce::jlimit(.03, 14.0, v.zx * fx); v.zy = juce::jlimit(4.0, 44.0, v.zy * fy); v.sx = t * v.zx - (x - kw); v.sy = r * v.zy - (y - kRuler); bound(); redraw();
}
void PianoRoll::fit(bool all) {
    const auto sel = selected(); const bool use = !all && !sel.empty(); const auto ns = use ? sel : notes(); const auto e = nt::extent(ns);
    const double a = use ? e.a : 0, b = use ? e.b : patLen(); v.zx = (rightEdge() - kw) / (std::max(1.0, b - a) * 1.03);
    if (!ns.empty()) v.zy = juce::jlimit(13.0, 24.0, (gridBottom() - kRuler) / (double)(e.hi - e.lo + 7));
    bound(); v.sx = a * v.zx; if (!ns.empty()) v.sy = (127 - (e.lo + e.hi) / 2.0 + .5) * v.zy - (gridBottom() - kRuler) / 2; bound(); redraw();
}

/* ---------- layout ---------- */
void PianoRoll::layoutBar() {
    const int w = getWidth(); separators.clear(); int x = 4, y = 3; const int h = 28;
    auto place = [&](juce::Component& c, int cw, bool gap = false) { if (x + cw > w - 4 && x > 4) { x = 4; y += h + 2; } c.setBounds(x, y, cw, h); x += cw + (gap ? 3 : 1); };
    auto sep = [&] { if (x > 4 && x < w - 20) { separators.push_back({ x + 3, y + 5, 1, h - 10 }); x += 8; } };
    const bool tiny = w < 560, shortMenu = w < 830;
    menuBtn.setButtonText(shortMenu ? juce::String() : juce::String("Werkzeuge")); place(menuBtn, shortMenu ? 30 : menuBtn.idealWidth()); if (!tiny) sep();
    if (x + 8 * 29 > w - 4 && 8 * 29 < w - 8) { x = 4; y += h + 2; }
    for (auto& t : tools) place(*t, 28);
    // narrow windows: the zoom buttons move up beside the tools instead of taking a row of their own
    const int z = 3 * 29; const bool early = tiny && x + z <= w - 4; if (early) { x = w - 4 - z; place(zoomOut, 28); place(zoomIn, 28); place(fitBtn, 28); }
    sep();
    { const int need = 20 + 118; if (x + need > w - 4) { x = 4; y += h + 2; } magnetAt = { x + 2, y + 6 }; x += 20; snapBox.setBounds(x, y + 2, 118, h - 4); x += 121; }
    sep();
    chordBtn.setButtonText(chordBtn.getButtonText()); place(chordBtn, chordBtn.idealWidth()); place(scaleBtn, scaleBtn.idealWidth()); place(slideBtn, 28); place(ghostBtn, 28);
    if (!early) { if (x + z > w - 4) { x = 4; y += h + 2; } x = std::max(x, w - 4 - z); place(zoomOut, 28); place(zoomIn, 28); place(fitBtn, 28); }
    barHeight = y + h + 3;
}
void PianoRoll::resized() {
    layoutBar(); auto a = getLocalBounds(); a.removeFromTop(barHeight); mini->setBounds(a.removeFromTop(18));
    kw = getWidth() < 520 ? 46 : 62; cv->setBounds(a); over->setBounds(a);
    if (a.getWidth() > 60 && a.getHeight() > 60) { bound(); if (!placed) { centre(true); placed = true; } bound(); }
    if (panel) panel->place(*this); if (props) props->setBounds(getLocalBounds());
    redraw();
}
void PianoRoll::paint(juce::Graphics& g) {
    g.fillAll(col::panel); g.setColour(col::line2); for (auto& r : separators) g.fillRect(r);
    icon(g, "magnet", { (float)magnetAt.x, (float)magnetAt.y, 16, 16 }, col::ink2);
}
void PianoRoll::visibilityChanged() { if (!isVisible()) { cancelDrag(); stopAudition(); } }

/* ---------- following the project ---------- */
void PianoRoll::sync() {
    const auto now = patternId() + "/" + channelId();
    if (now != shown) {
        if (panel && panel->context != now) closeTool(true);
        if (props) closeProps(0);
        if (!shown.empty()) { cancelDrag(); v.sel.clear(); v.hasTime = false; }
        const bool first = shown.empty(); shown = now; stopAudition();
        if (placed && !first) { bound(); centre(false); }
    } else if (placed) bound();
    hdr->refresh(); redraw();
}
void PianoRoll::changed(uint32_t what) {
    // an edit from outside has already committed the preview: just take the panel away
    if (panel && !panel->busy && panel->g && panel->g->done()) { auto p = std::move(panel); p->setVisible(false); }
    if (what & Whole) { if (panel && !panel->busy) closeTool(true); if (props) closeProps(0); }
    if (what & (Notes | Patterns | Channels | Whole | State | Playlist)) sync();
}

/* ---------- playback ---------- */
void PianoRoll::updateHead() {
    const bool on = head && X(*head) >= (float)kw - 1 && X(*head) < (float)rightEdge() && cv->getHeight() > kRuler;
    headLine->setVisible(on); if (on) headLine->setBounds(cv->getX() + (int)std::lround(X(*head)) - 6, cv->getY() + 9, 13, cv->getHeight() - 9);
}
void PianoRoll::frame(double tick, bool playing) {
    head = nt::localTick(s.p(), s.ui.song, s.curPattern(), patLen(), tick);
    std::bitset<128> now = held;
    if (playing && head) for (auto& n : notes()) { if (n.t > *head) break; if (*head < n.t + n.d && !n.mute) now.set((size_t)juce::jlimit(0, 127, (int)std::lround(n.key))); }
    if (now != lit) { lit = now; over->repaint(0, 0, kw, over->getHeight()); }
    if (headLine->running != playing) { headLine->running = playing; headLine->repaint(); }
    if (playing && s.ui.follow && !op && head && placed) { const float x = X(*head); if (x > (float)rightEdge() - 20 || x < (float)kw - 2) { v.sx = *head * v.zx - 12; bound(); redraw(); return; } }
    updateHead();
}
void PianoRoll::seek(double t) {
    t = std::max(0.0, t);
    if (s.ui.song) {
        const int p = s.curPattern(); const double now = s.tick(); const tk::PClip* best = nullptr;
        for (auto& c : s.p().clips) if (c.type == tk::PClip::Pattern && c.ref == p) { if (now >= c.t && now < c.t + c.d) { best = &c; break; } if (!best) best = &c; }
        if (!best) return; s.seek(best->t + t - best->off);
    } else s.seek(std::min(t, patLen() - 1));
    head = t; updateHead();
}

/* ---------- audition ---------- */
void PianoRoll::play(const std::vector<int>& keys, float vel) {
    stopAudition(); const auto c = channelId(); if (c.empty()) return;
    audChannel = c; for (int k : keys) if (k >= 0 && k < 128 && audKeys.size() < 8 && std::find(audKeys.begin(), audKeys.end(), k) == audKeys.end()) audKeys.push_back(k);
    for (int k : audKeys) { s.noteOn(c, (float)k, vel); held.set((size_t)k); lit.set((size_t)k); }
    over->repaint(0, 0, kw, over->getHeight());
}
void PianoRoll::stopAudition() {
    blipTimer.stopTimer(); if (audKeys.empty()) return;
    for (int k : audKeys) { s.noteOff(audChannel, (float)k); held.reset((size_t)k); lit.reset((size_t)k); }
    audKeys.clear(); if (over) over->repaint(0, 0, kw, over->getHeight());
}
void PianoRoll::blip(const std::vector<int>& keys, float vel) { play(keys, vel < 0 ? v.vel : vel); blipTimer.startTimer(180); }

/* ---------- toolbar ---------- */
void PianoRoll::setTool(int t) {
    v.tool = t; syncBar(); s.hint(str(kToolDefs[t].name) + " (" + juce::String::charToString((juce::juce_wchar)kToolDefs[t].key) + ")");
}
void PianoRoll::syncBar() {
    for (int i = 0; i < kTools; i++) tools[(size_t)i]->setToggleState(v.tool == i, juce::dontSendNotification);
    for (int i = 0; i < (int)std::size(kSnaps); i++) if (kSnaps[i].ticks == v.snap) snapBox.setSelectedId(i + 1, juce::dontSendNotification);
    const auto* c = v.chord.empty() ? nullptr : theory::chord(v.chord);
    const auto chordText = c ? "C" + str(c->sym) + (v.inv ? " /" + juce::String(v.inv) : juce::String()) : juce::String("Akkord");
    const auto* sc = v.scale.empty() ? nullptr : theory::scale(v.scale);
    const auto scaleText = sc ? juce::String(nt::noteClass(v.root)) + " " + str(sc->name) : juce::String("Skala");
    const bool relayout = chordText != chordBtn.getButtonText() || scaleText != scaleBtn.getButtonText();
    chordBtn.setButtonText(chordText); scaleBtn.setButtonText(scaleText);
    chordBtn.setToggleState(c != nullptr, juce::dontSendNotification); scaleBtn.onColour = v.lock ? col::acc : col::btnHi; scaleBtn.setToggleState(sc != nullptr, juce::dontSendNotification);
    slideBtn.setToggleState(v.slide, juce::dontSendNotification); ghostBtn.onColour = col::btnHi; ghostBtn.setToggleState(v.ghost, juce::dontSendNotification);
    if (relayout && getWidth() > 0) resized();
}

/* ---------- commands ---------- */
void PianoRoll::selInfo() {
    const auto sel = selected(); if (sel.empty()) return; std::vector<int> ks; for (auto& n : sel) { const int k = (int)std::lround(n.key); if (std::find(ks.begin(), ks.end(), k) == ks.end()) ks.push_back(k); }
    const auto c = ks.size() < 9 ? theory::chordName(ks) : std::string();
    s.hint(juce::String((int)sel.size()) + (sel.size() == 1 ? " Note" : " Noten") + " ausgewählt"_u + (c.empty() ? juce::String() : " · "_u + str(c)));
}
void PianoRoll::selectAll() { v.sel.clear(); for (auto& n : notes()) v.sel.insert(n.uid); selInfo(); redraw(); }
void PianoRoll::selectNone() { v.sel.clear(); v.hasTime = false; s.hint({}); redraw(); }
void PianoRoll::invertSelection() { std::unordered_set<int64_t> a; for (auto& n : notes()) if (!v.sel.count(n.uid)) a.insert(n.uid); v.sel = std::move(a); selInfo(); redraw(); }
bool PianoRoll::copy() {
    const auto sel = selected(); if (sel.empty()) { s.toast("Zuerst Noten auswählen"_u); return false; }
    clip = { sel, v.hasTime ? v.ta : nt::extent(sel).a, v.hasTime ? v.tb - v.ta : nt::blockSpan(sel, bar()), shown, 0 };
    s.hint(juce::String((int)sel.size()) + " Noten kopiert"); return true;
}
void PianoRoll::cut() { if (copy()) { clip.src.clear(); remove(); } }
void PianoRoll::paste() {
    if (clip.notes.empty()) { s.toast("Die Zwischenablage ist leer"); return; }
    const bool same = clip.src == shown; if (same) clip.n++; else { clip.src = shown; clip.n = 0; }
    const double dt = v.hasTime && !same ? v.ta - clip.a : clip.span * clip.n; const auto ns = nt::copyNotes(clip.notes, dt);
    v.sel.clear(); for (auto& n : ns) v.sel.insert(n.uid); v.hasTime = false;
    change("Noten einfügen"_u, [&](std::vector<PNote>& l) { l.insert(l.end(), ns.begin(), ns.end()); }); reveal(ns); selInfo(); redraw();
}
void PianoRoll::duplicate() {
    const auto t = target(); if (t.empty()) return; const double span = v.hasTime ? v.tb - v.ta : nt::blockSpan(t, bar()); const auto ns = nt::copyNotes(t, span);
    v.sel.clear(); for (auto& n : ns) v.sel.insert(n.uid); if (v.hasTime) { v.ta += span; v.tb += span; }
    change("Noten duplizieren", [&](std::vector<PNote>& l) { l.insert(l.end(), ns.begin(), ns.end()); }); reveal(ns); redraw();
}
void PianoRoll::remove() {
    if (selected().empty()) return; const auto ids = v.sel; v.sel.clear();
    change(ids.size() > 1 ? "Noten löschen"_u : "Note löschen"_u, [&](std::vector<PNote>& l) { std::erase_if(l, [&](const PNote& n) { return ids.count(n.uid) > 0; }); }); redraw();
}
void PianoRoll::toggleMute() {
    const auto sel = selected(); if (sel.empty()) return; const bool on = std::any_of(sel.begin(), sel.end(), [](const PNote& n) { return !n.mute; });
    change("Noten stummschalten", [&](std::vector<PNote>& l) { for (auto& n : l) if (v.sel.count(n.uid)) n.mute = on; });
}
void PianoRoll::toggleSlide() {
    const auto sel = selected();
    if (!sel.empty()) { const bool on = std::any_of(sel.begin(), sel.end(), [](const PNote& n) { return !n.slide; }); change("Slide", [&](std::vector<PNote>& l) { for (auto& n : l) if (v.sel.count(n.uid)) { n.slide = on; if (on) n.step = false; } }); }
    else { v.slide = !v.slide; s.hint(v.slide ? "Neue Noten werden Slide-Noten" : "Neue Noten sind normale Noten"); }
    syncBar();
}
bool PianoRoll::nudge(double dt, int dk) {
    const auto sel = selected(); if (sel.empty()) return false; const auto e = nt::extent(sel); dt = std::max(-e.a, dt); if (e.lo + dk < 0 || e.hi + dk > 127 || (dt == 0 && dk == 0)) return true;
    change(dk ? "Noten transponieren" : "Noten verschieben", [&](std::vector<PNote>& l) {
        for (auto& n : l) if (v.sel.count(n.uid)) { n.t += dt; if (dk) { int k = (int)std::lround(n.key) + dk; if (v.lock && scaleSteps() && std::abs(dk) < 12) k = theory::snapKey(k, v.root, *scaleSteps(), dk); n.key = (float)juce::jlimit(0, 127, k); } n.step = false; }
    });
    const auto after = selected(); reveal(after); if (dk) { std::vector<int> ks; for (auto& n : after) if (ks.size() < 6) ks.push_back((int)std::lround(n.key)); blip(ks); } selInfo(); redraw(); return true;
}
bool PianoRoll::resizeSel(double dd) {
    if (selected().empty()) return false;
    change("Notenlänge ändern"_u, [&](std::vector<PNote>& l) { for (auto& n : l) if (v.sel.count(n.uid)) { n.d = std::max(std::min(n.d, std::abs(dd)), n.d + dd); n.step = false; } });
    v.len = selected().back().d; return true;
}
bool PianoRoll::level(float d) {
    if (selected().empty()) return false;
    change("Velocity", [&](std::vector<PNote>& l) { for (auto& n : l) if (v.sel.count(n.uid)) n.vel = juce::jlimit(.02f, 1.f, std::round((n.vel + d) * 1000) / 1000); }); return true;
}
void PianoRoll::snapToScale() {
    const auto* st = scaleSteps(); if (!st) { s.toast("Zuerst eine Skala wählen"_u); return; }
    transform("In Skala einrasten", [&](const std::vector<PNote>& n) { return nt::toScale(n, v.root, *st); });
}
void PianoRoll::quick(const std::string& id) {
    if (id == "glue") transform("Verbinden (Glue)", [](auto& n) { return nt::glue(n); });
    else if (id == "flipH") transform("Horizontal spiegeln", [](auto& n) { return nt::flipH(n); });
    else if (id == "flipV") transform("Vertikal spiegeln", [this](auto& n) { return nt::flipV(n, v.root, scaleSteps()); });
    else if (id == "invUp") transform("Akkorde umkehren", [](auto& n) { return nt::invertChords(n, 1); });
    else if (id == "invDown") transform("Akkorde umkehren", [](auto& n) { return nt::invertChords(n, -1); });
}
void PianoRoll::reveal(const std::vector<PNote>& ns) {
    if (ns.empty()) return; const auto e = nt::extent(ns); const float x = X(e.b), gx = (float)rightEdge(), gb = gridBottom();
    if (x > gx) v.sx += x - gx + 30; if (X(e.a) < (float)kw) v.sx -= (float)kw - X(e.a) + 10;
    if (Y(e.lo) + (float)v.zy > gb) v.sy += Y(e.lo) + v.zy - gb + 6; if (Y(e.hi) < (float)kRuler) v.sy -= kRuler - Y(e.hi) + 6; bound(); redraw();
}
juce::String PianoRoll::describe(const PNote& n) const {
    return str(nt::noteName((int)std::lround(n.key))) + " · "_u + str(nt::fmtPos(n.t, bar())) + " · Länge "_u + str(nt::fmtLen(n.d)) + " · "_u + juce::String((int)std::lround(n.vel * 100)) + " %" + (n.slide ? " · Slide"_u : juce::String()) + (n.mute ? " · stumm"_u : juce::String());
}

/* ---------- keys ---------- */
bool PianoRoll::keyPressed(const juce::KeyPress& raw) {
    const auto k = upperKey(raw);
    const bool ctrl = k.getModifiers().isCommandDown(); const int c = juce::CharacterFunctions::toUpperCase((juce::juce_wchar)k.getKeyCode());
    // while the dialog or a preview is open, undo means "never mind" (the preview is not on the undo stack yet)
    if (ctrl && (c == 'Z' || c == 'Y') && (panel || props || op)) { if (c == 'Z') { if (props) closeProps(0); else if (op) cancelDrag(); else closeTool(false); } return true; }
    return false;
}
bool PianoRoll::key(const juce::KeyPress& k) {
    const auto m = k.getModifiers(); const bool ctrl = m.isCommandDown(), shift = m.isShiftDown(), alt = m.isAltDown(); const int code = k.getKeyCode();
    const int c = code < 256 ? (int)juce::CharacterFunctions::toUpperCase((juce::juce_wchar)code) : code;
    const double st = snapTicks() > 0 ? snapTicks() : 1;
    if (code == juce::KeyPress::escapeKey) { if (props) closeProps(0); else if (op) cancelDrag(); else if (panel) closeTool(false); else if (!v.sel.empty() || v.hasTime) selectNone(); else return false; return true; }
    if (code == juce::KeyPress::returnKey) { if (props) { closeProps(1); return true; } if (panel) { closeTool(true); return true; } return false; }
    if (props) return true;
    if (op) return false;
    if (code == juce::KeyPress::deleteKey || code == juce::KeyPress::backspaceKey) { remove(); return true; }
    if (code == juce::KeyPress::leftKey || code == juce::KeyPress::rightKey || code == juce::KeyPress::upKey || code == juce::KeyPress::downKey) {
        const int x = code == juce::KeyPress::leftKey ? -1 : code == juce::KeyPress::rightKey ? 1 : 0, y = code == juce::KeyPress::upKey ? 1 : code == juce::KeyPress::downKey ? -1 : 0;
        if (selected().empty()) { if (ctrl) return false; v.sx += x * 60; v.sy -= y * v.zy * 2; bound(); redraw(); return true; }
        if (shift) { if (x) resizeSel(x * st); else level((float)y * .05f); } else if (ctrl) { if (x) nudge(x * bar(), 0); else nudge(0, y * 12); } else nudge(x * (alt ? 1 : st), y);
        return true;
    }
    if (ctrl) {
        if (shift || alt) return false;
        switch (c) {
            case 'A': selectAll(); return true; case 'C': copy(); return true; case 'X': cut(); return true; case 'V': paste(); return true; case 'B': duplicate(); return true; case 'D': selectNone(); return true; case 'G': quick("glue"); return true; case 'I': invertSelection(); return true;
            case 'Q': transform("Quantisieren", [&](auto& n) { return nt::quantize(n, snapTicks() > 0 ? snapTicks() : tk::kStep); }); return true;
            case 'L': transform("Legato", [&](auto& n) { return nt::legato(n, 0, 0, 1, v.hasTime ? v.tb : selected().empty() ? patLen() : 0); }); return true;
            default: return false;
        }
    }
    if (alt) { const auto id = altTool(c); if (id.empty()) return false; openTool(id); return true; }
    if (shift) { if (c == 'M') { toggleMute(); return true; } if (c == 'Z') { fit(true); return true; } if (code != '+' && k.getTextCharacter() != '+') return false; }
    for (int i = 0; i < kTools; i++) if (c == kToolDefs[i].key) { setTool(i); return true; }
    if (c == 'S') { toggleSlide(); return true; }
    const auto ch = k.getTextCharacter();
    if (ch == '+' || ch == '-' || code == '+' || code == '-') { zoomAt((float)(kw + cv->getWidth()) / 2, kRuler + 50, ch == '+' || code == '+' ? 1.33 : .75, 1); return true; }
    return false;
}

std::unique_ptr<View> makePianoRoll(Session& s) { return std::make_unique<PianoRoll>(s); }
} // namespace ui
