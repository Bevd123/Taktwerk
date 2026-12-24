// Menus, the note tools with their live preview panel and the note properties dialog.
#include "PianoRollImpl.h"

namespace ui {
using tk::PNote;
namespace {
struct ToolDef { const char* id; const char* name; int alt; bool gen; };
const ToolDef kNoteTools[] = {
    { "quantize", "Quantisieren", 'Q', false }, { "random", "Humanisieren / Zufall", 'R', false }, { "arp", "Arpeggieren", 'A', false }, { "strum", "Strum", 'S', false }, { "flam", "Flam", 'F', false }, { "chop", "Zerteilen (Chop)", 'U', false }, { "legato", "Artikulieren / Legato", 'L', false },
    { "transpose", "Transponieren", 0, false }, { "range", "Auf Bereich begrenzen", 'K', false }, { "lfo", "LFO", 'O', false }, { "swing", "Swing", 0, false }, { "claw", "Claw-Maschine", 'W', false },
    { "melody", "Melodie erzeugen", 'E', true }, { "bass", "Bassline erzeugen", 0, true }, { "chords", "Akkorde erzeugen", 0, true }, { "drums", "Drums erzeugen", 0, true } };
const ToolDef* toolDef(const std::string& id) { for (auto& t : kNoteTools) if (id == t.id) return &t; return nullptr; }
juce::String altKey(int c) { return c ? "Alt+" + juce::String::charToString((juce::juce_wchar)c) : juce::String(); }
}
std::string altTool(int c) { for (auto& t : kNoteTools) if (t.alt && t.alt == c) return t.id; return {}; }
const std::vector<std::string>& PianoRoll::toolIds() { static const std::vector<std::string> ids = [] { std::vector<std::string> v; for (auto& t : kNoteTools) v.push_back(t.id); return v; }(); return ids; }

/* ---------- value bar ---------- */
ValueBar::ValueBar(double a, double b, double d, double st, double x) : lo(a), hi(b), def(d), step(st), v(x) { setMouseCursor(juce::MouseCursor::LeftRightResizeCursor); setWantsKeyboardFocus(false); }
void ValueBar::set(double x) { if (step > 0) x = std::round(x / step) * step; x = juce::jlimit(lo, hi, x); if (x == v) return; v = x; repaint(); if (onChange) onChange(v); }
void ValueBar::paint(juce::Graphics& g) {
    const auto r = getLocalBounds().toFloat(); const float n = (float)((v - lo) / (hi - lo)), travel = std::max(10.f, r.getWidth() - 16);
    g.setColour(col::well); g.fillRoundedRectangle(4, r.getCentreY() - 2, r.getWidth() - 8, 4, 2);
    if (lo < 0 && hi > 0) { g.setColour(col::line2); g.fillRect(8 + travel * (float)(-lo / (hi - lo)), r.getCentreY() - 6, 1.f, 12.f); }
    const auto cap = juce::Rectangle<float>(14, std::min(20.f, r.getHeight())).withCentre({ 8 + n * travel, r.getCentreY() }); g.setColour(col::btnHi.brighter(.15f)); g.fillRoundedRectangle(cap, 3); g.setColour(col::ink); g.fillRect(cap.getCentreX() - .75f, cap.getY() + 3, 1.5f, cap.getHeight() - 6);
}
void ValueBar::mouseDown(const juce::MouseEvent& e) { mouseDrag(e); }
void ValueBar::mouseDrag(const juce::MouseEvent& e) { set(lo + (hi - lo) * juce::jlimit(0.f, 1.f, (e.position.x - 8) / std::max(10.f, (float)getWidth() - 16))); }
void ValueBar::mouseDoubleClick(const juce::MouseEvent&) { set(def); }
void ValueBar::mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& w) { const double s1 = step > 0 ? step : (hi - lo) / 100; set(v + (w.deltaY > 0 ? s1 : -s1)); }

/* ---------- menus ---------- */
juce::PopupMenu PianoRoll::toolMenu(bool gen) {
    Menu m; for (auto& t : kNoteTools) if (t.gen == gen) m.item(str(t.name) + " …"_u, [this, id = std::string(t.id)] { openTool(id); }, true, false, altKey(t.alt)); return m.m;
}
juce::PopupMenu PianoRoll::quickMenu() {
    Menu m; m.item("Verbinden (Glue)", [this] { quick("glue"); }, true, false, "Strg+G").item("Horizontal spiegeln", [this] { quick("flipH"); }).item("Vertikal spiegeln", [this] { quick("flipV"); }).item("Akkorde umkehren ↑"_u, [this] { quick("invUp"); }).item("Akkorde umkehren ↓"_u, [this] { quick("invDown"); }); return m.m;
}
juce::PopupMenu PianoRoll::editMenu() {
    Menu m;
    m.item("Alles auswählen"_u, [this] { selectAll(); }, true, false, "Strg+A").item("Auswahl umkehren", [this] { invertSelection(); }, true, false, "Strg+I").item("Auswahl aufheben", [this] { selectNone(); }, true, false, "Strg+D").sep()
        .item("Kopieren", [this] { copy(); }, true, false, "Strg+C").item("Ausschneiden", [this] { cut(); }, true, false, "Strg+X").item("Einfügen"_u, [this] { paste(); }, !clip.notes.empty(), false, "Strg+V").item("Rechts duplizieren", [this] { duplicate(); }, true, false, "Strg+B").item("Löschen"_u, [this] { remove(); }, true, false, "Entf").sep()
        .item("Stumm an/aus", [this] { toggleMute(); }, true, false, "Umschalt+M").item("Slide an/aus", [this] { toggleSlide(); }, true, false, "S").item("Zeitbereich um Auswahl", [this] { const auto e = nt::extent(target()); v.hasTime = true; v.ta = std::floor(e.a / tk::kStep) * tk::kStep; v.tb = std::ceil(e.b / tk::kStep) * tk::kStep; redraw(); });
    return m.m;
}
void PianoRoll::mainMenu(juce::Component* at) {
    Menu m; m.sub("Bearbeiten", editMenu()).sub("Generator", toolMenu(true)).sep();
    for (auto& t : kNoteTools) if (!t.gen) m.item(str(t.name) + " …"_u, [this, id = std::string(t.id)] { openTool(id); }, true, false, altKey(t.alt));
    m.sep().item("Verbinden (Glue)", [this] { quick("glue"); }, true, false, "Strg+G").item("Horizontal spiegeln", [this] { quick("flipH"); }).item("Vertikal spiegeln", [this] { quick("flipV"); }).item("Akkorde umkehren ↑"_u, [this] { quick("invUp"); }).item("Akkorde umkehren ↓"_u, [this] { quick("invDown"); }).item("In Skala einrasten", [this] { snapToScale(); }, !v.scale.empty()).sep();
    Menu w; w.item("Alles einpassen", [this] { fit(true); }, true, false, "Umschalt+Z").item("Auf Auswahl zoomen", [this] { fit(false); }, !selected().empty()).item("Notennamen", [this] { v.labels = !v.labels; redraw(); }, true, v.labels).item("Ghost-Noten", [this] { v.ghost = !v.ghost; syncBar(); redraw(); }, true, v.ghost).item("Wiedergabe folgen", [this] { s.ui.follow = !s.ui.follow; s.uiChanged(); }, true, s.ui.follow);
    m.sub("Ansicht", w.m).show(at);
}
void PianoRoll::noteMenu(int64_t uid) {
    const auto* n = note(uid); if (!n) return; Menu q; for (auto& t : kNoteTools) if (!t.gen) q.item(str(t.name) + " …"_u, [this, id = std::string(t.id)] { openTool(id); });
    q.sep(); q.sub("Schnell", quickMenu());
    Menu m; m.head(describe(*n)).item("Eigenschaften …"_u, [this, uid] { openProps(uid); }).item("Löschen"_u, [this] { remove(); }).item("Kopieren", [this] { copy(); }).item("Rechts duplizieren", [this] { duplicate(); }).item("Stumm an/aus", [this] { toggleMute(); }).item("Slide an/aus", [this] { toggleSlide(); }).item("Oktave hoch", [this] { nudge(0, 12); }).item("Oktave tief", [this] { nudge(0, -12); }).sep().sub("Werkzeuge", q.m).show();
}
void PianoRoll::keyMenu(int k) {
    Menu m; m.head(str(nt::noteName(k))).item("Noten dieser Taste auswählen"_u, [this, k] { v.sel.clear(); for (auto& n : notes()) if ((int)std::lround(n.key) == k) v.sel.insert(n.uid); selInfo(); redraw(); })
        .item(juce::String(nt::noteClass(k)) + " als Grundton der Skala", [this, k] { v.root = k % 12; if (v.scale.empty()) v.scale = "minor"; syncBar(); redraw(); })
        .item("Noten dieser Taste löschen"_u, [this, k] { change("Noten löschen"_u, [k](std::vector<PNote>& l) { std::erase_if(l, [k](const PNote& n) { return (int)std::lround(n.key) == k; }); }); }).show();
}
void PianoRoll::chordMenu(juce::Component* at) {
    auto set = [this](const std::string& id) { v.chord = id; v.inv = 0; if (!id.empty() && v.tool != Draw && v.tool != Paint) setTool(Draw); syncBar(); };
    Menu m; m.item("Einzelne Noten", [set] { set(""); }, true, v.chord.empty()).sep();
    const char* groups[3] = { "Dreiklänge", "Vierklänge", "Erweitert" };
    for (int g = 0; g < 3; g++) { Menu x; for (auto& c : theory::chords()) if (c.group == g) x.item(str(c.name), [set, id = std::string(c.id)] { set(id); }, true, v.chord == c.id, "C" + str(c.sym)); m.sub(str(groups[g]), x.m); }
    Menu i; const auto* c = v.chord.empty() ? nullptr : theory::chord(v.chord); if (c) for (int k = 0; k < (int)c->iv.size(); k++) i.item(k ? juce::String(k) + ". Umkehrung" : juce::String("Grundstellung"), [this, k] { v.inv = k; syncBar(); }, true, v.inv == k);
    juce::PopupMenu inv = i.m; m.sep(); m.m.addSubMenu("Umkehrung", inv, c != nullptr); m.show(at);
}
void PianoRoll::scaleMenu(juce::Component* at) {
    Menu roots, list; for (int k = 0; k < 12; k++) roots.item(nt::noteClass(k), [this, k] { v.root = k; if (v.scale.empty()) v.scale = "minor"; syncBar(); redraw(); }, true, v.root == k);
    for (auto& sc : theory::scales()) list.item(str(sc.name), [this, id = std::string(sc.id)] { v.scale = id; syncBar(); redraw(); }, true, v.scale == sc.id);
    Menu m; m.item("Keine Skala", [this] { v.scale.clear(); v.lock = false; syncBar(); redraw(); }, true, v.scale.empty()).sub(juce::String("Grundton: ") + nt::noteClass(v.root), roots.m).sub("Skala", list.m).sep()
        .item("Neue Noten einrasten", [this] { v.lock = !v.lock; syncBar(); }, !v.scale.empty(), v.lock).item("Noten in Skala einrasten", [this] { snapToScale(); }, !v.scale.empty()).show(at);
}
void PianoRoll::propMenu() {
    static const char* const names[3] = { "Velocity", "Panorama", "Feinstimmung" }; 
    Menu m; for (int i = 0; i < 3; i++) m.item(names[i], [this, i] { v.prop = i; redraw(); }, true, v.prop == i);
    m.sep().item("Alle zurücksetzen"_u, [this] { const int prop = v.prop; transform("Zurücksetzen"_u, [prop](const std::vector<PNote>& in) { auto a = in; for (auto& n : a) { if (prop == LaneVel) n.vel = .8f; else if (prop == LanePan) n.pan = 0; else n.fine = 0; } return a; }); }).show(&propBtn);
}

/* ---------- note tools with live preview ---------- */
PianoRoll::ToolPanel::ToolPanel(PianoRoll& x) : r(x) {
    setWantsKeyboardFocus(false); view.setViewedComponent(&body, false); view.setScrollBarsShown(true, false); view.setScrollBarThickness(8); addAndMakeVisible(view); addAndMakeVisible(cancel); addAndMakeVisible(apply); apply.setToggleState(true, juce::dontSendNotification);
    // closing destroys this panel, so not from inside the button's own callback
    auto later = [this](bool ok) { juce::MessageManager::callAsync([p = juce::Component::SafePointer<ToolPanel>(this), ok] { if (p) p->r.closeTool(ok); }); };
    cancel.onClick = [later] { later(false); }; apply.onClick = [later] { later(true); };
}
void PianoRoll::ToolPanel::paint(juce::Graphics& g) {
    g.setColour(col::panel); g.fillRoundedRectangle(getLocalBounds().toFloat(), 7); g.setColour(col::line2); g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(.5f), 7, 1);
    g.setColour(col::ink); g.setFont(font(14, true)); g.drawText(title, 12, 6, getWidth() - 130, 26, juce::Justification::centredLeft, true); g.setColour(col::ink3); g.setFont(font(12)); g.drawText(note, getWidth() - 122, 6, 110, 26, juce::Justification::centredRight, true);
}
void PianoRoll::ToolPanel::place(PianoRoll& pr) {
    const auto c = pr.cv->getBounds(); const int need = 34 + (int)ctl.size() * 30 + 8 + 46;
    if (pr.getWidth() < 560) { const int h = std::min({ need, std::max(150, c.getHeight() * 7 / 10), c.getHeight() - 8 }); setBounds(c.getX() + 6, c.getBottom() - h - 6, c.getWidth() - 12, h); }
    else setBounds(c.getRight() - 340 - 18, c.getY() + kRuler + 6, 340, std::min(need, c.getHeight() - kRuler - 12));
}
void PianoRoll::ToolPanel::resized() {
    auto a = getLocalBounds(); a.removeFromTop(34); auto f = a.removeFromBottom(46).reduced(12, 9); view.setBounds(a.reduced(2, 0));
    const int w = view.getMaximumVisibleWidth() > 0 ? view.getWidth() - ((int)ctl.size() * 30 + 8 > view.getHeight() ? 9 : 0) : getWidth() - 4; body.setSize(w, (int)ctl.size() * 30 + 8);
    const int lw = std::min(112, w / 3 + 8), vw = w >= 300 ? 80 : 62;
    for (size_t i = 0; i < rows.size(); i++) {
        auto& row = rows[i]; const int y = 4 + (int)i * 30; row.y = y; const int x = 10 + lw + 8, rest = w - x - 8; const auto k = ctl[i].kind;
        if (k == Ctl::Value) { row.a->setBounds(x, y + 3, rest - vw, 24); row.value->setBounds(w - vw - 8, y + 3, vw, 24); }
        else if (k == Ctl::Seed) { row.a->setBounds(x, y + 3, 90, 24); row.value->setBounds(x + 96, y + 3, std::max(40, rest - 96), 24); }
        else if (k == Ctl::Toggle) row.a->setBounds(x, y + 3, 56, 24); else row.a->setBounds(x, y + 3, rest, 24);
    }
    apply.setBounds(f.removeFromRight(std::max(100, apply.idealWidth()))); f.removeFromRight(6); cancel.setBounds(f.removeFromRight(std::max(90, cancel.idealWidth())));
}
void PianoRoll::ToolPanel::build() {
    body.removeAllChildren(); rows.clear();
    struct Labels : juce::Component { ToolPanel* p; void paint(juce::Graphics& g) override { g.setFont(font(12.5f)); g.setColour(col::ink2); const int lw = std::min(112, p->body.getWidth() / 3 + 8); for (size_t i = 0; i < p->rows.size(); i++) g.drawFittedText(p->ctl[i].name, 10, p->rows[i].y, lw, 30, juce::Justification::centredLeft, 2, .9f); } };
    auto labels = std::make_unique<Labels>(); labels->p = this; labels->setInterceptsMouseClicks(false, false);
    for (auto& c : ctl) {
        Row row; const double cur = o[c.id];
        auto label = [&](const juce::String& t) { row.value = std::make_unique<juce::Label>(juce::String(), t); row.value->setFont(font(12)); row.value->setColour(juce::Label::textColourId, col::cool); row.value->setJustificationType(juce::Justification::centredRight); row.value->setBorderSize({}); body.addAndMakeVisible(*row.value); };
        if (c.kind == Ctl::Value) {
            auto bar = std::make_unique<ValueBar>(c.min, c.max, c.def, c.step, cur); label(c.fmt(cur)); auto* l = row.value.get(); bar->setTitle(c.name);
            bar->onChange = [this, id = c.id, fmt = c.fmt, l](double x) { o[id] = x; l->setText(fmt(x), juce::dontSendNotification); run(); }; row.a = std::move(bar);
        } else if (c.kind == Ctl::Choice) {
            auto box = std::make_unique<juce::ComboBox>(); int sel = 1; for (int i = 0; i < (int)c.opts.size(); i++) { box->addItem(c.opts[(size_t)i].first, i + 1); if (c.opts[(size_t)i].second == cur) sel = i + 1; } box->setSelectedId(sel, juce::dontSendNotification); box->setTitle(c.name); box->setWantsKeyboardFocus(false);
            box->onChange = [this, id = c.id, opts = c.opts, q = box.get()] { const int i = q->getSelectedId() - 1; if (i >= 0) { o[id] = opts[(size_t)i].second; run(); } }; row.a = std::move(box);
        } else if (c.kind == Ctl::Toggle) {
            auto b = std::make_unique<Btn>(nullptr, cur > 0 ? "An" : "Aus", c.name, std::function<void()>()); b->setToggleState(cur > 0, juce::dontSendNotification);
            b->onClick = [this, id = c.id, q = b.get()] { o[id] = o[id] > 0 ? 0 : 1; q->setButtonText(o[id] > 0 ? "An" : "Aus"); q->setToggleState(o[id] > 0, juce::dontSendNotification); run(); }; row.a = std::move(b);
        } else {
            label("#" + juce::String((int)cur)); row.value->setJustificationType(juce::Justification::centredLeft); auto b = std::make_unique<Btn>("dice", "Würfeln"_u, "Neues Zufallsmuster", std::function<void()>()); auto* l = row.value.get();
            b->onClick = [this, id = c.id, l] { o[id] = 1 + juce::Random::getSystemRandom().nextInt(9999); l->setText("#" + juce::String((int)o[id]), juce::dontSendNotification); run(); }; row.a = std::move(b);
        }
        body.addAndMakeVisible(*row.a); rows.push_back(std::move(row));
    }
    body.addAndMakeVisible(*labels); labels->setBounds(0, 0, 600, (int)ctl.size() * 30 + 8); labelLayer = std::move(labels);
}
void PianoRoll::ToolPanel::set(const std::string& id, double x) {
    for (size_t i = 0; i < ctl.size(); i++) if (ctl[i].id == id) {
        if (ctl[i].kind == Ctl::Value) static_cast<ValueBar&>(*rows[i].a).set(x);
        else { o[id] = x; if (ctl[i].kind == Ctl::Choice) for (int k = 0; k < (int)ctl[i].opts.size(); k++) if (ctl[i].opts[(size_t)k].second == x) static_cast<juce::ComboBox&>(*rows[i].a).setSelectedId(k + 1, juce::dontSendNotification); run(); }
    }
}
void PianoRoll::ToolPanel::run() {
    if (g->done()) return;
    r.v.opts[tool] = o;
    auto O = [this](const char* id) { const auto i = o.find(id); return i == o.end() ? 0.0 : i->second; };
    const std::vector<int>* scale = nullptr; int root = r.v.root;
    if (const auto* st = r.scaleSteps()) scale = st;
    std::vector<int> genScale { 0, 2, 3, 5, 7, 8, 10 }; if (gen && o.count("scale")) { genScale = theory::scales()[(size_t)juce::jlimit(0, (int)theory::scales().size() - 1, (int)O("scale"))].steps; }
    nt::GenOpts q; q.seed = (uint32_t)O("seed"); q.root = (int)O("root"); q.scale = genScale; q.bars = (int)O("bars"); q.bar = ctxBar; q.density = O("density"); q.gate = O("gate"); q.grid = o.count("grid") ? O("grid") : 24; q.leaps = O("leaps"); q.variation = O("variation"); q.human = O("human");
    q.oct = (int)O("oct"); q.range = (int)O("range"); q.prog = (int)O("prog"); q.style = (int)O("style"); q.voices = (int)O("voices"); q.rhythm = (int)O("rhythm"); q.role = (int)O("role"); q.bass = O("bass") > 0; q.smooth = O("smooth") > 0; q.fill = O("fill") > 0;
    auto apply1 = [&](const std::vector<PNote>& n) -> std::vector<PNote> {
        if (tool == "quantize") return nt::quantize(n, O("grid"), O("strength"), O("start") > 0, O("end") > 0, O("swing"));
        if (tool == "random") return nt::randomize(n, { (uint32_t)O("seed"), O("time"), O("len"), O("vel"), O("pan"), O("fine"), O("keys"), root, scale });
        if (tool == "arp") return nt::arpeggiate(n, { (int)O("mode"), O("rate"), O("gate"), (int)O("oct"), (int)O("repeat"), (uint32_t)O("seed"), O("accent") });
        if (tool == "strum") return nt::strum(n, O("amount"), (int)O("dir"), O("tension"), O("vel"), O("keepEnd") > 0);
        if (tool == "flam") return nt::flam(n, O("time"), (int)O("count"), O("vel"));
        if (tool == "chop") return nt::chop(n, O("rate"), O("gate"), O("fall"), O("absolute") > 0);
        if (tool == "legato") return nt::legato(n, (int)O("mode"), O("gap"), O("mult"), ctxEnd);
        if (tool == "transpose") return nt::transpose(n, (int)O("by"), (int)O("oct"), root, scale);
        if (tool == "range") return nt::limitRange(n, (int)O("lo"), (int)O("hi"));
        if (tool == "lfo") return nt::lfo(n, (nt::Prop)(int)O("prop"), (int)O("shape"), O("period"), O("depth"), O("phase"));
        if (tool == "swing") return nt::swing(n, O("amount"), O("grid"));
        if (tool == "claw") return nt::claw(n, O("period"), O("amount"));
        if (tool == "melody") return nt::genMelody(q);
        if (tool == "bass") return nt::genBass(q);
        if (tool == "chords") return nt::genChords(q);
        return nt::genDrums(q);
    };
    const bool keep = O("mode") > 0 && gen, all = tool == "drums" && O("target") > 0;
    std::map<std::string, std::vector<PNote>> result = base; std::vector<PNote> made;
    if (all) for (auto& [cid, role1] : kit) { std::vector<PNote> l; if (keep) for (auto& n : base[cid]) if (!n.step) l.push_back(n); q.role = role1; const auto d = nt::genDrums(q); l.insert(l.end(), d.begin(), d.end()); result[cid] = l; }
    else {
        made = apply1(src); std::vector<PNote> rest;
        if (gen) { if (keep) rest = base[channel]; } else { std::unordered_set<int64_t> ids; for (auto& n : src) ids.insert(n.uid); for (auto& n : base[channel]) if (!ids.count(n.uid)) rest.push_back(n); }
        rest.insert(rest.end(), made.begin(), made.end()); result[channel] = rest;
    }
    if (had) { r.v.sel.clear(); for (auto& n : made) r.v.sel.insert(n.uid); }
    bool differs = false; const auto& now = r.s.p();
    for (auto& pat : now.patterns) if (pat.id == pattern) for (size_t c = 0; c < now.channels.size(); c++) { const auto i = result.find(now.channels[c].id); if (i != result.end() && !PianoRoll::same(c < pat.notes.size() ? pat.notes[c] : std::vector<PNote>(), i->second)) differs = true; }
    if (differs) g->add(Notes, [&](tk::Project& p) {
        for (auto& pat : p.patterns) if (pat.id == pattern) for (size_t c = 0; c < p.channels.size(); c++) { const auto i = result.find(p.channels[c].id); if (i == result.end()) continue; if (pat.notes.size() <= c) pat.notes.resize(p.channels.size()); pat.notes[c] = i->second; nt::sortByTime(pat.notes[c]); }
    });
    r.redraw();
}

void PianoRoll::openTool(const std::string& id) {
    closeTool(true); closeProps(0); cancelDrag();
    const auto* def = toolDef(id); if (!def || !ok()) return;
    auto src = target(); if (!def->gen && src.empty()) { s.toast("Hier sind noch keine Noten"); return; }
    auto p = std::make_unique<ToolPanel>(*this);
    p->tool = id; p->context = shown; p->pattern = patternId(); p->channel = channelId(); p->gen = def->gen; p->had = !def->gen && !v.sel.empty(); if (!def->gen) p->src = src;
    p->title = str(def->name); p->note = def->gen ? juce::String() : p->had ? juce::String((int)src.size()) + " ausgewählt"_u : juce::String("alle Noten");
    p->ctxBar = bar(); p->ctxBars = std::max(1, (int)std::lround(patLen() / bar())); p->ctxEnd = v.hasTime ? v.tb : !v.sel.empty() ? 0 : patLen();
    for (auto& c : s.p().channels) { const int role = nt::drumRole(c.name); if (role >= 0) p->kit.push_back({ c.id, role }); }
    p->role = nt::drumRole(s.p().channels[(size_t)s.curChannel()].name);
    const auto& pat = s.p().patterns[(size_t)s.curPattern()];
    for (size_t c = 0; c < s.p().channels.size(); c++) if (id == "drums" || (int)c == s.curChannel()) p->base[s.p().channels[c].id] = c < pat.notes.size() ? pat.notes[c] : std::vector<PNote>();

    using C = ToolPanel::Ctl; auto& ctl = p->ctl;
    auto pct = [&](const char* i, const char* n, double d, double lo = 0, double hi = 1) { C c; c.id = i; c.name = str(n); c.min = lo; c.max = hi; c.def = d; c.fmt = [](double x) { return juce::String((int)std::lround(x * 100)) + " %"; }; ctl.push_back(c); };
    auto num = [&](const char* i, const char* n, double d, double lo, double hi, std::function<juce::String(double)> f = {}) { C c; c.id = i; c.name = str(n); c.min = lo; c.max = hi; c.def = d; c.step = 1; c.fmt = f ? f : [](double x) { return juce::String((int)std::lround(x)); }; ctl.push_back(c); };
    auto opt = [&](const char* i, const char* n, std::vector<std::pair<juce::String, double>> o, double d = 0) { C c; c.id = i; c.name = str(n); c.kind = C::Choice; c.opts = std::move(o); c.def = d; ctl.push_back(c); };
    auto list = [](const char* const* names, int n) { std::vector<std::pair<juce::String, double>> a; for (int i = 0; i < n; i++) a.push_back({ str(names[i]), (double)i }); return a; };
    auto toggle = [&](const char* i, const char* n, bool d) { C c; c.id = i; c.name = str(n); c.kind = C::Toggle; c.def = d; ctl.push_back(c); };
    auto seed = [&] { C c; c.id = "seed"; c.name = "Zufallsmuster"; c.kind = C::Seed; c.def = 1; ctl.push_back(c); };
    const std::vector<std::pair<juce::String, double>> div { { "1/4", 96 }, { "1/8", 48 }, { "1/8 T", 32 }, { "1/16", 24 }, { "1/16 T", 16 }, { "1/32", 12 }, { "1/64", 6 } };
    auto sign = [](double x) { return (x > 0 ? "+" : "") + juce::String((int)std::lround(x)); };
    auto unit = [](const char* pre, const char* post) { return [pre, post](double x) { return str(pre) + juce::String((int)std::lround(x)) + str(post); }; };
    auto name = [](double x) { return str(nt::noteName((int)std::lround(x))); };
    auto scaleCtl = [&] {
        std::vector<std::pair<juce::String, double>> r, sc; for (int k = 0; k < 12; k++) r.push_back({ nt::noteClass(k), (double)k });
        double def1 = 1; const auto& all = theory::scales(); for (int i = 0; i < (int)all.size(); i++) { sc.push_back({ str(all[(size_t)i].name), (double)i }); if (all[(size_t)i].id == (v.scale.empty() ? std::string("minor") : v.scale)) def1 = i; }
        opt("root", "Grundton", r, v.root); opt("scale", "Skala", sc, def1);
    };
    auto prog = [&] { opt("prog", "Akkordfolge", list(nt::kProgressions, 8)); };
    auto oldNotes = [&] { opt("mode", "Alte Noten", { { "ersetzen", 0 }, { "behalten", 1 } }); };
    if (id == "quantize") { opt("grid", "Raster", div, 24); pct("strength", "Stärke", 1); toggle("start", "Notenanfang", true); toggle("end", "Notenende", false); pct("swing", "Swing", 0); }
    else if (id == "random") { num("time", "Zeit", 3, 0, 48, unit("± ", " Ticks")); pct("vel", "Velocity", .12); pct("pan", "Panorama", 0); num("fine", "Feinstimmung", 0, 0, 100, unit("± ", " ct")); num("len", "Länge", 0, 0, 96, unit("± ", " Ticks")); num("keys", "Tonhöhe", 0, 0, 12, unit("± ", " HT")); seed(); }
    else if (id == "arp") { opt("mode", "Muster", list(nt::kArpShapes, 7)); opt("rate", "Tempo", div, 24); num("oct", "Oktaven", 1, 1, 4); pct("gate", "Gate", .85, .05, 1.2); num("repeat", "Wiederholung", 1, 1, 4); pct("accent", "Akzent", 0); seed(); }
    else if (id == "strum") { num("amount", "Dauer", 12, 0, 96, unit("", " Ticks")); opt("dir", "Richtung", { { "Aufwärts"_u, 0 }, { "Abwärts"_u, 1 }, { "Abwechselnd", 2 } }); pct("tension", "Beschleunigung", 0, -1, 1); pct("vel", "Velocity-Abfall", .15); toggle("keepEnd", "Notenende halten", true); }
    else if (id == "flam") { num("time", "Abstand", 6, 1, 24, unit("", " Ticks")); num("count", "Vorschläge", 1, 1, 4); pct("vel", "Pegel", .5, .1, 1); }
    else if (id == "chop") { opt("rate", "Raster", div, 24); pct("gate", "Gate", .9, .05, 1); pct("fall", "Velocity-Verlauf", 0, -1, 1); toggle("absolute", "Am Taktraster", false); }
    else if (id == "legato") { opt("mode", "Modus", { { "Bis zur nächsten Note"_u, 0 }, { "Länge skalieren"_u, 1 } }); num("gap", "Lücke", 0, -24, 48, unit("", " Ticks")); C c; c.id = "mult"; c.name = "Faktor"; c.min = .1; c.max = 3; c.def = 1; c.fmt = [](double x) { return "× "_u + juce::String(x, 2); }; ctl.push_back(c); }
    else if (id == "transpose") { num("by", scaleSteps() ? "Skalenstufen" : "Halbtöne", 0, -24, 24, sign); num("oct", "Oktaven", 0, -4, 4, sign); }
    else if (id == "range") { num("lo", "Tiefste Note", 48, 0, 127, name); num("hi", "Höchste Note", 71, 0, 127, name); }
    else if (id == "lfo") { opt("prop", "Ziel", { { "Velocity", 0 }, { "Panorama", 1 }, { "Feinstimmung", 2 } }, v.prop); opt("shape", "Form", list(nt::kLfoShapes, 5)); opt("period", "Periode", { { "2 Takte", 768 }, { "1 Takt", 384 }, { "1/2", 192 }, { "1/4", 96 }, { "1/8", 48 }, { "3 Steps", 72 } }, 384); pct("depth", "Tiefe", .4); pct("phase", "Phase", 0); }
    else if (id == "swing") { pct("amount", "Stärke", .5); opt("grid", "Raster", { { "1/8", 48 }, { "1/16", 24 }, { "1/32", 12 } }, 24); }
    else if (id == "claw") { opt("period", "Periode", { { "Takt", 384 }, { "1/2", 192 }, { "1/4", 96 }, { "1/8", 48 } }, 96); pct("amount", "Verzerrung", .3, -1, 1); }
    else if (id == "melody") { seed(); scaleCtl(); prog(); num("bars", "Takte", p->ctxBars, 1, 16); pct("density", "Dichte", .5); num("oct", "Oktave", 5, 2, 8); num("range", "Umfang", 7, 2, 14, unit("", " Stufen")); pct("leaps", "Sprünge", .3); pct("gate", "Gate", .9, .1, 1); opt("grid", "Raster", { { "1/8", 48 }, { "1/16", 24 }, { "1/8 T", 32 } }, 24); oldNotes(); }
    else if (id == "bass") { seed(); scaleCtl(); prog(); opt("style", "Stil", list(nt::kBassStyles, 6), 3); num("bars", "Takte", p->ctxBars, 1, 16); num("oct", "Oktave", 3, 1, 6); pct("gate", "Gate", .85, .1, 1); pct("variation", "Variation", .3); oldNotes(); }
    else if (id == "chords") { seed(); scaleCtl(); prog(); num("bars", "Takte", std::max(4, p->ctxBars), 1, 16); num("voices", "Stimmen", 3, 2, 6); opt("rhythm", "Rhythmus", list(nt::kChordRhythms, 5)); num("oct", "Oktave", 5, 2, 7); toggle("smooth", "Enge Stimmführung", true); toggle("bass", "Basston dazu", false); oldNotes(); }
    else { seed(); opt("target", "Ziel", { { "Dieser Channel", 0 }, { "Alle erkannten Drum-Channels", 1 } }, p->kit.size() > 1 ? 1 : 0); opt("role", "Rolle (dieser Channel)", list(nt::kDrumRoles, 6), std::max(0, p->role)); opt("style", "Stil", list(nt::kDrumStyles, 6)); num("bars", "Takte", p->ctxBars, 1, 16); pct("density", "Dichte", .5); pct("human", "Dynamik", .4); toggle("fill", "Fill am Ende", true); oldNotes(); }
    const auto saved = v.opts[id];
    for (auto& c : ctl) { const bool fixed = c.id == "bars" || c.id == "role" || c.id == "target" || c.id == "root" || c.id == "scale"; const auto it = saved.find(c.id); p->o[c.id] = !fixed && it != saved.end() ? it->second : c.def; }
    p->g = s.gesture(p->title); p->selBefore = v.sel;
    panel = std::move(p); addAndMakeVisible(*panel); panel->build(); panel->place(*this); panel->resized(); panel->run();
    if (def->gen) { v.sx = 0; bound(); centre(false); redraw(); }
}
void PianoRoll::setToolValue(const std::string& id, double x) { if (panel) panel->set(id, x); }
void PianoRoll::closeTool(bool apply) {
    if (!panel) return; auto p = std::move(panel); p->setVisible(false); p->busy = true;
    // Apply without any change leaves no undo step
    bool none = apply && p->g && !p->g->done(); if (none) for (auto& [cid, l] : p->base) if (!unchanged(p->g->start(), p->pattern, cid)) none = false;
    if (apply) { if (none) p->g->cancel(); p->g.reset(); } else { v.sel = p->selBefore; if (p->g) p->g->cancel(); p->g.reset(); }
    redraw();
}

/* ---------- note properties ---------- */
PianoRoll::Props::Props(PianoRoll& x, const PNote& n, std::vector<int64_t> list) : r(x), uid(n.uid), ids(std::move(list)), vel(.01, 1, .8, 0, n.vel), pan(-1, 1, 0, 0, n.pan), fine(-100, 100, 0, 1, n.fine) {
    const int k = (int)std::lround(n.key); title = ids.size() > 1 ? juce::String((int)ids.size()) + " Noten bearbeiten" : "Note " + str(nt::noteName(k));
    addAndMakeVisible(box); box.setInterceptsMouseClicks(false, false);
    auto value = [this](juce::Label& l, ValueBar& b, std::function<juce::String(double)> f) { l.setFont(font(12)); l.setColour(juce::Label::textColourId, col::cool); l.setJustificationType(juce::Justification::centredRight); l.setBorderSize({}); l.setText(f(b.get()), juce::dontSendNotification); b.onChange = [&l, f](double v) { l.setText(f(v), juce::dontSendNotification); }; addAndMakeVisible(l); addAndMakeVisible(b); };
    value(velV, vel, [](double v) { return juce::String((int)std::lround(v * 100)) + " %"; });
    value(panV, pan, [](double v) { return std::abs(v) < .005 ? juce::String("Mitte") : juce::String((int)std::lround(std::abs(v) * 100)) + " % " + (v < 0 ? "L" : "R"); });
    value(fineV, fine, [](double v) { return (v > 0 ? "+" : "") + juce::String((int)std::lround(v)) + " ct"; });
    auto field = [this](juce::TextEditor& t, const juce::String& v, const char* name, const juce::String& tip) { t.setFont(font(14)); t.setText(v, false); t.setTitle(str(name)); t.setTooltip(tip); t.setSelectAllWhenFocused(true); t.onReturnKey = [this] { r.closeProps(1); }; t.onEscapeKey = [this] { r.closeProps(0); }; addAndMakeVisible(t); };
    field(key, str(nt::noteName(k)), "Tonhöhe", "z. B. C#5 oder 61"); field(start, str(nt::fmtPos(n.t, r.bar())), "Start", "Takt:Step:Tick"); field(length, str(nt::fmtLen(n.d)), "Länge", "Steps:Ticks");
    slide.setToggleState(n.slide, juce::dontSendNotification); mute.setToggleState(n.mute, juce::dontSendNotification); addAndMakeVisible(slide); addAndMakeVisible(mute);
    for (auto* b : { &cancel, &del, &okay }) addAndMakeVisible(*b); okay.setToggleState(true, juce::dontSendNotification);
    auto later = [this](int res) { juce::MessageManager::callAsync([p = juce::Component::SafePointer<Props>(this), res] { if (p) p->r.closeProps(res); }); };
    cancel.onClick = [later] { later(0); }; del.onClick = [later] { later(2); }; okay.onClick = [later] { later(1); };
}
void PianoRoll::Props::resized() {
    const int w = std::min(440, getWidth() - 8), rh = juce::jlimit(22, 32, (getHeight() - 30) / 8), extra = ids.size() > 1 ? 20 : 0, h = std::min(getHeight() - 4, rh * 8 + 24 + extra);
    panelArea = { (getWidth() - w) / 2, (getHeight() - h) / 2, w, h }; box.setBounds(panelArea);
    auto a = panelArea.reduced(14, 8); a.removeFromTop(rh);
    const int lw = w < 380 ? 82 : 110;
    for (auto [b, l] : { std::pair<ValueBar*, juce::Label*> { &vel, &velV }, { &pan, &panV }, { &fine, &fineV } }) { auto row = a.removeFromTop(rh); row.removeFromLeft(lw); l->setBounds(row.removeFromRight(64)); b->setBounds(row.reduced(4, 2)); }
    a.removeFromTop(rh * 3 / 4);
    { auto row = a.removeFromTop(rh); const int c = row.getWidth() / 3; key.setBounds(row.removeFromLeft(c).reduced(0, 1).withTrimmedRight(8)); start.setBounds(row.removeFromLeft(c).withTrimmedRight(8).reduced(0, 1)); length.setBounds(row.reduced(0, 1)); }
    { auto row = a.removeFromTop(rh + 4); slide.setBounds(row.removeFromLeft(120)); mute.setBounds(row.removeFromLeft(90)); }
    a.removeFromTop(extra);
    auto f = a.removeFromBottom(std::min(30, rh)); okay.setBounds(f.removeFromRight(90)); f.removeFromRight(6); del.setBounds(f.removeFromRight(del.idealWidth() + 6)); f.removeFromRight(6); cancel.setBounds(f.removeFromRight(cancel.idealWidth() + 6));
}
void PianoRoll::Props::paint(juce::Graphics& g) {
    g.fillAll(juce::Colours::black.withAlpha(.45f)); const auto p = panelArea.toFloat(); g.setColour(col::panel); g.fillRoundedRectangle(p, 7); g.setColour(col::line2); g.drawRoundedRectangle(p.reduced(.5f), 7, 1);
    g.setColour(col::ink); g.setFont(font(15, true)); g.drawText(title, panelArea.getX() + 14, panelArea.getY() + 6, panelArea.getWidth() - 28, vel.getY() - panelArea.getY() - 8, juce::Justification::centredLeft, true);
    g.setFont(font(12.5f)); g.setColour(col::ink2); const char* names[3] = { "Velocity", "Panorama", "Feinstimmung" }; const ValueBar* bars[3] = { &vel, &pan, &fine };
    for (int i = 0; i < 3; i++) g.drawText(names[i], panelArea.getX() + 14, bars[i]->getY(), 100, bars[i]->getHeight(), juce::Justification::centredLeft, true);
    const std::pair<const juce::TextEditor*, const char*> f[3] = { { &key, "Tonhöhe" }, { &start, "Start (Takt:Step)" }, { &length, "Länge (Step:Tick)" } };
    for (auto& [t, n] : f) g.drawText(str(n), t->getX(), t->getY() - 17, t->getWidth() + 6, 16, juce::Justification::centredLeft, true);
    if (ids.size() > 1) { g.setColour(col::ink3); g.drawFittedText("Tonhöhe, Start und Länge gelten nur für die angeklickte Note."_u, panelArea.getX() + 14, slide.getBottom(), panelArea.getWidth() - 28, 20, juce::Justification::centredLeft, 2); }
}
juce::Component* PianoRoll::propsDialog() { return props.get(); }
void PianoRoll::openProps(int64_t uid) {
    closeProps(0); closeTool(true); const auto* n = note(uid); if (!n) return;
    std::vector<int64_t> ids { uid }; if (v.sel.count(uid) && v.sel.size() > 1) { ids.clear(); for (auto& m : selected()) ids.push_back(m.uid); }
    props = std::make_unique<Props>(*this, *n, ids); addAndMakeVisible(*props); props->setBounds(getLocalBounds()); if (isShowing()) props->key.grabKeyboardFocus();
}
void PianoRoll::closeProps(int result) {
    if (!props) return; const auto d = std::move(props); d->setVisible(false); if (isShowing()) grabKeyboardFocus(); if (result == 0) return;
    const std::unordered_set<int64_t> ids(d->ids.begin(), d->ids.end()); const auto uid = d->uid;
    if (result == 2) { for (auto id : ids) v.sel.erase(id); change(ids.size() > 1 ? "Noten löschen"_u : "Note löschen"_u, [&](std::vector<PNote>& l) { std::erase_if(l, [&](const PNote& n) { return ids.count(n.uid) > 0; }); }); return; }
    const auto k = nt::parseKey(utf8(d->key.getText())); const auto t = nt::parsePos(utf8(d->start.getText()), bar()), len = nt::parseLen(utf8(d->length.getText()));
    if (!k || !t || !len) s.toast("Eingabe nicht verstanden: Wert bleibt unverändert"_u);
    const float vel = (float)d->vel.get(), pan = (float)d->pan.get(), fine = (float)d->fine.get(); const bool slide = d->slide.getToggleState(), mute = d->mute.getToggleState();
    // the fields show rounded values: only what was changed counts
    const auto* old = note(uid); if (!old) return;
    const bool newKey = k && *k != (int)std::lround(old->key), newT = t && d->start.getText() != str(nt::fmtPos(old->t, bar())), newLen = len && d->length.getText() != str(nt::fmtLen(old->d));
    change("Noteneigenschaften", [&](std::vector<PNote>& l) {
        for (auto& m : l) if (ids.count(m.uid)) {
            m.vel = vel; m.pan = pan; m.fine = fine; m.slide = slide; m.mute = mute;
            if (m.uid == uid) { if (newKey) m.key = (float)*k; if (newT) m.t = *t; if (newLen) m.d = *len; if (newKey || newT || newLen) m.step = false; }
            if (m.slide) m.step = false;
        }
    });
}
} // namespace ui
