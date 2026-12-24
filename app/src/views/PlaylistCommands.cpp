// Playlist commands, context menus, shortcuts and drop targets.
#include "views/PlaylistParts.h"
#include "tk/stems.h"
#include "views/SampleEditor.h"
#include <cmath>

namespace ui {
using tk::PClip; using tk::Project;
namespace {
double floorTo(double t, double g) { return g > 0 ? std::floor(t / g) * g : std::floor(t); }
const juce::String kAudioFiles = "wav;aif;aiff;flac;ogg;mp3;mp4;m4a";
std::string autoIdOf(const Project& p, const PClip& c) { return c.type == PClip::Auto && c.ref >= 0 ? p.autos[(size_t)c.ref].id : std::string(); }
int autoIndex(const Project& p, const std::string& id) { for (size_t i = 0; i < p.autos.size(); i++) if (p.autos[i].id == id) return (int)i; return -1; }
}

void PlaylistView::change(const juce::String& label, uint32_t what, const std::function<void(Project&)>& f) { s.edit(label, what, f); }
void PlaylistView::select(ct::Ids ids) { selection = std::move(ids); canvas->repaint(); }
std::string PlaylistView::sourceId(const PClip& c) const {
    if (c.type == PClip::Audio) return c.sample; const auto& p = s.p();
    if (c.type == PClip::Pattern) return c.ref >= 0 && c.ref < (int)p.patterns.size() ? p.patterns[(size_t)c.ref].id : ""; return autoIdOf(p, c);
}
void PlaylistView::setSource(PClip::Type type, const std::string& id) {
    if (s.ui.source.type == type && s.ui.source.id == id) return; s.ui.source = { type, id }; if (type == PClip::Pattern) { s.ui.pattern = id; s.flush(); } s.uiChanged();
}
/** what a click with the draw tool would place; d = 0 if there is no source */
PClip PlaylistView::sourceClip(const Project& p, int track, double t) const {
    const auto& src = s.ui.source; PClip none {}; none.d = 0;
    if (src.type == PClip::Audio) return p.sample(src.id) ? ct::makeClip(p, PClip::Audio, -1, src.id, track, t) : none;
    const int i = src.type == PClip::Auto ? s.autom(src.id) : s.pattern(src.id);
    return i >= 0 ? ct::makeClip(p, src.type, i, {}, track, t) : none;
}
void PlaylistView::placeAt(int track, double t) {
    auto c = sourceClip(s.p(), std::max(0, track), t); if (c.d <= 0) return; if (track < 0) c.track = tk::ops::freeTrack(s.p(), c.t, c.d);
    change("Clip setzen", Playlist, [&](Project& x) { ct::addClip(x, c); }); curTrack = c.track; select({ c.uid });
}

/* ---------- selection commands ---------- */
void PlaylistView::selectAll() { ct::Ids all; for (const auto& c : s.p().clips) all.insert(c.uid); select(std::move(all)); }
void PlaylistView::removeSelected() { if (selection.empty()) return; const auto ids = selection; selection.clear(); change("Clips löschen"_u, Playlist, [&](Project& x) { ct::removeClips(x, ids); }); }
void PlaylistView::copy() {
    const auto l = ct::pick(s.p(), selection); if (l.empty()) return; clipboard.clear(); for (const auto& c : l) clipboard.push_back({ c, sourceId(c) }); pastePos.reset(); s.hint(juce::String((int)l.size()) + " Clips kopiert");
}
void PlaylistView::cut() { if (selection.empty()) return; copy(); removeSelected(); }
void PlaylistView::paste(std::optional<double> where) {
    std::vector<PClip> l;
    for (auto [c, id] : clipboard) {   // patterns and automations may have moved or gone since copying
        if (c.type == PClip::Audio) { if (!s.p().sample(c.sample)) continue; } else { c.ref = c.type == PClip::Pattern ? s.pattern(id) : s.autom(id); if (c.ref < 0) continue; }
        l.push_back(c);
    }
    const auto b = ct::bounds(l); if (!b.any) return;
    const double bar = s.p().barTicks(), gr = grid({}), g = gr > 0 ? gr : 1, len = std::max(g, std::ceil((b.b - b.a) / g) * g), pos = s.ui.song ? s.tick() : 0;
    double t = where ? *where : pastePos && *pastePos == pos && pasteAt ? *pasteAt + len : pos > 0 ? floorTo(pos, g) : floorTo(b.a, g) + len;
    const double base = std::min(b.a - floorTo(b.a, g), g);
    std::vector<int64_t> uids; for (size_t i = 0; i < l.size(); i++) uids.push_back(tk::newUid());
    change("Einfügen"_u, Playlist, [&](Project& x) { ct::cloneClips(x, l, std::round(t + base - b.a), 0, &uids); });
    pastePos = pos; pasteAt = t; select({ uids.begin(), uids.end() });
    if (X(t + b.b - b.a) > canvas->getWidth() || X(t) < headW) { vx = std::max(0.0, t - bar); clampView(); canvas->repaint(); }
}
void PlaylistView::duplicate() {
    if (selection.empty()) return; std::vector<int64_t> made; const double g = grid({});
    change("Clips wiederholen", Playlist, [&](Project& x) { made = ct::duplicateAfter(x, selection, g > 0 ? g : 1); }); select({ made.begin(), made.end() });
}
void PlaylistView::nudge(double dt, int dTrack) {
    if (selection.empty()) return; std::map<int64_t, ct::Pos> orig; for (const auto& c : ct::pick(s.p(), selection)) orig[c.uid] = { c.t, c.track };
    change("Clips verschieben", Playlist, [&](Project& x) { ct::moveClips(x, orig, dt, dTrack); });
}
void PlaylistView::muteSelected() {
    const auto l = ct::pick(s.p(), selection); if (l.empty()) return; const bool v = !std::all_of(l.begin(), l.end(), [](const PClip& c) { return c.mute; });
    change(v ? "Clips stummschalten" : "Stummschaltung aufheben", Playlist, [&](Project& x) { for (auto& c : x.clips) if (selection.count(c.uid)) c.mute = v; });
}
void PlaylistView::uniqueSelected() {
    const auto l = ct::pick(s.p(), selection); if (std::all_of(l.begin(), l.end(), [](const PClip& c) { return c.type == PClip::Audio; })) return;
    const auto ids = selection; change("Eigene Kopie", Playlist | Patterns | Autos | Notes, [&](Project& x) { ct::makeUnique(x, ids); });
    for (const auto& c : ct::pick(s.p(), ids)) if (c.type != PClip::Audio) { setSource(c.type, sourceId(c)); break; }
    s.toast("Clip hat jetzt eine eigene Kopie");
}
void PlaylistView::splitSelected(double t) {
    std::vector<int64_t> made; bool any = false; for (const auto& c : ct::pick(s.p(), selection)) any |= c.t < std::round(t) && c.t + c.d > std::round(t); if (!any) return;
    change("Clips schneiden", Playlist, [&](Project& x) { made = ct::splitAt(x, selection, t); }); selection.insert(made.begin(), made.end()); canvas->repaint();
}
void PlaylistView::loopSelection() {
    const auto b = ct::bounds(s.p(), selection); if (!b.any) return;
    change("Loop auf Auswahl", Playlist, [&](Project& x) { x.loopOn = true; x.loopA = b.a; x.loopB = b.b; }); s.setSong(true); syncLoop();
}
void PlaylistView::crossfadeSelected() {
    bool any = false; for (const auto& o : ct::overlapsOf(s.p())) any |= selection.count(o.a) || selection.count(o.b);
    if (!any) { s.hint("Für einen Crossfade müssen sich zwei Audio-Clips auf einer Spur überlappen."_u); return; }
    change("Crossfade", Playlist, [&](Project& x) { ct::crossfade(x, selection); });
}
void PlaylistView::makeTransition(ct::Pair pair, ct::Transition kind) {
    std::vector<int64_t> made; change("Übergang"_u, Playlist | Autos | Mixer, [&](Project& x) { made = ct::transition(x, pair, kind); });
    if (kind != ct::Transition::Fade && made.empty()) s.toast("Kein freier Effekt-Slot: nur der Crossfade wurde angelegt");
    else s.hint(kind == ct::Transition::Fade ? "Crossfade angelegt" : "Übergang angelegt, die Kurven sind frei bearbeitbar"_u);
    if (kind != ct::Transition::Fade) s.setSong(true);
}
void PlaylistView::mergeSelected() {
    const auto l = ct::pick(s.p(), selection); if (std::none_of(l.begin(), l.end(), [](const PClip& c) { return c.type == PClip::Pattern; })) return;
    int64_t made = 0; change("Pattern aus Auswahl", Playlist | Patterns | Notes, [&](Project& x) { made = ct::patternFromClips(x, selection); });
    if (const auto* c = ct::find(s.p(), made)) { const auto id = sourceId(*c); select({ made }); setSource(PClip::Pattern, id); }
}

/* ---------- opening and dialogs ---------- */
void PlaylistView::openClip(int64_t u) {
    const auto* c = ct::find(s.p(), u); if (!c) return;
    if (c->type == PClip::Pattern) {
        const auto& p = s.p(); const auto& q = p.patterns[(size_t)c->ref]; int ch = s.curChannel(); if (ch < 0 || ch >= (int)q.notes.size() || q.notes[(size_t)ch].empty()) for (int i = 0; i < (int)q.notes.size(); i++) if (!q.notes[(size_t)i].empty()) { ch = i; break; }
        if (ch >= 0 && ch < (int)p.channels.size()) s.ui.channel = p.channels[(size_t)ch].id;
        s.ui.pattern = q.id; s.ui.source = { PClip::Pattern, q.id }; s.flush(); s.uiChanged(); s.openView("pianoroll");
    } else if (c->type == PClip::Audio) { if (openSampleEditorHook) { const std::string sample = c->sample; openSampleEditorHook(s, sample, u); } else showProperties(u); }
    else toggleTall(c->track);
}
void PlaylistView::soloTrack(int i) {
    if (i < 0 || i >= (int)s.p().tracks.size()) return;
    change("Spur solo", Playlist, [i](Project& x) { const bool v = !x.tracks[(size_t)i].solo; for (auto& t : x.tracks) t.solo = false; x.tracks[(size_t)i].solo = v; if (v) x.tracks[(size_t)i].mute = false; });
}
void PlaylistView::renameTrack(int i) {
    if (i < 0 || i >= (int)s.p().tracks.size()) return; const auto id = s.p().tracks[(size_t)i].id;
    ask("Spur umbenennen", str(s.p().tracks[(size_t)i].name), [this, i](juce::String n) { if (n.trim().isNotEmpty() && i < (int)s.p().tracks.size()) change("Spur umbenennen", Playlist, [&](Project& x) { x.tracks[(size_t)i].name = utf8(n.trim()); }); });
}
void PlaylistView::renameSource(PClip::Type type, const std::string& id) {
    if (type == PClip::Audio && !s.p().samples.count(id)) return s.toast("Mitgelieferte Samples behalten ihren Namen");
    PClip q {}; q.type = type; q.sample = id; q.ref = type == PClip::Pattern ? s.pattern(id) : type == PClip::Auto ? s.autom(id) : -1;
    ask("Umbenennen", nameOf(q), [this, type, id](juce::String n) {
        const auto name = utf8(n.trim()); if (name.empty()) return;
        if (type == PClip::Audio) { if (s.p().samples.count(id)) change("Sample umbenennen", Samples | Playlist, [&](Project& x) { auto copy = std::make_shared<tk::Sample>(*x.samples[id]); copy->name = name; x.samples[id] = copy; }); return; }
        const int i = type == PClip::Pattern ? s.pattern(id) : s.autom(id); if (i < 0) return;
        change("Umbenennen", (type == PClip::Pattern ? Patterns : Autos) | Playlist, [&](Project& x) { if (type == PClip::Pattern) x.patterns[(size_t)i].name = name; else x.autos[(size_t)i].name = name; });
    });
}
void PlaylistView::addMarker(double t, const juce::String& name) {
    change("Marker setzen", Playlist, [&](Project& x) { x.markers.push_back({ std::round(t), utf8(name) }); std::stable_sort(x.markers.begin(), x.markers.end(), [](const tk::PMarker& a, const tk::PMarker& b) { return a.t < b.t; }); });
}
void PlaylistView::curveCommand(const std::string& id, const juce::String& label, const std::function<void(tk::PAuto&)>& f) {
    if (autoIndex(s.p(), id) < 0) return;
    change(label, Autos, [&](Project& x) { auto& a = x.autos[(size_t)autoIndex(x, id)]; f(a); std::stable_sort(a.pts.begin(), a.pts.end(), [](const tk::PAutoPoint& p, const tk::PAutoPoint& q) { return p.t < q.t; }); });
}
void PlaylistView::pointValue(int64_t u, int i) {
    const auto* c = ct::find(s.p(), u); if (!c || c->type != PClip::Auto) return; const auto id = autoIdOf(s.p(), *c); const auto& a = s.p().autos[(size_t)c->ref]; if (i < 0 || i >= (int)a.pts.size()) return;
    const bool known = a.addr.kind != tk::ParamAddr::None; const auto d = a.addr.def; const bool pct = !known || d.unit == "%"; const double cur = known ? d.denorm(a.pts[(size_t)i].v) * (pct ? 100 : 1) : a.pts[(size_t)i].v * 100;
    ask("Wert am Punkt", juce::String(cur, 3).trimCharactersAtEnd("0").trimCharactersAtEnd("."), [this, id, i, d, known, pct](juce::String t) {
        t = t.replaceCharacter(',', '.').trim(); if (!t.containsAnyOf("0123456789")) return; const double f = t.getDoubleValue();
        curveCommand(id, "Automationswert", [&](tk::PAuto& au) { if (i < (int)au.pts.size()) au.pts[(size_t)i].v = juce::jlimit(0.f, 1.f, known ? d.norm((float)(pct ? f / 100 : f)) : (float)f / 100); });
    }, known ? str(tk::ops::displayName(s.p(), a.addr) + ", " + tk::ops::format(d, d.min) + " bis " + tk::ops::format(d, d.max)) : juce::String("In Prozent, 0 bis 100"));
}

/* ---------- automation ---------- */
void PlaylistView::targets(juce::PopupMenu& m, const std::function<void(std::string)>& f) {
    const auto& p = s.p();
    auto item = [&](juce::PopupMenu& to, const std::string& path, const juce::String& name = {}) { const auto a = p.resolve(path); if (a.kind != tk::ParamAddr::None) to.addItem(name.isNotEmpty() ? name : str(a.def.name), [f, path] { f(path); }); };
    for (const char* g : { "tempo", "swing", "masterPitch", "xfade" }) item(m, g);
    m.addSeparator();
    juce::PopupMenu channels, mixer;
    for (const auto& c : p.channels) {
        juce::PopupMenu x; const auto base = "ch/" + c.id + "/"; item(x, base + "vol"); item(x, base + "pan"); item(x, base + "pitch"); item(x, base + "on"); x.addSeparator();
        if (const auto* d = s.instrument(c.type)) for (const auto& q : d->params) item(x, base + "p/" + q.id);
        juce::PopupMenu arp, echo; for (const char* k : { "arpMode", "arpRate", "arpOct", "arpGate" }) item(arp, base + k); for (const char* k : { "echoN", "echoTime", "echoFb", "echoPitch" }) item(echo, base + k);
        x.addSeparator(); x.addSubMenu("Arpeggiator", arp); x.addSubMenu("Echo", echo);
        channels.addSubMenu(str(c.name), x);
    }
    for (size_t i = 0; i < p.inserts.size(); i++) {
        juce::PopupMenu x; const auto base = "mx/" + std::to_string(i) + "/"; for (const char* k : { "vol", "pan", "width", "eqL", "eqM", "eqH", "on" }) item(x, base + k);
        for (const auto& fx : p.inserts[i].fx) if (const auto* d = fx.type.empty() ? nullptr : s.effect(fx.type)) { juce::PopupMenu y; item(y, base + "fx/" + fx.id + "/~on"); item(y, base + "fx/" + fx.id + "/~mix"); for (const auto& q : d->params) item(y, base + "fx/" + fx.id + "/" + q.id); x.addSubMenu(str(d->name), y); }
        mixer.addSubMenu(str(p.inserts[i].name), x);
    }
    m.addSubMenu("Channels", channels, !p.channels.empty()); m.addSubMenu("Mixer", mixer);
}
void PlaylistView::createAutomation(const std::string& path, int track, double t, double len) {
    if (s.p().resolve(path).kind == tk::ParamAddr::None) return; std::string id; int64_t uid = 0;
    change("Automation anlegen", Autos | Playlist, [&](Project& x) {
        const double L = len > 0 ? len : x.barTicks() * 4; const int i = tk::ops::addAuto(x, path, L); if (i < 0) return;
        auto c = ct::makeClip(x, PClip::Auto, i, {}, 0, t, L); c.track = track >= 0 ? track : tk::ops::freeTrack(x, c.t, L); uid = c.uid; id = x.autos[(size_t)i].id; ct::addClip(x, c);
    });
    if (id.empty()) return; select({ uid }); setSource(PClip::Auto, id);
}

/* ---------- menus ---------- */
Menu PlaylistView::curveMenu(const std::string& id, int64_t clip) {
    Menu m;
    auto mode = [this, id](const juce::String& label, bool hold, bool smooth, bool straight) { curveCommand(id, label, [=](tk::PAuto& a) { for (auto& q : a.pts) { q.hold = hold; q.smooth = smooth; if (straight) q.c = 0; } }); };
    m.item("Formen und LFO …"_u, [this, id, clip] { showShapes(id, clip); }).sep()
        .item("Alle Punkte linear", [mode] { mode("Lineare Kurve", false, false, true); }).item("Alle Punkte weich", [mode] { mode("Weiche Kurve", false, true, false); }).item("Alle Punkte als Stufen", [mode] { mode("Stufen", true, false, false); }).sep()
        .item("Vertikal spiegeln", [this, id] { curveCommand(id, "Automation spiegeln", [](tk::PAuto& a) { a.pts = ct::flipV(a.pts); }); })
        .item("Horizontal spiegeln", [this, id] { curveCommand(id, "Automation umkehren", [](tk::PAuto& a) { a.pts = ct::flipH(a.pts, a.len); }); })
        .item("Wertebereich skalieren …"_u, [this, id] { showScale(id); })
        .item("Doppelt so schnell", [this, id] { curveCommand(id, "Automation stauchen", [](tk::PAuto& a) { a.len = std::round(a.len / 2); a.pts = ct::scaleT(a.pts, .5); }); })
        .item("Halb so schnell", [this, id] { curveCommand(id, "Automation dehnen", [](tk::PAuto& a) { a.len *= 2; a.pts = ct::scaleT(a.pts, 2); }); })
        .item("Punkte ausdünnen"_u, [this, id] { curveCommand(id, "Punkte ausdünnen"_u, [](tk::PAuto& a) { a.pts = ct::thin(a.pts, .015); }); }).sep();
    juce::PopupMenu t; targets(t, [this, id](std::string path) { curveCommand(id, "Automationsziel", [&](tk::PAuto& a) { a.target = path; a.addr = s.p().resolve(path); a.name = tk::ops::displayName(s.p(), a.addr); }); });
    m.sub("Ziel ändern"_u, t); return m;
}
Menu PlaylistView::clipMenu(int64_t u, std::optional<double> t) {
    Menu m; const auto* c = ct::find(s.p(), u); if (!c) return m;
    if (!selection.count(u)) select({ u });
    const PClip cp = *c; const auto all = ct::pick(s.p(), selection); const double pos = s.ui.song ? s.tick() : 0; const std::string src = sourceId(cp);
    const bool crosses = s.ui.song && std::any_of(all.begin(), all.end(), [&](const PClip& q) { return q.t < pos && q.t + q.d > pos; });
    m.head(nameOf(cp) + (all.size() > 1 ? " (" + juce::String((int)all.size()) + ")" : juce::String()));
    m.item(cp.type == PClip::Pattern ? juce::String("Im Piano Roll öffnen"_u) : cp.type == PClip::Audio ? juce::String(openSampleEditorHook ? "Im Sample-Editor öffnen"_u : "Audio-Eigenschaften …"_u) : tall.count(cp.track) ? juce::String("Automation verkleinern") : juce::String("Automation vergrößern"_u), [this, u] { openClip(u); }, true, false, "Doppelklick");
    if (cp.type == PClip::Audio) {
        if (openSampleEditorHook) m.item("Audio-Eigenschaften …"_u, [this, u] { showProperties(u); });
        bool overlap = false; for (const auto& o : ct::overlapsOf(s.p())) overlap |= o.a == u || o.b == u;
        m.item("Crossfade", [this] { crossfadeSelected(); }, overlap);
        if (const auto pair = ct::transitionPair(s.p(), u, selection); pair.a) {
            juce::PopupMenu x; const std::pair<const char*, ct::Transition> kinds[] = { { "Nur Crossfade", ct::Transition::Fade }, { "Mit Bass-Tausch", ct::Transition::BassSwap }, { "Mit Filterfahrt", ct::Transition::Filter }, { "Über die Lautstärkeregler", ct::Transition::Volume } };
            for (const auto& [name, kind] : kinds) x.addItem(str(name), [this, pair = pair, kind = kind] { makeTransition(pair, kind); });
            m.sub("Übergang"_u, x);
        }
        juce::PopupMenu shapeMenu; for (int k = 0; k < 2; k++) shapeMenu.addItem(k ? "Gleiche Lautheit" : "Linear", true, cp.fadeShape == k, [this, k] { const auto ids = selection; change("Blendenform", Playlist, [&](Project& x) { for (auto& q : x.clips) if (ids.count(q.uid) && q.type == PClip::Audio) q.fadeShape = k; }); });
        m.sub("Blendenform", shapeMenu);
        juce::PopupMenu x; const auto base = "mx/" + std::to_string(cp.insert) + "/";
        for (const char* k : { "vol", "eqL", "eqM", "eqH", "pan", "width" }) { const auto a = s.p().resolve(base + k); if (a.kind == tk::ParamAddr::None) continue; x.addItem(str(a.def.name), [this, path = base + k, cp] { createAutomation(path, tk::ops::freeTrack(s.p(), cp.t, cp.d, cp.track + 1), cp.t, cp.d); s.setSong(true); }); }
        m.sub(str("Insert automatisieren (" + s.p().inserts[(size_t)std::clamp(cp.insert, 0, (int)s.p().inserts.size() - 1)].name + ")"), x);
        m.item("An Projekttempo anpassen …"_u, [this, u] { showProperties(u); if (auto* p = dynamic_cast<Props*>(pane.get())) p->askTempo(); });
    }
    if (cp.type == PClip::Auto) m.sub("Kurve", curveMenu(src, u).m);
    m.item("Umbenennen …"_u, [this, cp, src] { renameSource(cp.type, src); });
    Menu colours; colours.colours([this](std::string v) {
        const auto ids = selection; change("Farbe", Playlist | Patterns | Autos, [&](Project& x) { for (auto& q : x.clips) if (ids.count(q.uid)) { if (q.type == PClip::Audio) q.color = v; else { q.color.clear(); if (q.type == PClip::Pattern) x.patterns[(size_t)q.ref].color = v; else x.autos[(size_t)q.ref].color = v; } } });
    });
    m.sub("Farbe", colours.m).sep();
    m.item("Ausschneiden", [this] { cut(); }, true, false, "Strg+X").item("Kopieren", [this] { copy(); }, true, false, "Strg+C").item("Wiederholen", [this] { duplicate(); }, true, false, "Strg+B");
    const bool muted = std::all_of(all.begin(), all.end(), [](const PClip& q) { return q.mute; });
    m.item(muted ? "Stummschaltung aufheben" : "Stummschalten", [this] { muteSelected(); }, true, false, "Alt+M");
    if (cp.type != PClip::Audio) m.item("Eigene Kopie erstellen", [this] { uniqueSelected(); });
    m.sep().item("Gleiche auswählen"_u, [this, u] { select(ct::similar(s.p(), u)); }).item("An Songposition schneiden", [this, pos] { splitSelected(pos); }, crosses);
    if (t) { const double g = grid({}); m.item("Hier schneiden", [this, u, at = g > 0 ? std::round(*t / g) * g : *t] { if (const auto* q = ct::find(s.p(), u); q && q->t < at && q->t + q->d > at) change("Clips schneiden", Playlist, [&](Project& x) { ct::splitClip(x, u, at); }); }); }
    m.item("Quantisieren", [this] { const double g = grid({}); change("Clips quantisieren", Playlist, [&](Project& x) { ct::quantizeClips(x, selection, g > 0 ? g : tk::kStep); }); });
    m.item("Pattern aus Auswahl", [this] { mergeSelected(); }, std::any_of(all.begin(), all.end(), [](const PClip& q) { return q.type == PClip::Pattern; }));
    m.item("Loop auf Auswahl", [this] { loopSelection(); }, true, false, "Strg+L").sep().item("Löschen"_u, [this] { removeSelected(); }, true, false, "Entf");
    return m;
}
Menu PlaylistView::pointMenu(int64_t u, int i) {
    Menu m; const auto* c = ct::find(s.p(), u); if (!c || c->type != PClip::Auto) return m; const auto id = autoIdOf(s.p(), *c); const auto& a = s.p().autos[(size_t)c->ref]; if (i < 0 || i >= (int)a.pts.size()) return m; const auto q = a.pts[(size_t)i];
    auto set = [this, id, i](bool hold, bool smooth) { curveCommand(id, "Kurvenform", [=](tk::PAuto& au) { au.pts[(size_t)i].hold = hold; au.pts[(size_t)i].smooth = smooth; }); };
    m.head(str(a.name) + ": " + autoText(c->ref, q.v)).item("Wert eingeben …"_u, [this, u, i] { pointValue(u, i); }, true, false, "Doppelklick").sep()
        .item("Linear/Kurve", [set] { set(false, false); }, true, !q.hold && !q.smooth).item("Weich", [set] { set(false, true); }, true, q.smooth).item("Stufe halten", [set] { set(true, false); }, true, q.hold)
        .item("Krümmung zurücksetzen"_u, [this, id, i] { curveCommand(id, "Krümmung zurücksetzen"_u, [i](tk::PAuto& au) { au.pts[(size_t)i].c = 0; }); }, q.c != 0).sep()
        .item("Punkt löschen"_u, [this, id, i] { curveCommand(id, "Automationspunkt löschen"_u, [i](tk::PAuto& au) { au.pts.erase(au.pts.begin() + i); }); }, a.pts.size() > 1).sub("Kurve", curveMenu(id, u).m);
    return m;
}
Menu PlaylistView::trackMenu(int i) {
    Menu m; if (i < 0 || i >= (int)s.p().tracks.size()) return m; const auto t = s.p().tracks[(size_t)i]; ct::Ids has; PClip first {}; for (const auto& c : s.p().clips) if (c.track == i) { if (has.empty()) first = c; has.insert(c.uid); }
    auto setColour = [this, i](std::string v) { change("Spurfarbe", Playlist, [&](Project& x) { x.tracks[(size_t)i].color = v; }); };
    Menu colour; colour.colours(setColour); colour.item("Farbe entfernen", [setColour] { setColour("#6d666b"); }).item("Farbe der Clips übernehmen"_u, [this, setColour, first] { setColour(("#" + colourOf(first).toDisplayString(false).toLowerCase()).toStdString()); }, !has.empty());
    Menu height; for (const auto& [name, v] : std::initializer_list<std::pair<const char*, float>> { { "Klein", .6f }, { "Normal", 1.f }, { "Groß", 2.f }, { "Sehr groß", 3.5f } })
        height.item(str(name), [this, i, v = v] { tall.erase(i); change("Spurhöhe"_u, Playlist, [&](Project& x) { x.tracks[(size_t)i].height = v; }); }, true, std::abs(t.height - v) < .05f);
    height.sep().item("Für alle Spuren übernehmen"_u, [this, i] { tall.clear(); change("Spurhöhe"_u, Playlist, [i](Project& x) { const float h = x.tracks[(size_t)i].height; for (auto& q : x.tracks) q.height = h; }); });
    m.head(str(t.name)).item("Umbenennen …"_u, [this, i] { renameTrack(i); }, true, false, "Doppelklick").sub("Farbe", colour.m)
        .item("Stumm", [this, i] { change("Spur stummschalten", Playlist, [i](Project& x) { x.tracks[(size_t)i].mute = !x.tracks[(size_t)i].mute; }); }, true, t.mute)
        .item("Solo", [this, i] { soloTrack(i); }, true, t.solo).sub("Höhe"_u, height.m).sep()
        .item("Alle Clips auswählen"_u, [this, has] { select(has); }, !has.empty())
        .item("Spur leeren", [this, has] { change("Spur leeren", Playlist, [&](Project& x) { ct::removeClips(x, has); }); }, !has.empty()).sep()
        .item("Spur einfügen"_u, [this, i] { tall.clear(); change("Spur einfügen"_u, Playlist, [i](Project& x) { ct::insertTrack(x, i); }); })
        .item("Nach oben", [this, i] { tall.clear(); curTrack = i - 1; change("Spur verschieben", Playlist, [i](Project& x) { ct::moveTrack(x, i, i - 1); }); }, i > 0)
        .item("Nach unten", [this, i] { tall.clear(); curTrack = i + 1; change("Spur verschieben", Playlist, [i](Project& x) { ct::moveTrack(x, i, i + 1); }); }, i + 1 < (int)s.p().tracks.size())
        .item("Spur löschen"_u, [this, i] { tall.clear(); change("Spur löschen"_u, Playlist, [i](Project& x) { ct::deleteTrack(x, i); }); });
    return m;
}
Menu PlaylistView::markerMenu(int i) {
    Menu m; if (i < 0 || i >= (int)s.p().markers.size()) return m; const auto mk = s.p().markers[(size_t)i]; const double next = i + 1 < (int)s.p().markers.size() ? s.p().markers[(size_t)i + 1].t : s.p().songLen();
    m.head(str(mk.name)).item("Hierhin springen", [this, t = mk.t] { seek(t); })
        .item("Umbenennen …"_u, [this, i, mk] { ask("Marker umbenennen", str(mk.name), [this, i](juce::String n) { if (n.trim().isNotEmpty() && i < (int)s.p().markers.size()) change("Marker umbenennen", Playlist, [&](Project& x) { x.markers[(size_t)i].name = utf8(n.trim()); }); }); })
        .item("Abschnitt als Loop", [this, a = mk.t, next] { change("Loop-Bereich", Playlist, [&](Project& x) { x.loopOn = true; x.loopA = a; x.loopB = next; }); s.setSong(true); syncLoop(); }, next > mk.t)
        .item("Clips im Abschnitt auswählen"_u, [this, a = mk.t, next] { ct::Ids ids; for (const auto& c : s.p().clips) if (c.t >= a && c.t < next) ids.insert(c.uid); select(ids); }).sep()
        .item("Marker löschen"_u, [this, i] { if (i < (int)s.p().markers.size()) change("Marker löschen"_u, Playlist, [i](Project& x) { x.markers.erase(x.markers.begin() + i); }); });
    return m;
}
Menu PlaylistView::rulerMenu(double t) {
    Menu m; const auto& p = s.p(); const double bar = p.barTicks(), b0 = std::floor(t / bar) * bar, a = p.loopA, b = p.loopB;
    m.head(position(p, t)).item("Marker setzen …"_u, [this, t] { const juce::StringArray names { "Intro", "Strophe", "Refrain", "Bridge", "Drop", "Outro" }; const int n = (int)s.p().markers.size(); ask("Marker setzen", n < names.size() ? names[n] : juce::String("Marker"), [this, t](juce::String name) { if (name.trim().isNotEmpty()) addMarker(t, name.trim()); }, "Bei " + position(s.p(), t)); });
    if (!p.markers.empty()) { Menu j; for (const auto& mk : p.markers) j.item(str(mk.name), [this, t2 = mk.t] { seek(t2); if (X(t2) < headW || X(t2) > canvas->getWidth()) { vx = std::max(0.0, t2 - s.p().barTicks()); clampView(); canvas->repaint(); } }, true, false, position(p, mk.t)); m.sub("Zu Marker springen", j.m); }
    m.sep().item("Loop aktiv", [this] { change("Loop umschalten", Playlist, [](Project& x) { x.loopOn = !x.loopOn; if (x.loopB <= x.loopA) { x.loopA = 0; x.loopB = x.barTicks() * 4; } }); if (s.p().loopOn) s.setSong(true); syncLoop(); }, true, p.loopOn)
        .item("Loop auf Auswahl", [this] { loopSelection(); }, !selection.empty(), false, "Strg+L")
        .item("Clips im Loop auswählen"_u, [this, a, b] { ct::Ids ids; for (const auto& c : s.p().clips) if (c.t < b && c.t + c.d > a) ids.insert(c.uid); select(ids); }, b > a).sep()
        .item("Takt einfügen"_u, [this, b0, bar] { change("Takt einfügen"_u, Playlist, [&](Project& x) { ct::insertTime(x, b0, bar); }); })
        .item("Takt löschen"_u, [this, b0, bar] { change("Takt löschen"_u, Playlist, [&](Project& x) { ct::deleteTime(x, b0, b0 + bar); }); })
        .item("Loop-Bereich löschen und schließen"_u, [this, a, b] { change("Bereich löschen"_u, Playlist, [&](Project& x) { ct::deleteTime(x, a, b); }); }, b > a);
    return m;
}
Menu PlaylistView::gridMenu(int track, double t) {
    Menu m; t = floorTo(t, grid({}));
    m.head(position(s.p(), t)).item("Clip hier setzen", [this, track, t] { placeAt(track, t); }, track >= 0).item("Einfügen"_u, [this, t] { paste(t); }, !clipboard.empty(), false, "Strg+V").item("Alles auswählen"_u, [this] { selectAll(); }, true, false, "Strg+A");
    juce::PopupMenu x; targets(x, [this, track, t](std::string path) { createAutomation(path, std::max(0, track), t); });
    m.sub("Automation hier anlegen", x).sep()
        .item("Marker setzen …"_u, [this, t] { ask("Marker setzen", "Marker", [this, t](juce::String n) { if (n.trim().isNotEmpty()) addMarker(t, n.trim()); }); })
        .item("Ab hier abspielen", [this, t] { seek(t); if (!s.playing()) s.play(); }).item("Alles anzeigen", [this] { fit(); });
    return m;
}
Menu PlaylistView::sourceMenu(PClip::Type type, const std::string& id) {
    ct::Ids uses; for (const auto& c : s.p().clips) if (c.type == type && sourceId(c) == id) uses.insert(c.uid);
    PClip q {}; q.type = type; q.sample = id; q.ref = type == PClip::Pattern ? s.pattern(id) : type == PClip::Auto ? s.autom(id) : -1;
    Menu m; m.head(nameOf(q) + ", " + (uses.empty() ? juce::String("nicht in der Playlist") : juce::String((int)uses.size()) + "× verwendet"_u));
    m.item("Öffnen"_u, [this, type, id] { sources->open({ type, id, {}, {} }); }).item("Umbenennen …"_u, [this, type, id] { renameSource(type, id); });
    if (type != PClip::Audio) { Menu c; c.colours([this, type, id](std::string v) { const int i = type == PClip::Pattern ? s.pattern(id) : s.autom(id); if (i >= 0) change("Farbe", (type == PClip::Pattern ? Patterns : Autos) | Playlist, [&](Project& x) { if (type == PClip::Pattern) x.patterns[(size_t)i].color = v; else x.autos[(size_t)i].color = v; }); }); m.sub("Farbe", c.m); }
    m.item("Clips auswählen"_u, [this, uses] { select(uses); }, !uses.empty()).item("Clip an Songposition setzen", [this, type, id] { setSource(type, id); placeAt(-1, floorTo(s.ui.song ? s.tick() : 0, s.p().barTicks())); });
    if (type != PClip::Audio) {
        m.item("Duplizieren", [this, type, id] {
            const int i = type == PClip::Pattern ? s.pattern(id) : s.autom(id); if (i < 0) return; std::string made;
            change("Duplizieren", Patterns | Autos | Playlist, [&](Project& x) {
                std::vector<std::string> names;
                if (type == PClip::Pattern) { for (auto& p : x.patterns) names.push_back(p.name); const auto name = ct::nextName(names, x.patterns[(size_t)i].name); const int n = tk::ops::clonePattern(x, i); x.patterns[(size_t)n].name = name; made = x.patterns[(size_t)n].id; }
                else { for (auto& a : x.autos) names.push_back(a.name); auto a = x.autos[(size_t)i]; a.id = tk::ops::freshId("a"); a.name = ct::nextName(names, a.name); made = a.id; x.autos.push_back(std::move(a)); }
            });
            setSource(type, made);
        });
        m.item("Löschen"_u, [this, type, id] { const int i = type == PClip::Pattern ? s.pattern(id) : s.autom(id); if (i >= 0) change("Löschen"_u, Patterns | Autos | Notes | Playlist, [&](Project& x) { if (type == PClip::Pattern) tk::ops::removePattern(x, i); else tk::ops::removeAuto(x, i); }); });
    }
    return m;
}
Menu PlaylistView::mainMenu() {
    Menu m;
    m.item("Alles auswählen"_u, [this] { selectAll(); }, true, false, "Strg+A").item("Auswahl umkehren", [this] { ct::Ids ids; for (const auto& c : s.p().clips) if (!selection.count(c.uid)) ids.insert(c.uid); select(ids); })
        .item("Einfügen"_u, [this] { paste(); }, !clipboard.empty(), false, "Strg+V").item("Wiederholen", [this] { duplicate(); }, !selection.empty(), false, "Strg+B").item("Crossfade der Auswahl", [this] { crossfadeSelected(); }, !selection.empty())
        .item("Pattern aus Auswahl", [this] { mergeSelected(); }, !selection.empty()).item("Löschen"_u, [this] { removeSelected(); }, !selection.empty(), false, "Entf").sep();
    juce::PopupMenu x; targets(x, [this](std::string path) { createAutomation(path, -1, 0); });
    m.sub("Neue Automation", x).item("Audiodatei importieren …"_u, [this] { sources->importDialog(); })
        .item("Marker an Songposition …"_u, [this] { const double t = floorTo(s.ui.song ? s.tick() : 0, tk::kStep); ask("Marker setzen", "Marker", [this, t](juce::String n) { if (n.trim().isNotEmpty()) addMarker(t, n.trim()); }); }, true, false, "K").sep()
        .item("Dehnen beim Ziehen am Rand", [this] { stretchMode = !stretchMode; syncBar(); }, true, stretchMode).item("Songposition folgen", [this] { s.ui.follow = !s.ui.follow; s.uiChanged(); }, true, s.ui.follow)
        .item("Alles anzeigen", [this] { fit(); }, true, false, "Umschalt+4").item("Auswahl anzeigen", [this] { fit(true); }, !selection.empty(), false, "Umschalt+5")
        .item("Solo und Stumm zurücksetzen"_u, [this] { change("Spuren zurücksetzen"_u, Playlist, [](Project& p) { for (auto& t : p.tracks) t.mute = t.solo = false; }); });
    return m;
}

/* ---------- shortcuts ---------- */
bool PlaylistView::key(const juce::KeyPress& k) {
    const auto m = k.getModifiers(); const int c = k.getKeyCode(); const auto ch = k.getTextCharacter();
    if (c == juce::KeyPress::escapeKey) { if (act) { stopAct(m, false); return true; } if (pane) { closePanel(); return true; } if (!selection.empty()) { select({}); return true; } return false; }
    if (act) return false;
    if (m.isCommandDown()) {
        if (m.isAltDown()) return false;
        switch (c) { case 'A': selectAll(); return true; case 'C': copy(); return true; case 'X': cut(); return true; case 'V': paste(); return true; case 'B': duplicate(); return true; case 'D': select({}); return true; case 'L': loopSelection(); return true; default: return false; }
    }
    if (c == juce::KeyPress::deleteKey || c == juce::KeyPress::backspaceKey) { removeSelected(); return true; }
    const bool left = c == juce::KeyPress::leftKey, right = c == juce::KeyPress::rightKey, up = c == juce::KeyPress::upKey, down = c == juce::KeyPress::downKey;
    if (left || right || up || down) {
        const double gr = grid(m), g = m.isShiftDown() ? s.p().barTicks() : gr > 0 ? gr : tk::kStep;
        if (!selection.empty()) nudge(left ? -g : right ? g : 0, up ? -1 : down ? 1 : 0); else { vx += (left ? -60 : right ? 60 : 0) / px; vy += up ? -kRow : down ? kRow : 0; clampView(); canvas->repaint(); }
        return true;
    }
    if (m.isAltDown()) { if (c == 'M') { muteSelected(); return true; } return false; }
    if (c == juce::KeyPress::homeKey) { vx = 0; canvas->repaint(); return true; }
    if (c == juce::KeyPress::endKey) { vx = std::max(0.0, s.p().songLen() - (canvas->getWidth() - headW) / px * .8); clampView(); canvas->repaint(); return true; }
    if (m.isShiftDown() && (c == '4' || ch == '$')) { fit(); return true; } if (m.isShiftDown() && (c == '5' || ch == '%')) { fit(true); return true; }
    if (ch == '+' || ch == '-') { zoomAt(ch == '+' ? 1.3 : 1 / 1.3, (float)(headW + canvas->getWidth()) / 2); return true; }
    if (c == 'K') { const double t = floorTo(s.ui.song ? s.tick() : 0, tk::kStep); ask("Marker setzen", "Marker", [this, t](juce::String n) { if (n.trim().isNotEmpty()) addMarker(t, n.trim()); }); return true; }
    if (c == juce::KeyPress::returnKey && selection.size() == 1) { openClip(*selection.begin()); return true; }
    static const char letters[] = "PBDTSCEZY"; for (int i = 0; i < 9; i++) if (c == letters[i]) { setTool((Tool)i); return true; }
    return false;
}

/* ---------- drag and drop ---------- */
std::pair<int, double> PlaylistView::dropPlace(juce::Point<int> local) const {
    const auto p = local - canvas->getPosition(); const int track = std::clamp(trackAt((float)p.y), 0, (int)s.p().tracks.size() - 1);
    return { track, std::max(0.0, floorTo(T((float)std::max(headW, p.x)), grid(juce::ModifierKeys::currentModifiers))) };
}
std::optional<PlaylistView::Ghost> PlaylistView::dropInfo(const juce::var& d) const {
    const auto id = utf8(dnd::id(d)); const auto& p = s.p();
    if (dnd::is(d, "sample")) { const auto q = p.sample(id); if (!q) return {}; return Ghost { 0, 0, ct::makeClip(p, PClip::Audio, -1, id, 0, 0).d, hex(kAudioColour), str(q->name) }; }
    if (dnd::is(d, "pattern") || dnd::is(d, "auto")) { const auto type = dnd::is(d, "auto") ? PClip::Auto : PClip::Pattern; const int i = type == PClip::Auto ? s.autom(id) : s.pattern(id); if (i < 0) return {}; const auto c = ct::makeClip(p, type, i, {}, 0, 0); return Ghost { 0, 0, c.d, colourOf(c), nameOf(c) }; }
    if (dnd::is(d, "instrument")) { const auto* def = s.instrument(id); if (!def) return {}; const int pr = dnd::preset(d); return Ghost { 0, 0, p.barTicks(), col::warn, str(pr >= 0 && pr < (int)def->presets.size() ? def->presets[(size_t)pr].name : def->name) }; }
    return {};
}
bool PlaylistView::isInterestedInDragSource(const SourceDetails& d) { return dropInfo(d.description).has_value(); }
void PlaylistView::itemDragMove(const SourceDetails& d) {
    dropGhost = dropInfo(d.description); if (dropGhost) { const auto c = d.localPosition - canvas->getPosition(); if (c.x < headW || c.y < kTop) dropGhost.reset(); else std::tie(dropGhost->track, dropGhost->t) = dropPlace(d.localPosition); } over->repaint();
}
void PlaylistView::itemDragExit(const SourceDetails&) { dropGhost.reset(); over->repaint(); }
void PlaylistView::itemDropped(const SourceDetails& d) {
    dropGhost.reset(); over->repaint(); const auto info = dropInfo(d.description); if (!info) return; const auto [track, t] = dropPlace(d.localPosition); const auto id = utf8(dnd::id(d.description));
    if (dnd::is(d.description, "instrument")) {
        const auto* def = s.instrument(id); const int pr = dnd::preset(d.description); const auto name = utf8(info->name); std::string channel, pattern; int64_t uid = 0;
        change("Instrument einfügen"_u, Channels | Patterns | Playlist, [&](Project& x) {
            const int ci = tk::ops::addChannel(x, id); if (ci < 0) return; auto& ch = x.channels[(size_t)ci]; if (pr >= 0 && pr < (int)def->presets.size()) tk::ops::applyPreset(ch, *def, def->presets[(size_t)pr]); ch.name = name; channel = ch.id;
            const std::string colour = ch.color; const int pi = tk::ops::addPattern(x, name); x.patterns[(size_t)pi].color = colour; pattern = x.patterns[(size_t)pi].id;
            const auto c = ct::makeClip(x, PClip::Pattern, pi, {}, track, t, x.barTicks()); uid = c.uid; ct::addClip(x, c);
        });
        if (channel.empty()) return; s.ui.channel = channel; s.ui.pattern = pattern; s.ui.source = { PClip::Pattern, pattern }; select({ uid }); s.flush(); s.uiChanged(); s.openView("pianoroll"); return;
    }
    const auto type = dnd::is(d.description, "sample") ? PClip::Audio : dnd::is(d.description, "auto") ? PClip::Auto : PClip::Pattern;
    int64_t uid = 0; change("Clip einfügen"_u, Playlist, [&](Project& x) { const int ref = type == PClip::Audio ? -1 : type == PClip::Auto ? s.autom(id) : s.pattern(id); const auto c = ct::makeClip(x, type, ref, type == PClip::Audio ? id : std::string(), track, t); uid = c.uid; ct::addClip(x, c); });
    curTrack = track; select({ uid }); setSource(type, id);
}
static bool audioFiles(const juce::StringArray& f) { return !f.isEmpty() && std::all_of(f.begin(), f.end(), [](const juce::String& x) { return juce::File(x).hasFileExtension(kAudioFiles); }); }
bool PlaylistView::isInterestedInFileDrag(const juce::StringArray& f) { return audioFiles(f); }
void PlaylistView::fileDragMove(const juce::StringArray& f, int x, int y) {
    const auto [track, t] = dropPlace({ x, y }); dropGhost = Ghost { track, t, s.p().barTicks() * 4, hex(kAudioColour), f.size() > 1 ? juce::String(f.size()) + " Stems" : juce::File(f[0]).getFileNameWithoutExtension() }; over->repaint();
}
void PlaylistView::fileDragExit(const juce::StringArray&) { dropGhost.reset(); over->repaint(); }
void PlaylistView::filesDropped(const juce::StringArray& f, int x, int y) {
    dropGhost.reset(); over->repaint(); const auto [track, t] = dropPlace({ x, y }); juce::Array<juce::File> files; for (const auto& n : f) files.add(juce::File(n)); dropFiles(files, track, t);
}
void PlaylistView::dropFiles(const juce::Array<juce::File>& files, int track, double t) {
    if (files.isEmpty()) return;
    if (files.size() > 1 || tk::isStemFile(utf8(files[0].getFileName()))) { s.importStems(files, t); return; }
    // decoded here instead of importAudio: sample and clip must be one undo step
    try {
        auto a = s.decode(files[0]); auto q = std::make_shared<tk::Sample>(); q->id = tk::ops::freshId("s"); q->name = utf8(files[0].getFileNameWithoutExtension()); q->sampleRate = a.sampleRate; const bool mono = a.l == a.r; q->ch[0] = std::move(a.l); if (!mono) q->ch[1] = std::move(a.r);
        std::string id; int64_t uid = 0;
        change("Audio einfügen"_u, Samples | Playlist, [&](Project& x) { id = tk::ops::addSample(x, q); const auto c = ct::makeClip(x, PClip::Audio, -1, id, track, t); uid = c.uid; ct::addClip(x, c); });
        curTrack = track; select({ uid }); setSource(PClip::Audio, id);
    } catch (const std::exception& e) { s.toast(str(e.what())); }
}
} // namespace ui
