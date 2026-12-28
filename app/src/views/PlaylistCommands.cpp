// Playlist commands, context menus, shortcuts and drop targets.
#include "tk/external.h"
#include "../vst/Ui.h"
#include "../Recorder.h"
#include "views/PlaylistParts.h"
#include "tk/stems.h"
#include "tk/remix.h"
#include "tk/songinfo.h"
#include "views/SampleEditor.h"
#include "views/BrowserSongs.h"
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
    vst::syncState(s); std::vector<int64_t> made; change("Übergang"_u, Playlist | Autos | Mixer, [&](Project& x) { made = ct::transition(x, pair, kind); });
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
/* ---------- curves: automation clips and the curves of audio clips share all editing ---------- */
PlaylistView::CurveRef PlaylistView::curveOf(int64_t u) const {
    const auto* c = ct::find(s.p(), u); if (!c) return {};
    if (c->type == PClip::Auto) return { autoIdOf(s.p(), *c), u, {} };
    const auto i = shownCurve.find(u); return { {}, u, c->type == PClip::Audio && i != shownCurve.end() ? i->second : std::string() };
}
const ct::Points* PlaylistView::curvePoints(const CurveRef& r) const {
    if (r.param.empty()) { const int i = autoIndex(s.p(), r.autoId); return i < 0 ? nullptr : &s.p().autos[(size_t)i].pts; }
    const auto* c = ct::find(s.p(), r.clip); const auto* e = c ? tk::clipEnv(*c, r.param) : nullptr; return e ? &e->pts : nullptr;
}
double PlaylistView::curveOff(const CurveRef& r) const { const auto* c = r.param.empty() ? ct::find(s.p(), r.clip) : nullptr; return c ? c->off : 0; }
/** runs f on the points; a clip curve is made when needed and dropped when it has no point left */
void PlaylistView::editCurve(Project& x, const CurveRef& r, const std::function<void(ct::Points&, double&)>& f) const {
    auto sorted = [](ct::Points& p) { std::stable_sort(p.begin(), p.end(), [](const tk::PAutoPoint& a, const tk::PAutoPoint& b) { return a.t < b.t; }); };
    if (r.param.empty()) { const int i = autoIndex(x, r.autoId); if (i < 0) return; auto& a = x.autos[(size_t)i]; f(a.pts, a.len); sorted(a.pts); return; }
    auto* c = ct::find(x, r.clip); if (!c) return;
    size_t i = 0; while (i < c->env.size() && c->env[i].param != r.param) i++; if (i == c->env.size()) c->env.push_back({ r.param, {} });
    double len = c->d; f(c->env[i].pts, len); sorted(c->env[i].pts); if (c->env[i].pts.empty()) c->env.erase(c->env.begin() + (std::ptrdiff_t)i);
}
void PlaylistView::curveCommand(const CurveRef& r, const juce::String& label, const std::function<void(ct::Points&, double&)>& f) {
    if (r.param.empty() ? autoIndex(s.p(), r.autoId) < 0 : !ct::find(s.p(), r.clip)) return;
    change(label, curveWhat(r), [&](Project& x) { editCurve(x, r, f); });
}
const tk::ParamDef* PlaylistView::curveDef(const CurveRef& r) const {
    if (!r.param.empty()) return tk::clipParam(r.param); const int i = autoIndex(s.p(), r.autoId); return i >= 0 && s.p().autos[(size_t)i].addr.kind != tk::ParamAddr::None ? &s.p().autos[(size_t)i].addr.def : nullptr;
}
juce::String PlaylistView::curveName(const CurveRef& r) const {
    if (!r.param.empty()) { const auto* d = tk::clipParam(r.param); return d ? str(d->name) : juce::String(); }
    const int i = autoIndex(s.p(), r.autoId); return i < 0 ? juce::String() : str(s.p().autos[(size_t)i].name);
}
juce::String PlaylistView::valueText(const CurveRef& r, double v) const {
    if (r.param.empty()) return autoText(autoIndex(s.p(), r.autoId), v);
    const auto* d = tk::clipParam(r.param); if (!d) return {}; const double x = d->denorm((float)v); auto num = [](double q, int digits) { return juce::String(q, digits).replaceCharacter('.', ','); };
    if (r.param == "gain") return x <= -59.9 ? juce::String("-∞ dB"_u) : num(x, 1) + " dB";
    if (r.param == "pitch") return num(x, 2) + " HT";
    if (r.param == "speed") return juce::String(juce::roundToInt(x * 100)) + " %";
    if (r.param == "pan") return std::abs(x) < .005 ? juce::String("Mitte") : juce::String(juce::roundToInt(std::abs(x) * 100)) + (x < 0 ? " % L" : " % R");
    if (r.param == "filter") return std::abs(x) < .005 ? juce::String("offen") : juce::String(x < 0 ? "Tiefpass " : "Hochpass ") + juce::String(juce::roundToInt(std::abs(x) * 100)) + " %";
    if (r.param == "reso") return juce::String(juce::roundToInt(x)) + " %";
    return x <= d->min + .01 ? juce::String("aus") : num(x, 1) + " dB";
}
void PlaylistView::pointValue(int64_t u, int i) {
    const auto ref = curveOf(u); const auto* pts = curvePoints(ref); if (!pts || i < 0 || i >= (int)pts->size()) return;
    const auto* def = curveDef(ref); const bool known = def != nullptr; const tk::ParamDef d = known ? *def : tk::ParamDef {};
    const bool pct = !known || (d.unit == "%" && ref.param.empty()) || ref.param == "speed"; const double v = (*pts)[(size_t)i].v, cur = known ? d.denorm((float)v) * (pct ? 100 : 1) : v * 100;
    const auto range = !known ? juce::String("In Prozent, 0 bis 100") : curveName(ref) + ", " + valueText(ref, 0) + " bis " + valueText(ref, 1);
    ask("Wert am Punkt", juce::String(cur, 3).trimCharactersAtEnd("0").trimCharactersAtEnd("."), [this, ref, i, d, known, pct](juce::String t) {
        t = t.replaceCharacter(',', '.').trim(); if (!t.containsAnyOf("0123456789")) return; const double f = t.getDoubleValue();
        curveCommand(ref, "Automationswert", [&](ct::Points& q, double&) { if (i < (int)q.size()) q[(size_t)i].v = juce::jlimit(0.f, 1.f, known ? d.norm((float)(pct ? f / 100 : f)) : (float)f / 100); });
    }, range);
}
void PlaylistView::showCurve(int64_t u, const std::string& param) { if (param.empty()) shownCurve.erase(u); else { shownCurve[u] = param; selection = { u }; } hot = {}; canvas->repaint(); }
void PlaylistView::clearCurve(int64_t u, const std::string& param) {
    const auto* c = ct::find(s.p(), u); if (!c || !tk::clipEnv(*c, param)) return;
    change("Kurve löschen"_u, Playlist, [&](Project& x) { if (auto* q = ct::find(x, u)) std::erase_if(q->env, [&](const tk::PEnv& e) { return e.param == param; }); });
}
void PlaylistView::copyCurve(int64_t from, const std::string& param, const ct::Ids& to) {
    const auto* c = ct::find(s.p(), from); const auto* e = c ? tk::clipEnv(*c, param) : nullptr; if (!e) return; const tk::PEnv copy = *e; ct::Ids targets; for (const auto u : to) if (u != from) if (const auto* q = ct::find(s.p(), u); q && q->type == PClip::Audio) targets.insert(u);
    if (targets.empty()) return s.hint("Zuerst die Ziel-Clips mit auswählen"_u);
    change("Kurve kopieren", Playlist, [&](Project& x) { for (const auto u : targets) if (auto* q = ct::find(x, u)) { std::erase_if(q->env, [&](const tk::PEnv& k) { return k.param == param; }); q->env.push_back(copy); } });
    for (const auto u : targets) shownCurve[u] = param; canvas->repaint();
}
Menu PlaylistView::chooserMenu(int64_t u) {
    Menu m; const auto* c = ct::find(s.p(), u); if (!c || c->type != PClip::Audio) return m; const auto shown = curveOf(u).param;
    m.head("Kurve im Clip");
    for (const auto& d : tk::clipParams()) m.item(str(d.name) + (tk::clipEnv(*c, d.id) ? " •"_u : juce::String()), [this, u, id = d.id] { showCurve(u, id); }, true, shown == d.id);
    m.sep().item("Keine Kurve anzeigen", [this, u] { showCurve(u, {}); }, !shown.empty());
    if (!shown.empty() && tk::clipEnv(*c, shown)) {
        ct::Ids all, track; for (const auto& q : s.p().clips) if (q.type == PClip::Audio && q.uid != u) { if (selection.count(q.uid)) all.insert(q.uid); if (q.track == c->track) track.insert(q.uid); }
        m.sub("Kurve bearbeiten", curveMenu({ {}, u, shown }).m).item("Kurve löschen"_u, [this, u, shown] { clearCurve(u, shown); })
            .item("Kurve auf Auswahl übertragen"_u, [this, u, shown, all] { copyCurve(u, shown, all); }, !all.empty()).item("Kurve auf alle Clips der Spur übertragen"_u, [this, u, shown, track] { copyCurve(u, shown, track); }, !track.empty());
    }
    return m;
}

/* ---------- warping, groups, remixing ---------- */
double PlaylistView::sourceAt(int64_t u, double t) const { const auto* c = ct::find(s.p(), u); return c && c->type == PClip::Audio ? tk::ClipTime(s.p(), *c, *tempoMap).source(t) : 0; }
void PlaylistView::warpClips(int64_t u, bool on) {
    ct::Ids ids; for (const auto k : tk::remix::members(s.p(), u)) ids.insert(k); for (const auto k : selection) if (selection.count(u)) ids.insert(k);
    std::vector<std::pair<std::string, tk::SamplePtr>> unknown; for (const auto k : ids) if (const auto* c = ct::find(s.p(), k); c && c->type == PClip::Audio && !ct::songOf(s.p(), *c)) if (auto q = s.p().sample(c->sample)) unknown.push_back({ c->sample, q });
    auto apply = [this, ids, on](const std::vector<std::pair<std::string, tk::PSong>>& found) {
        change(on ? "Dem Projekttempo folgen" : "Festes Tempo", Playlist, [&](Project& x) {
            for (const auto& [id, song] : found) if (song.bpm > 0) x.songs[id] = song;
            const tk::PSong* shared = nullptr; std::string source; for (const auto k : ids) if (const auto* c = ct::find(x, k); c && !shared) if ((shared = ct::songOf(x, *c))) source = c->sample;
            if (shared) { const tk::PSong g = *shared; for (const auto k : ids) if (const auto* c = ct::find(x, k); c && c->type == PClip::Audio && !c->group.empty() && !ct::songOf(x, *c)) x.songs[c->sample] = g; }   // stems share the grid
            for (const auto k : ids) if (auto* c = ct::find(x, k); c && c->type == PClip::Audio) ct::setWarp(x, *c, on);
        });
        for (const auto k : ids) if (const auto* c = ct::find(s.p(), k); c && c->type == PClip::Audio && on && !c->warp) { s.toast("Für dieses Sample wurde kein Tempo erkannt"); break; }
    };
    if (unknown.empty() || !on) return apply({});
    s.hint("Takt und Tempo werden erkannt …"_u);
    juce::Thread::launch([view = juce::Component::SafePointer<juce::Component>(this), apply, unknown] {
        std::vector<std::pair<std::string, tk::PSong>> found; for (const auto& [id, q] : unknown) found.push_back({ id, tk::st::analyseSong(*q) });
        juce::MessageManager::callAsync([view, apply, found] { if (view != nullptr) apply(found); });
    });
}
void PlaylistView::setRate(double r) {
    const auto ids = selection; change("Abspieltempo", Playlist, [&](Project& x) { for (const auto u : ids) if (auto* c = ct::find(x, u); c && c->type == PClip::Audio) ct::setRate(x, *c, r); });
}
void PlaylistView::toggleKeepPitch() {
    bool all = true; for (const auto& c : ct::pick(s.p(), selection)) if (c.type == PClip::Audio) all &= c.warp ? c.keepPitch : c.stretch;
    const auto ids = selection; change("Tonhöhe halten"_u, Playlist, [&](Project& x) { for (const auto u : ids) if (auto* c = ct::find(x, u); c && c->type == PClip::Audio) { c->keepPitch = !all; if (!c->warp) ct::setAudio(x, *c, ct::AudioProp::Stretch, all ? 0 : 1); } });
}
void PlaylistView::groupSelected() {
    if (selection.size() < 2) return; const std::vector<int64_t> ids(selection.begin(), selection.end());
    Project probeCopy = s.p(); tk::remix::group(probeCopy, ids); if (!(probeCopy == s.p())) change("Gruppieren", Playlist, [&](Project& x) { tk::remix::group(x, ids); });
}
void PlaylistView::ungroupSelected() {
    const auto ids = selection; Project probeCopy = s.p(); for (const auto u : ids) tk::remix::ungroup(probeCopy, u);
    if (!(probeCopy == s.p())) change("Gruppierung lösen"_u, Playlist, [&](Project& x) { for (const auto u : ids) tk::remix::ungroup(x, u); });
}
/** delete tool and right click: a group goes together unless one clip is picked with Alt */
void PlaylistView::removeClipsOf(int64_t u, bool single) {
    ct::Ids ids { u }; if (!single) for (const auto k : tk::remix::members(s.p(), u)) ids.insert(k);
    change("Clips löschen"_u, Playlist, [&](Project& x) { ct::removeClips(x, ids); });
}
/** the time selection a remix function works on: the range drawn in the clip, else the loop region */
std::optional<PlaylistView::Range> PlaylistView::remixRange(int64_t u) const {
    const auto* c = ct::find(s.p(), u); if (!c) return {};
    double from = 0, to = 0; if (range) { const auto m = tk::remix::members(s.p(), u); if (std::find(m.begin(), m.end(), range->clip) != m.end()) { from = range->from; to = range->to; } }
    if (to <= from && s.p().loopOn) { from = s.p().loopA; to = s.p().loopB; }
    from = std::max(from, c->t); to = std::min(to, c->t + c->d); if (to - from < 1) return {}; return Range { u, from, to };
}
/** the item appears only if the function really changes something right now */
void PlaylistView::probe(Menu& m, const juce::String& text, const std::function<void(Project&)>& f) {
    Project copy = s.p(); f(copy); if (copy == s.p()) return;
    m.item(text, [this, text, f] { change(text, Playlist | Samples | Mixer, f); selection.clear(); range.reset(); canvas->repaint(); over->repaint(); });
}
Menu PlaylistView::remixMenu(int64_t u) {
    Menu m; const auto* c = ct::find(s.p(), u); if (!c || c->type != PClip::Audio) return m; const double bar = s.p().barTicks(), beat = tk::kPPQ * 4.0 / s.p().sigD;
    Menu cuts; const std::pair<const char*, double> grids[] = { { "An Taktgrenzen schneiden", bar }, { "An Beats schneiden", beat }, { "In Steps schneiden", (double)tk::kStep } };
    for (const auto& [name, step] : grids) probe(cuts, str(name), [u, step = step](Project& x) { tk::remix::cutGrid(x, u, step); });
    if (cuts.m.getNumItems()) m.sub("Schneiden", cuts.m);
    if (const auto r = remixRange(u)) {
        const double a = r->from, b = r->to; Menu part;
        Menu st; const std::pair<const char*, double> steps[] = { { "1/4", beat }, { "1/8", beat / 2 }, { "1/16", beat / 4 }, { "1/32", beat / 8 } };
        for (const auto& [name, step] : steps) probe(st, str(name), [u, a, b, step = step](Project& x) { tk::remix::stutter(x, u, a, b, step); });
        if (st.m.getNumItems()) part.sub("Stutter", st.m);
        probe(part, "Rückwärts abspielen"_u, [u, a, b](Project& x) { tk::remix::reverseRange(x, u, a, b); });
        const auto seed = (unsigned)juce::Random::getSystemRandom().nextInt();
        probe(part, "Beats mischen", [u, a, b, beat, seed](Project& x) { tk::remix::shuffle(x, u, a, b, beat, seed); });
        probe(part, "Zweimal spielen", [u, a, b](Project& x) { tk::remix::repeat(x, u, a, b, 2); }); probe(part, "Viermal spielen", [u, a, b](Project& x) { tk::remix::repeat(x, u, a, b, 4); });
        probe(part, "Bereich entfernen", [u, a, b](Project& x) { tk::remix::removeRange(x, u, a, b, false); }); probe(part, "Bereich entfernen und Lücke schließen"_u, [u, a, b](Project& x) { tk::remix::removeRange(x, u, a, b, true); });
        if (part.m.getNumItems()) m.sub("Bereich " + position(s.p(), a) + " bis " + position(s.p(), b), part.m);
    }
    return m;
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
        if (const auto* d = tk::moduleDef(c)) for (const auto& q : d->params) item(x, base + "p/" + q.id);
        juce::PopupMenu arp, echo; for (const char* k : { "arpMode", "arpRate", "arpOct", "arpGate" }) item(arp, base + k); for (const char* k : { "echoN", "echoTime", "echoFb", "echoPitch" }) item(echo, base + k);
        x.addSeparator(); x.addSubMenu("Arpeggiator", arp); x.addSubMenu("Echo", echo);
        channels.addSubMenu(str(c.name), x);
    }
    for (size_t i = 0; i < p.inserts.size(); i++) {
        juce::PopupMenu x; const auto base = "mx/" + std::to_string(i) + "/"; for (const char* k : { "vol", "pan", "width", "eqL", "eqM", "eqH", "on" }) item(x, base + k);
        for (const auto& fx : p.inserts[i].fx) if (const auto* d = fx.type.empty() ? nullptr : tk::moduleDef(fx)) { juce::PopupMenu y; item(y, base + "fx/" + fx.id + "/~on"); item(y, base + "fx/" + fx.id + "/~mix"); for (const auto& q : d->params) item(y, base + "fx/" + fx.id + "/" + q.id); x.addSubMenu(str(d->name), y); }
        mixer.addSubMenu(str(p.inserts[i].name), x);
    }
    m.addSubMenu("Channels", channels, !p.channels.empty()); m.addSubMenu("Mixer", mixer);
}
void PlaylistView::createAutomation(const std::string& path, int track, double t, double len) {
    if (s.p().resolve(path).kind == tk::ParamAddr::None) return; std::string id; int64_t uid = 0;
    change("Automation anlegen", Autos | Playlist, [&](Project& x) {
        const double L = len > 0 ? len : x.barTicks() * 4; const int i = tk::ops::addAuto(x, path, L); if (i < 0) return; x.autos[(size_t)i].fine = false;   // drawn curves: 6 tick grid
        auto c = ct::makeClip(x, PClip::Auto, i, {}, 0, t, L); c.track = track >= 0 ? track : tk::ops::freeTrack(x, c.t, L); uid = c.uid; id = x.autos[(size_t)i].id; ct::addClip(x, c);
    });
    if (id.empty()) return; select({ uid }); setSource(PClip::Auto, id);
}

/* ---------- menus ---------- */
Menu PlaylistView::curveMenu(const CurveRef& r) {
    Menu m; using Pts = ct::Points;
    auto run = [this, r](const juce::String& label, std::function<void(Pts&, double&)> f) { curveCommand(r, label, f); };
    auto mode = [run](const juce::String& label, bool hold, bool smooth, bool straight) { run(label, [=](Pts& p, double&) { for (auto& q : p) { q.hold = hold; q.smooth = smooth; if (straight) q.c = 0; } }); };
    m.item("Formen und LFO …"_u, [this, r] { showShapes(r); }).sep()
        .item("Alle Punkte linear", [mode] { mode("Lineare Kurve", false, false, true); }).item("Alle Punkte weich", [mode] { mode("Weiche Kurve", false, true, false); }).item("Alle Punkte als Stufen", [mode] { mode("Stufen", true, false, false); }).sep()
        .item("Vertikal spiegeln", [run] { run("Automation spiegeln", [](Pts& p, double&) { p = ct::flipV(p); }); })
        .item("Horizontal spiegeln", [run] { run("Automation umkehren", [](Pts& p, double& len) { p = ct::flipH(p, len); }); })
        .item("Wertebereich skalieren …"_u, [this, r] { showScale(r); })
        .item("Doppelt so schnell", [run] { run("Automation stauchen", [](Pts& p, double& len) { len = std::round(len / 2); p = ct::scaleT(p, .5); }); })
        .item("Halb so schnell", [run] { run("Automation dehnen", [](Pts& p, double& len) { len *= 2; p = ct::scaleT(p, 2); }); })
        .item("Punkte ausdünnen"_u, [run] { run("Punkte ausdünnen"_u, [](Pts& p, double&) { p = ct::thin(p, .015); }); });
    if (r.param.empty()) {
        juce::PopupMenu t; targets(t, [this, r](std::string path) { if (autoIndex(s.p(), r.autoId) >= 0) change("Automationsziel", Autos, [&](Project& x) { auto& a = x.autos[(size_t)autoIndex(x, r.autoId)]; a.target = path; a.addr = x.resolve(path); a.name = tk::ops::displayName(x, a.addr); }); });
        m.sep().sub("Ziel ändern"_u, t);
    }
    return m;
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
        m.sub("Kurven", chooserMenu(u).m);
        m.item("Dem Projekttempo folgen", [this, u, on = !cp.warp] { warpClips(u, on); }, true, cp.warp).item("Tonhöhe halten"_u, [this] { toggleKeepPitch(); }, true, cp.warp ? cp.keepPitch : cp.stretch);
        juce::PopupMenu rates; const std::pair<const char*, double> speeds[] = { { "Halbes Tempo (1/2)", .5 }, { "Normal (1)", 1 }, { "Doppeltes Tempo (2)", 2 } }; for (const auto& [name, r] : speeds) rates.addItem(str(name), true, std::abs(cp.rate - r) < 1e-4, [this, r = r] { setRate(r); });
        m.sub("Tempo", rates);
        if (auto remix = remixMenu(u); remix.m.getNumItems()) m.sub("Remix", remix.m);
        if (song::canTakeApart()) m.item(str(song::kTakeApartName), [this, u] { song::takeApart(s, u); });
        m.item("Clip rendern", [this, u] { if (s.renderClip) s.renderClip(u); else runBounce(s, clipJob(s, u)); });
        if (!cp.group.empty()) {   // the passes of a loop recording: one is heard, the others wait underneath
            std::vector<PClip> takes; for (const auto& q : s.p().clips) if (q.group == cp.group && q.type == PClip::Audio && q.sample == cp.sample && q.track == cp.track) takes.push_back(q);
            std::sort(takes.begin(), takes.end(), [](const PClip& a, const PClip& b) { return a.off < b.off; });
            if (takes.size() > 1) {
                juce::PopupMenu list; int n = 0;
                for (const auto& q : takes) list.addItem("Take " + juce::String(++n), true, !q.mute, [this, id = q.uid, group = cp.group] { chooseTake(group, id); });
                m.sub("Takes", list);
            }
        }
        m.item("Crossfade", [this] { crossfadeSelected(); }, overlap);
        if (const auto pair = ct::transitionPair(s.p(), u, selection); pair.a) {
            if (openTransitionHook) m.item("Übergang …"_u, [this, pair = pair] { openTransitionHook(s, pair.a, pair.b); });
            juce::PopupMenu x; const std::pair<const char*, ct::Transition> kinds[] = { { "Nur Crossfade", ct::Transition::Fade }, { "Mit Bass-Tausch", ct::Transition::BassSwap }, { "Mit Filterfahrt", ct::Transition::Filter }, { "Über die Lautstärkeregler", ct::Transition::Volume } };
            for (const auto& [name, kind] : kinds) x.addItem(str(name), [this, pair = pair, kind = kind] { makeTransition(pair, kind); });
            if (!openTransitionHook) m.sub("Übergang"_u, x);
        }
        juce::PopupMenu shapeMenu; for (int k = 0; k < 2; k++) shapeMenu.addItem(k ? "Gleiche Lautheit" : "Linear", true, cp.fadeShape == k, [this, k] { const auto ids = selection; change("Blendenform", Playlist, [&](Project& x) { for (auto& q : x.clips) if (ids.count(q.uid) && q.type == PClip::Audio) q.fadeShape = k; }); });
        m.sub("Blendenform", shapeMenu);
        juce::PopupMenu x; const auto base = "mx/" + std::to_string(cp.insert) + "/";
        for (const char* k : { "vol", "eqL", "eqM", "eqH", "pan", "width" }) { const auto a = s.p().resolve(base + k); if (a.kind == tk::ParamAddr::None) continue; x.addItem(str(a.def.name), [this, path = base + k, cp] { createAutomation(path, tk::ops::freeTrack(s.p(), cp.t, cp.d, cp.track + 1), cp.t, cp.d); s.setSong(true); }); }
        m.sub(str("Insert automatisieren (" + s.p().inserts[(size_t)std::clamp(cp.insert, 0, (int)s.p().inserts.size() - 1)].name + ")"), x);
        m.item("An Projekttempo anpassen …"_u, [this, u] { showProperties(u); if (auto* p = dynamic_cast<Props*>(pane.get())) p->askTempo(); });
    }
    if (cp.type == PClip::Auto) m.sub("Kurve", curveMenu(curveOf(u)).m);
    m.item("Umbenennen …"_u, [this, cp, src] { renameSource(cp.type, src); });
    Menu colours; colours.colours([this](std::string v) {
        const auto ids = selection; change("Farbe", Playlist | Patterns | Autos, [&](Project& x) { for (auto& q : x.clips) if (ids.count(q.uid)) { if (q.type == PClip::Audio) q.color = v; else { q.color.clear(); if (q.type == PClip::Pattern) x.patterns[(size_t)q.ref].color = v; else x.autos[(size_t)q.ref].color = v; } } });
    });
    m.sub("Farbe", colours.m).sep();
    m.item("Ausschneiden", [this] { cut(); }, true, false, "Strg+X").item("Kopieren", [this] { copy(); }, true, false, "Strg+C").item("Wiederholen", [this] { duplicate(); }, true, false, "Strg+B");
    const bool muted = std::all_of(all.begin(), all.end(), [](const PClip& q) { return q.mute; });
    m.item(muted ? "Stummschaltung aufheben" : "Stummschalten", [this] { muteSelected(); }, true, false, "Alt+M");
    if (cp.type != PClip::Audio) m.item("Eigene Kopie erstellen", [this] { uniqueSelected(); });
    if (all.size() > 1) m.item("Gruppieren", [this] { groupSelected(); }, true, false, "Strg+G");
    if (std::any_of(all.begin(), all.end(), [](const PClip& q) { return !q.group.empty(); })) m.item("Gruppierung lösen"_u, [this] { ungroupSelected(); }, true, false, "Strg+Umschalt+G");
    m.sep().item("Gleiche auswählen"_u, [this, u] { select(ct::similar(s.p(), u)); }).item("An Songposition schneiden", [this, pos] { splitSelected(pos); }, crosses);
    if (t) { const double g = grid({}); m.item("Hier schneiden", [this, u, at = g > 0 ? std::round(*t / g) * g : *t] { if (const auto* q = ct::find(s.p(), u); q && q->t < at && q->t + q->d > at) change("Clips schneiden", Playlist, [&](Project& x) { ct::splitAt(x, { u }, at); }); }); }
    m.item("Quantisieren", [this] { const double g = grid({}); change("Clips quantisieren", Playlist, [&](Project& x) { ct::quantizeClips(x, selection, g > 0 ? g : tk::kStep); }); });
    m.item("Pattern aus Auswahl", [this] { mergeSelected(); }, std::any_of(all.begin(), all.end(), [](const PClip& q) { return q.type == PClip::Pattern; }));
    m.item("Loop auf Auswahl", [this] { loopSelection(); }, true, false, "Strg+L").sep().item("Löschen"_u, [this] { removeSelected(); }, true, false, "Entf");
    return m;
}
void PlaylistView::chooseTake(const std::string& group, int64_t uid) {
    change("Take wählen"_u, Playlist, [&](Project& x) {
        for (auto& q : x.clips) if (q.group == group && q.type == PClip::Audio) q.mute = q.uid != uid;
        const auto i = std::find_if(x.clips.begin(), x.clips.end(), [&](const PClip& q) { return q.uid == uid; }); if (i != x.clips.end()) std::rotate(i, i + 1, x.clips.end());   // drawn on top
    });
}
Menu PlaylistView::pointMenu(int64_t u, int i) {
    Menu m; const auto ref = curveOf(u); const auto* pts = curvePoints(ref); if (!pts || i < 0 || i >= (int)pts->size()) return m; const auto q = (*pts)[(size_t)i];
    auto set = [this, ref, i](bool hold, bool smooth) { curveCommand(ref, "Kurvenform", [=](ct::Points& p, double&) { p[(size_t)i].hold = hold; p[(size_t)i].smooth = smooth; }); };
    m.head(curveName(ref) + ": " + valueText(ref, q.v)).item("Wert eingeben …"_u, [this, u, i] { pointValue(u, i); }, true, false, "Doppelklick").sep()
        .item("Linear/Kurve", [set] { set(false, false); }, true, !q.hold && !q.smooth).item("Weich", [set] { set(false, true); }, true, q.smooth).item("Stufe halten", [set] { set(true, false); }, true, q.hold)
        .item("Krümmung zurücksetzen"_u, [this, ref, i] { curveCommand(ref, "Krümmung zurücksetzen"_u, [i](ct::Points& p, double&) { p[(size_t)i].c = 0; }); }, q.c != 0).sep()
        .item("Punkt löschen"_u, [this, ref, i] { curveCommand(ref, "Automationspunkt löschen"_u, [i](ct::Points& p, double&) { p.erase(p.begin() + i); }); }, pts->size() > 1 || !ref.param.empty()).sub("Kurve", curveMenu(ref).m);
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
    if (c == juce::KeyPress::escapeKey) { if (act) { stopAct(m, false); return true; } if (pane) { closePanel(); return true; } if (range) { range.reset(); over->repaint(); return true; } if (!selection.empty()) { select({}); return true; } return false; }
    if (act) return false;
    if (m.isCommandDown()) {
        if (m.isAltDown()) return false;
        switch (c) { case 'A': selectAll(); return true; case 'C': copy(); return true; case 'X': cut(); return true; case 'V': paste(); return true; case 'B': duplicate(); return true; case 'D': select({}); return true; case 'L': loopSelection(); return true; case 'G': if (m.isShiftDown()) ungroupSelected(); else groupSelected(); return true; default: return false; }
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
    if (dnd::is(d, "instrument")) { const auto* def = ui::vst::lookup(s, id); if (!def) return {}; const int pr = dnd::preset(d); return Ghost { 0, 0, p.barTicks(), col::warn, str(pr >= 0 && pr < (int)def->presets.size() ? def->presets[(size_t)pr].name : def->name) }; }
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
        const auto* def = ui::vst::lookup(s, id); const int pr = dnd::preset(d.description); const auto name = utf8(info->name); std::string channel, pattern; int64_t uid = 0;
        change("Instrument einfügen"_u, Channels | Patterns | Playlist, [&](Project& x) {
            const int ci = tk::ops::addChannel(x, id); if (ci < 0) return; auto& ch = x.channels[(size_t)ci]; if (pr >= 0 && pr < (int)def->presets.size()) tk::ops::applyPreset(ch, *def, def->presets[(size_t)pr]); ch.name = name; channel = ch.id;
            const std::string colour = ch.color; const int pi = tk::ops::addPattern(x, name); x.patterns[(size_t)pi].color = colour; pattern = x.patterns[(size_t)pi].id;
            const auto c = ct::makeClip(x, PClip::Pattern, pi, {}, track, t, x.barTicks()); uid = c.uid; ct::addClip(x, c);
        });
        if (channel.empty()) return; s.ui.channel = channel; s.ui.pattern = pattern; s.ui.source = { PClip::Pattern, pattern }; select({ uid }); s.flush(); s.uiChanged(); s.openView("pianoroll"); return;
    }
    const auto type = dnd::is(d.description, "sample") ? PClip::Audio : dnd::is(d.description, "auto") ? PClip::Auto : PClip::Pattern;
    int64_t uid = 0; change("Clip einfügen"_u, Playlist | Samples, [&](Project& x) { const int ref = type == PClip::Audio ? -1 : type == PClip::Auto ? s.autom(id) : s.pattern(id); const auto c = ct::makeClip(x, type, ref, type == PClip::Audio ? id : std::string(), track, t); uid = c.uid; ct::addClip(x, c); song::intoProject(x, uid); });
    curTrack = track; select({ uid }); setSource(type, id); if (type == PClip::Audio) song::placed(s, uid);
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
    const bool stemFile = std::any_of(files.begin(), files.end(), [](const juce::File& f) { return tk::isStemFile(utf8(f.getFileName())); });
    if (files.size() > 1 || stemFile) {
        std::vector<double> len; for (const auto& f : files) { std::unique_ptr<juce::AudioFormatReader> r(s.formats.createReaderFor(f)); len.push_back(r && r->sampleRate > 0 ? (double)r->lengthInSamples / r->sampleRate : -1); }   // headers only
        if (stemFile || song::looksLikeStems(len)) { s.importStems(files, t); return; }
        const auto [lo, hi] = std::minmax_element(len.begin(), len.end());
        if (files.size() <= 8 && *lo > 0 && *hi - *lo <= 2) dropMenu(files, track, t).show(); else addSongs(files, track, t);
        return;
    }
    // loaded here instead of importAudio: sample and clip must be one undo step
    try {
        auto q = loadSample(files[0]);
        std::string id; int64_t uid = 0;
        change("Audio einfügen"_u, Samples | Playlist, [&](Project& x) { id = tk::ops::addSample(x, q); const auto c = ct::makeClip(x, PClip::Audio, -1, id, track, t); uid = c.uid; ct::addClip(x, c); song::intoProject(x, uid, files[0]); });
        curTrack = track; select({ uid }); setSource(PClip::Audio, id); song::placed(s, uid, files[0]);
    } catch (const std::exception& e) { s.toast(str(e.what())); }
}
Menu PlaylistView::dropMenu(const juce::Array<juce::File>& files, int track, double t) {
    Menu m; m.head(juce::String(files.size()) + " fast gleich lange Dateien"_u).item("Als Stems eines Songs", [this, files, t] { s.importStems(files, t); }).item("Als einzelne Songs", [this, files, track, t] { addSongs(files, track, t); }); return m;
}
void PlaylistView::addSongs(const juce::Array<juce::File>& files, int track, double t) {
    std::vector<std::pair<juce::File, std::shared_ptr<tk::Sample>>> songs;
    for (const auto& f : files) try { songs.push_back({ f, loadSample(f) }); } catch (const std::exception& e) { s.toast(str(e.what())); }
    if (songs.empty()) return;
    // placed at once; grids, warping and positions follow when the analysis is done
    const bool wasEmpty = s.p().clips.empty(); const double bar = s.p().barTicks(); std::vector<int64_t> made; std::vector<std::string> ids; std::vector<juce::File> from; int row = track;
    change("Songs einfügen"_u, Samples | Playlist, [&](Project& x) {
        for (const auto& [f, sample] : songs) {
            const auto id = tk::ops::addSample(x, sample); const auto c = ct::makeClip(x, PClip::Audio, -1, id, row, t);
            if (made.empty() && ct::overlaps(x, row, c.t, c.d)) row = tk::ops::freeTrack(x, c.t, c.d, row);
            made.push_back(c.uid); ids.push_back(id); from.push_back(f); auto k = c; k.track = row; ct::addClip(x, k);
        }
        arrangeSongs(x, made, from, row, t, bar);
    });
    curTrack = row; select({ made.begin(), made.end() }); setSource(PClip::Audio, ids.front());
    auto offer = [this, wasEmpty, first = ids.front()] {   // the first song of an empty project may give it its tempo
        const auto i = s.p().songs.find(first); if (!wasEmpty || i == s.p().songs.end() || i->second.bpm <= 0 || std::abs(i->second.bpm - s.p().tempo) < .005) return; const double bpm = i->second.bpm;
        sure("Tempo übernehmen?"_u, "Der erste Song hat "_u + juce::String(bpm, 2).trimCharactersAtEnd("0").trimCharactersAtEnd(".") + " BPM. Soll das Projekt dieses Tempo bekommen?", "Tempo übernehmen"_u, [view = juce::Component::SafePointer<juce::Component>(this), this, bpm] { if (view != nullptr) s.setValue("tempo", (float)bpm); });
    };
    std::vector<std::pair<juce::File, std::shared_ptr<tk::Sample>>> unknown; for (const auto& q : songs) if (!song::cache().find(q.first)) unknown.push_back(q);
    if (unknown.empty()) return offer();
    std::vector<PClip> asPlaced; for (const auto u : made) asPlaced.push_back(*ct::find(s.p(), u));
    s.hint("Songs werden analysiert …"_u);
    juce::Thread::launch([view = juce::Component::SafePointer<juce::Component>(this), this, unknown, made, ids, from, row, t, bar, asPlaced, offer, document = s.document()] {
        std::vector<std::pair<juce::File, song::Analysis>> found; for (const auto& [f, x] : unknown) found.push_back({ f, song::analyse(*x) });
        juce::MessageManager::callAsync([view, this, found, made, ids, from, row, t, bar, asPlaced, offer, document] {
            if (view == nullptr || s.document() != document) return;
            for (const auto& [f, a] : found) song::cache().put(f, a);
            auto untouched = [&](const Project& x) { for (const auto& k : asPlaced) { const auto* c = ct::find(x, k.uid); if (!c || !(*c == k)) return false; } return true; };
            const bool move = untouched(s.p());
            s.amend(Playlist | Samples, [&](Project& x) {
                if (move && untouched(x)) return arrangeSongs(x, made, from, row, t, bar);
                for (size_t i = 0; i < ids.size(); i++) if (x.samples.count(ids[i])) if (const auto a = song::cache().find(from[i]); a && a->song.bpm > 0) x.songs.emplace(ids[i], a->song);   // edited meanwhile: the grid only
            });
            offer();
        });
    });
}
/** one song after the other on track `row`; two long ones (over 32 bars) are mixed over 8 bars. Analysed songs take their grid and follow the tempo */
void PlaylistView::arrangeSongs(Project& x, const std::vector<int64_t>& uids, const std::vector<juce::File>& files, int row, double t, double bar) {
    double end = t; bool longBefore = false;
    for (size_t i = 0; i < uids.size(); i++) {
        auto* c = ct::find(x, uids[i]); if (!c) continue; const bool mix = i > 0 && longBefore && c->d > 32 * bar; const double want = i == 0 ? t : std::max(0.0, mix ? end - 8 * bar : end);
        c->t = std::round(want); c->fadeIn = c->fadeOut = 0; song::intoProject(x, uids[i], files[i]); c = ct::find(x, uids[i]);
        // a warped song has its bar lines on the project's: move it by whole bars only
        if (c->warp && i > 0) { const double bars = (want - c->t) / bar; c->t += (mix ? std::round(bars) : std::ceil(bars - 1e-6)) * bar; }
        c->track = row; end = c->t + c->d; longBefore = c->d > 32 * bar;
    }
    ct::crossfade(x, ct::Ids(uids.begin(), uids.end()));   // overlapping songs: equal-power fades, so the mix does not get louder
}
} // namespace ui
