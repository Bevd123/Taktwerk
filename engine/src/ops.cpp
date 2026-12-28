#include "tk/ops.h"
#include "tk/dsp.h"
#include "external_host.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <set>
namespace tk {
int64_t newUid() { static std::atomic<int64_t> n { 1 }; return n.fetch_add(1, std::memory_order_relaxed); }
}
namespace tk::ops {
const char* const kPalette[10] = { "#e8705f", "#e0a35c", "#cdbf6a", "#8fb573", "#5fae97", "#62a5c4", "#7f8fd0", "#a883c9", "#cf7fae", "#a89a90" };
namespace {
/** the field behind an address, or nullptr for values that are not floats */
template <class P> auto* field(P& p, const ParamAddr& a) {
    using F = std::conditional_t<std::is_const_v<P>, const float, float>; auto at = [](auto& v, int i) { return i >= 0 && i < (int)v.size() ? &v[(size_t)i] : nullptr; };
    switch (a.kind) {
        case ParamAddr::Swing: return (F*)&p.swing; case ParamAddr::XFade: return (F*)&p.xfade; case ParamAddr::MasterPitch: return (F*)&p.masterPitch;
        case ParamAddr::ChVol: if (auto* c = at(p.channels, a.a)) return (F*)&c->vol; break; case ParamAddr::ChPan: if (auto* c = at(p.channels, a.a)) return (F*)&c->pan; break; case ParamAddr::ChPitch: if (auto* c = at(p.channels, a.a)) return (F*)&c->pitch; break;
        case ParamAddr::ChParam: if (auto* c = at(p.channels, a.a)) return (F*)at(c->params, a.c); break;
        case ParamAddr::InsVol: if (auto* m = at(p.inserts, a.a)) return (F*)&m->vol; break; case ParamAddr::InsPan: if (auto* m = at(p.inserts, a.a)) return (F*)&m->pan; break; case ParamAddr::InsWidth: if (auto* m = at(p.inserts, a.a)) return (F*)&m->width; break;
        case ParamAddr::InsEqL: if (auto* m = at(p.inserts, a.a)) return (F*)&m->eqL; break; case ParamAddr::InsEqM: if (auto* m = at(p.inserts, a.a)) return (F*)&m->eqM; break; case ParamAddr::InsEqH: if (auto* m = at(p.inserts, a.a)) return (F*)&m->eqH; break;
        case ParamAddr::Send: if (auto* m = at(p.inserts, a.a)) if (auto i = m->sends.find(a.b); i != m->sends.end()) return (F*)&i->second; break;
        case ParamAddr::FxMix: if (auto* m = at(p.inserts, a.a)) if (auto* f = at(m->fx, a.b)) return (F*)&f->mix; break; case ParamAddr::FxParam: if (auto* m = at(p.inserts, a.a)) if (auto* f = at(m->fx, a.b)) return (F*)at(f->params, a.c); break;
        default: break;
    }
    return (F*)nullptr;
}
/** dissolves those of `groups` that have fewer than two clips left */
void dropLoneGroups(Project& p, const std::set<std::string>& groups) {
    if (groups.empty()) return;
    std::map<std::string_view, int> n; for (const auto& c : p.clips) if (groups.count(c.group)) n[c.group]++;
    std::set<std::string> lone; for (const auto& g : groups) if (n[g] < 2) lone.insert(g);
    for (auto& c : p.clips) if (lone.count(c.group)) c.group.clear();
}
template <class F> void eraseClips(Project& p, F&& gone) {
    std::set<std::string> touched; std::erase_if(p.clips, [&](const PClip& c) { if (!gone(c)) return false; if (!c.group.empty()) touched.insert(c.group); return true; });
    dropLoneGroups(p, touched);
}
bool finite(double v) { return std::isfinite(v); }
template <class T> void moveItem(std::vector<T>& v, int from, int to) { auto x = std::move(v[(size_t)from]); v.erase(v.begin() + from); v.insert(v.begin() + to, std::move(x)); }
/** autos keep a path string; indices are derived from it after every structural change */
void resolveAutos(Project& p) { for (auto& a : p.autos) a.addr = p.resolve(a.target); }
void dropDeadAutos(Project& p) { for (int i = (int)p.autos.size(); i-- > 0;) if (p.autos[(size_t)i].addr.kind == ParamAddr::None) removeAuto(p, i); }
/** the bool behind a fadeable switch: ChOn/InsOn hold "mute", FxOn holds "on" */
template <class P> auto* toggle(P& p, const ParamAddr& a) {
    using B = std::conditional_t<std::is_const_v<P>, const bool, bool>;
    if (a.kind == ParamAddr::ChOn && a.a >= 0 && a.a < (int)p.channels.size()) return (B*)&p.channels[(size_t)a.a].mute;
    if (a.kind == ParamAddr::InsOn && a.a >= 0 && a.a < (int)p.inserts.size()) return (B*)&p.inserts[(size_t)a.a].mute;
    if (a.kind == ParamAddr::FxOn && a.a >= 0 && a.a < (int)p.inserts.size() && a.b >= 0 && a.b < (int)p.inserts[(size_t)a.a].fx.size()) return (B*)&p.inserts[(size_t)a.a].fx[(size_t)a.b].on;
    return (B*)nullptr;
}
bool defaultName(const std::string& n) { return n.rfind("Insert ", 0) == 0 && n.size() > 7 && n.find_first_not_of("0123456789", 7) == std::string::npos; }
/** after inserts moved: `to` maps an old index to the new one, -1 = gone (channels and clips then go to the Master) */
template <class F> void remapInserts(Project& p, F&& to) {
    auto home = [&](int x) { return std::max(0, to(x)); };
    for (auto& c : p.channels) c.insert = home(c.insert); for (auto& c : p.clips) c.insert = home(c.insert);
    for (auto& m : p.inserts) { std::map<int, float> s; for (auto& [k, v] : m.sends) if (to(k) >= 0) s[to(k)] = v; m.sends = std::move(s); for (auto& f : m.fx) if (const ModuleDef* d = moduleDef(f)) if (const int sc = d->index("sc"); sc >= 0 && sc < (int)f.params.size()) f.params[(size_t)sc] = (float)home((int)std::lround(f.params[(size_t)sc])); }
    for (auto& a : p.autos) if (a.target.rfind("mx/", 0) == 0) { const auto e = a.target.find('/', 3); if (e == std::string::npos) continue; const int k = to(std::atoi(a.target.substr(3, e - 3).c_str())); if (k < 0) { a.target.clear(); continue; } std::string rest = a.target.substr(e); if (rest.rfind("/send/", 0) == 0) { const int t = to(std::atoi(rest.c_str() + 6)); if (t < 0) { a.target.clear(); continue; } rest = "/send/" + std::to_string(t); } a.target = "mx/" + std::to_string(k) + rest; }
    for (size_t i = 1; i < p.inserts.size(); i++) if (defaultName(p.inserts[i].name)) p.inserts[i].name = "Insert " + std::to_string(i);
}
std::string kindId(const ParamAddr& a) { switch (a.kind) { case ParamAddr::InsVol: return "vol"; case ParamAddr::InsPan: return "pan"; case ParamAddr::InsWidth: return "width"; case ParamAddr::InsEqL: return "eqL"; case ParamAddr::InsEqM: return "eqM"; case ParamAddr::InsEqH: return "eqH"; default: return a.def.id; } }
}
float value(const Project& p, const ParamAddr& a) {
    if (a.kind == ParamAddr::Tempo) return (float)p.tempo; if (const float* f = field(p, a)) return *f;
    if (const bool* b = toggle(p, a)) return (a.kind == ParamAddr::FxOn ? *b : !*b) ? 1.f : 0.f;
    if (a.kind == ParamAddr::ChOther && a.a >= 0 && a.a < (int)p.channels.size()) { const auto& c = p.channels[(size_t)a.a]; const auto& id = a.def.id; if (id == "arpMode") return (float)c.arpMode; if (id == "arpRate") return (float)c.arpRate; if (id == "arpOct") return (float)c.arpOct; if (id == "arpGate") return c.arpGate; if (id == "echoN") return (float)c.echoN; if (id == "echoTime") return c.echoTime; if (id == "echoFb") return c.echoFb; if (id == "echoPitch") return (float)c.echoPitch; }
    return 0;
}
void setValue(Project& p, const ParamAddr& a, float v) {
    if (a.kind == ParamAddr::None) return; v = a.def.options.empty() ? clampv(v, a.def.min, a.def.max) : clampv(std::round(v), 0.f, (float)a.def.options.size() - 1); if (a.kind == ParamAddr::Tempo) { p.tempo = v; return; } if (float* f = field(p, a)) { *f = v; return; }
    if (bool* b = toggle(p, a)) { *b = (v >= .5f) == (a.kind == ParamAddr::FxOn); return; }
    if (a.kind == ParamAddr::ChOther && a.a >= 0 && a.a < (int)p.channels.size()) { auto& c = p.channels[(size_t)a.a]; const auto& id = a.def.id; const int n = (int)std::lround(v); if (id == "arpMode") c.arpMode = n; else if (id == "arpRate") c.arpRate = n; else if (id == "arpOct") c.arpOct = n; else if (id == "arpGate") c.arpGate = v; else if (id == "echoN") c.echoN = n; else if (id == "echoTime") c.echoTime = v; else if (id == "echoFb") c.echoFb = v; else if (id == "echoPitch") c.echoPitch = n; }
}
std::string path(const Project& p, const ParamAddr& a) {
    switch (a.kind) {
        case ParamAddr::None: return ""; case ParamAddr::Tempo: case ParamAddr::Swing: case ParamAddr::MasterPitch: case ParamAddr::XFade: return a.def.id;
        case ParamAddr::ChVol: case ParamAddr::ChPan: case ParamAddr::ChPitch: case ParamAddr::ChOther: case ParamAddr::ChOn: return "ch/" + p.channels[(size_t)a.a].id + "/" + a.def.id; case ParamAddr::ChParam: return "ch/" + p.channels[(size_t)a.a].id + "/p/" + a.def.id;
        case ParamAddr::Send: return "mx/" + std::to_string(a.a) + "/send/" + std::to_string(a.b); case ParamAddr::FxMix: return "mx/" + std::to_string(a.a) + "/fx/" + p.inserts[(size_t)a.a].fx[(size_t)a.b].id + "/~mix"; case ParamAddr::FxOn: case ParamAddr::FxParam: return "mx/" + std::to_string(a.a) + "/fx/" + p.inserts[(size_t)a.a].fx[(size_t)a.b].id + "/" + a.def.id;
        default: return "mx/" + std::to_string(a.a) + "/" + kindId(a);
    }
}
std::string displayName(const Project& p, const ParamAddr& a) {
    switch (a.kind) { case ParamAddr::None: return "?"; case ParamAddr::Tempo: case ParamAddr::Swing: case ParamAddr::MasterPitch: case ParamAddr::XFade: return a.def.name; case ParamAddr::ChOn: case ParamAddr::ChVol: case ParamAddr::ChPan: case ParamAddr::ChPitch: case ParamAddr::ChOther: case ParamAddr::ChParam: return p.channels[(size_t)a.a].name + ": " + a.def.name;
        case ParamAddr::Send: return p.inserts[(size_t)a.a].name + " → " + (a.b < (int)p.inserts.size() ? p.inserts[(size_t)a.b].name : "?"); case ParamAddr::FxMix: case ParamAddr::FxOn: case ParamAddr::FxParam: { const auto& f = p.inserts[(size_t)a.a].fx[(size_t)a.b]; const ModuleDef* d = moduleDef(f); return p.inserts[(size_t)a.a].name + " · " + (d ? d->name : f.type) + ": " + a.def.name; } default: return p.inserts[(size_t)a.a].name + ": " + a.def.name; }
}
std::string format(const ParamDef& d, float v) {
    char b[64]; auto f = [&](const char* fmt, auto... x) { std::snprintf(b, sizeof b, fmt, x...); std::string s = b; std::replace(s.begin(), s.end(), '.', ','); return s; };
    if (d.id == "xfade") return v <= .005f ? "A" : v >= .995f ? "B" : std::abs(v - .5f) < .005f ? "Mitte" : f("%.0f %% %s", std::abs(v - .5f) * 200, v < .5f ? "A" : "B");
    if (!d.options.empty()) return d.options[(size_t)clampv((int)std::lround(v), 0, (int)d.options.size() - 1)];
    if (d.id == "vol" || d.id == "send") { const float g = volToGain(v); return g <= 1e-5f ? "-∞ dB" : f("%+.1f dB", toDb(g)); } if (d.id == "pan") return std::abs(v) < .005f ? "Mitte" : f("%.0f %% %s", std::abs(v) * 100, v < 0 ? "L" : "R");
    if (d.unit == "%") return f("%.0f %%", v * 100); if (d.unit == "Hz") return v >= 1000 ? f("%.2f kHz", v / 1000) : v < 20 ? f("%.2f Hz", v) : f("%.0f Hz", v); if (d.unit == "s") return v < 1 ? f("%.0f ms", v * 1000) : f("%.2f s", v); if (d.unit == "dB") return f("%+.1f dB", v);
    const int dec = d.step > 0 ? std::max(0, (int)-std::floor(std::log10(d.step) + 1e-6)) : std::abs(v) >= 100 ? 0 : 2; auto s = f("%.*f", dec, v); return d.unit.empty() ? s : s + " " + d.unit;
}
std::string freshId(const char* pre) { static const auto t0 = std::chrono::system_clock::now().time_since_epoch().count() / 1000; char b[48]; std::snprintf(b, sizeof b, "%s%llx%llx", pre, (unsigned long long)t0, (unsigned long long)newUid()); return b; }

namespace {
/** type, data, parameters. false: unknown built-in type */
template <class M> bool module(M& m, const std::string& type, const std::unordered_map<std::string, ModuleDef>& builtIn) {
    m.type = type; m.ext = {};
    if (isExternal(type)) { ext::describe(type, "{}", {}, m.params, m.ext); m.data = m.ext.def->data.empty() ? "{}" : m.ext.def->data; if (!m.ext.missing) { m.ext = {}; ext::describe(type, m.data, {}, m.params, m.ext); } return true; }
    const auto i = builtIn.find(type); if (i == builtIn.end()) { m.params.clear(); m.data.clear(); return false; }
    m.params = i->second.defaults(); m.data = i->second.data; return true;
}
}
void setModule(PChannel& c, const std::string& type) { module(c, type, Defs::get().instruments); }
void setModule(PFx& f, const std::string& type) { module(f, type, Defs::get().effects); }
void relinkExternal(Project& p) {
    auto again = [](auto& m) {
        if (!isExternal(m.type) || !m.ext.def) return;
        std::vector<std::pair<std::string, float>> stored; for (size_t k = 0; k < std::min(m.params.size(), m.ext.def->params.size()); k++) stored.push_back({ m.ext.def->params[k].id, m.params[k] });
        ext::describe(m.type, m.data, stored, m.params, m.ext);
    };
    for (auto& c : p.channels) again(c); for (auto& m : p.inserts) for (auto& f : m.fx) again(f);
    resolveAutos(p);
}
int addChannel(Project& p, const std::string& type, int at) {
    PChannel c {}; if (!module(c, type, Defs::get().instruments)) return -1; c.id = freshId("c"); c.name = moduleDef(c)->name; c.vol = .8f; c.arpRate = 3; c.arpOct = 1; c.arpGate = .8f; c.echoTime = 36; c.echoFb = .55f; c.color = kPalette[p.channels.size() * 3 % 10];
    if (at < 0 || at > (int)p.channels.size()) at = (int)p.channels.size(); p.channels.insert(p.channels.begin() + at, std::move(c)); for (auto& q : p.patterns) q.notes.insert(q.notes.begin() + at, std::vector<PNote>()); resolveAutos(p); return at;
}
void removeChannel(Project& p, int i) { p.channels.erase(p.channels.begin() + i); for (auto& q : p.patterns) q.notes.erase(q.notes.begin() + i); resolveAutos(p); dropDeadAutos(p); }
void moveChannel(Project& p, int from, int to) { if (from == to) return; moveItem(p.channels, from, to); for (auto& q : p.patterns) moveItem(q.notes, from, to); resolveAutos(p); }
int cloneChannel(Project& p, int i) { auto c = p.channels[(size_t)i]; c.id = freshId("c"); c.name += " 2"; p.channels.insert(p.channels.begin() + i + 1, std::move(c)); for (auto& q : p.patterns) { auto n = q.notes[(size_t)i]; for (auto& x : n) x.uid = newUid(); q.notes.insert(q.notes.begin() + i + 1, std::move(n)); } resolveAutos(p); return i + 1; }
/** `d` lists the preset's indices; `own` (external modules: the project's order) the values */
static void preset(std::vector<float>& v, std::string& data, const ModuleDef& d, const ModuleDef& own, const Preset& q, bool external) {
    // an external preset that only brings a state leaves the values: the application captures them afterwards
    if (external && q.params.empty() && !q.data.empty()) { data = q.data; return; }
    const int sc = own.index("sc"); const float keep = sc >= 0 && sc < (int)v.size() ? v[(size_t)sc] : 0; v = own.defaults();
    for (auto& [i, x] : q.params) if (i >= 0 && i < (int)d.params.size()) { const int k = &own == &d ? i : own.index(d.params[(size_t)i].id); if (k >= 0) v[(size_t)k] = x; }
    if (sc >= 0) v[(size_t)sc] = keep; if (!q.data.empty()) data = q.data;
}
void applyPreset(PChannel& c, const ModuleDef& d, const Preset& q) { preset(c.params, c.data, d, isExternal(c.type) && c.ext.def ? *c.ext.def : d, q, isExternal(c.type)); }
void applyPreset(PFx& f, const ModuleDef& d, const Preset& q) { preset(f.params, f.data, d, isExternal(f.type) && f.ext.def ? *f.ext.def : d, q, isExternal(f.type)); }
int addPattern(Project& p, const std::string& name) { PPattern q; q.id = freshId("p"); q.name = name.empty() ? "Pattern " + std::to_string(p.patterns.size() + 1) : name; q.len = 0; q.notes.resize(p.channels.size()); q.color = kPalette[p.patterns.size() % 10]; p.patterns.push_back(std::move(q)); return (int)p.patterns.size() - 1; }
int clonePattern(Project& p, int i) { auto q = p.patterns[(size_t)i]; q.id = freshId("p"); q.name += " Kopie"; for (auto& l : q.notes) for (auto& n : l) n.uid = newUid(); p.patterns.insert(p.patterns.begin() + i + 1, std::move(q)); for (auto& c : p.clips) if (c.type == PClip::Pattern && c.ref > i) c.ref++; return i + 1; }
static void dropRef(Project& p, PClip::Type t, int i) { eraseClips(p, [&](const PClip& c) { return c.type == t && c.ref == i; }); for (auto& c : p.clips) if (c.type == t && c.ref > i) c.ref--; }
void removePattern(Project& p, int i) { p.patterns.erase(p.patterns.begin() + i); dropRef(p, PClip::Pattern, i); if (p.patterns.empty()) addPattern(p, ""); }
int addAuto(Project& p, const std::string& target, double len) { PAuto a; a.id = freshId("a"); a.target = target; a.addr = p.resolve(target); if (a.addr.kind == ParamAddr::None) return -1; a.name = displayName(p, a.addr); a.len = len; a.fine = true; const float n = a.addr.def.norm(value(p, a.addr)); a.pts = { { 0, n, 0, false, false }, { len, n, 0, false, false } }; a.color = kPalette[(p.autos.size() * 3 + 5) % 10]; p.autos.push_back(std::move(a)); return (int)p.autos.size() - 1; }
void removeAuto(Project& p, int i) { p.autos.erase(p.autos.begin() + i); dropRef(p, PClip::Auto, i); }
PFx newFx(const std::string& type) { PFx f {}; f.id = freshId("f"); f.on = true; f.mix = 1; setModule(f, type); return f; }
int addInsert(Project& p) { if (p.inserts.size() >= 256) return 255; /* the loader's limit: no new one, callers get the last */ PInsert m {}; m.name = p.inserts.empty() ? "Master" : "Insert " + std::to_string(p.inserts.size()); m.vol = .8f; m.width = 1; m.fx.resize(8); if (!p.inserts.empty()) m.sends[0] = .8f; m.color = p.inserts.empty() ? "#e8705f" : "#6d666b"; p.inserts.push_back(std::move(m)); return (int)p.inserts.size() - 1; }
void removeInsert(Project& p, int i) {
    if (i <= 0 || i >= (int)p.inserts.size()) return; std::vector<char> fed; for (auto& m : p.inserts) fed.push_back(!m.sends.empty());
    p.inserts.erase(p.inserts.begin() + i); fed.erase(fed.begin() + i); remapInserts(p, [&](int x) { return x == i ? -1 : x > i ? x - 1 : x; });
    for (size_t k = 1; k < p.inserts.size(); k++) if (fed[k] && p.inserts[k].sends.empty()) p.inserts[k].sends[0] = .8f;
    resolveAutos(p); dropDeadAutos(p);
}
void moveInsert(Project& p, int from, int to) {
    const int n = (int)p.inserts.size(); if (from <= 0 || to <= 0 || from >= n || to >= n || from == to) return;
    moveItem(p.inserts, from, to); remapInserts(p, [&](int x) { return x == from ? to : from < to && x > from && x <= to ? x - 1 : from > to && x >= to && x < from ? x + 1 : x; }); resolveAutos(p);
}
bool canRoute(const Project& p, int from, int to) { if (from == to || from <= 0) return false; std::set<int> seen; std::vector<int> st { to }; while (!st.empty()) { const int x = st.back(); st.pop_back(); if (x == from) return false; if (x < 0 || x >= (int)p.inserts.size() || !seen.insert(x).second) continue; for (auto& [k, v] : p.inserts[(size_t)x].sends) st.push_back(k); } return true; }
void growTracks(Project& p, int n) { while ((int)p.tracks.size() < n) { PTrack t; t.id = freshId("t"); t.name = "Spur " + std::to_string(p.tracks.size() + 1); t.color = "#6d666b"; p.tracks.push_back(std::move(t)); } }
int freeTrack(const Project& p, double t, double d, int from) { for (int i = from;; i++) { bool ok = true; for (auto& c : p.clips) if (c.track == i && c.t < t + d && c.t + c.d > t) { ok = false; break; } if (ok) return i; } }
std::string addSample(Project& p, SamplePtr s) { for (auto& [k, v] : p.samples) if (v == s) return k; std::string id = s->id; if (id.empty() || p.samples.count(id)) id = freshId("s"); if (id != s->id) { auto c = std::make_shared<Sample>(*s); c->id = id; s = c; } p.samples[id] = s; return id; }
void removeSample(Project& p, const std::string& id) { eraseClips(p, [&](const PClip& c) { return c.type == PClip::Audio && c.sample == id; }); p.samples.erase(id); p.songs.erase(id); }
void cleanSamples(Project& p) {
    std::set<std::string_view> used; for (const auto& c : p.clips) if (c.type == PClip::Audio) used.insert(c.sample);
    std::erase_if(p.samples, [&](const auto& s) {
        if (used.count(s.first)) return false; const std::string quoted = '"' + s.first + '"';   // sampler, pad and slicer data name samples in their JSON
        for (const auto& c : p.channels) if (c.data.find(quoted) != std::string::npos) return false;
        for (const auto& m : p.inserts) for (const auto& f : m.fx) if (f.data.find(quoted) != std::string::npos) return false;
        return true;
    });
    std::erase_if(p.songs, [&](const auto& s) { return !p.sample(s.first); });
}
void removeClips(Project& p, std::span<const int64_t> uids) { const std::set<int64_t> gone(uids.begin(), uids.end()); eraseClips(p, [&](const PClip& c) { return gone.count(c.uid) != 0; }); }
void regroup(std::span<PClip> copies) {
    std::map<std::string, std::string> fresh;
    for (auto& c : copies) { std::erase_if(c.env, [](const PEnv& e) { return isRecord(e); }); if (c.group.empty()) continue; auto& g = fresh[c.group]; if (g.empty()) g = freshId("g"); c.group = g; }
}
void clearEnv(PClip& c, std::string_view param) { std::erase_if(c.env, [&](const PEnv& e) { return param.empty() ? !isRecord(e) : e.param == param; }); }
void setEnv(PClip& c, const std::string& param, std::vector<PAutoPoint> pts) {
    std::erase_if(pts, [](const PAutoPoint& q) { return !finite(q.t) || !finite(q.v) || !finite(q.c); });
    if (isRecord({ param, {} })) {             // data, not a curve: neither sorted nor clamped, and outside the curve limit
        if (param.size() > 256 || pts.empty()) return clearEnv(c, param);
        for (auto& e : c.env) if (e.param == param) { e.pts = std::move(pts); return; }
        c.env.push_back({ param, std::move(pts) }); return;
    }
    for (auto& q : pts) { q.t = clampv(q.t, -1e7, 1e7); q.v = clampv(q.v, 0.f, 1.f); q.c = clampv(q.c, -1.f, 1.f); }
    std::stable_sort(pts.begin(), pts.end(), [](const PAutoPoint& a, const PAutoPoint& b) { return a.t < b.t; });
    if (pts.size() > 100000) pts.resize(100000);
    if (param.empty() || param.size() > 64 || pts.empty()) return clearEnv(c, param.empty() ? std::string_view("?") : std::string_view(param));
    for (auto& e : c.env) if (e.param == param) { e.pts = std::move(pts); return; }
    if (std::count_if(c.env.begin(), c.env.end(), [](const PEnv& e) { return !isRecord(e); }) < 32) c.env.push_back({ param, std::move(pts) });
}
void setSong(Project& p, const std::string& id, PSong s) {
    s.bpm = finite(s.bpm) && s.bpm > 0 ? clampv(s.bpm, 10.0, 1000.0) : 0;
    s.first = finite(s.first) ? clampv(s.first, -1e5, 1e6) : 0;
    s.gridSure = finite(s.gridSure) ? clampv(s.gridSure, 0.f, 1.f) : 0; s.keySure = finite(s.keySure) ? clampv(s.keySure, 0.f, 1.f) : 0;
    s.beatsPerBar = clampv(s.beatsPerBar, 1, 32); s.root = s.root >= 0 && s.root < 12 ? s.root : -1;
    // marks must rise in both seconds and beats, else the mapping between them has no inverse
    std::erase_if(s.marks, [](const PWarp& m) { return !finite(m.sec) || !finite(m.beat) || std::abs(m.sec) > 1e6 || std::abs(m.beat) > 1e7; });
    std::stable_sort(s.marks.begin(), s.marks.end(), [](const PWarp& a, const PWarp& b) { return a.sec < b.sec; });
    size_t n = 0; for (const auto& m : s.marks) if (n < 100000 && (n == 0 || (m.sec > s.marks[n - 1].sec + 1e-6 && m.beat > s.marks[n - 1].beat + 1e-6))) s.marks[n++] = m;
    s.marks.resize(n < 2 ? 0 : n);
    std::erase_if(s.sections, [](const PSection& q) { return !finite(q.beat) || std::abs(q.beat) > 1e7; });
    std::stable_sort(s.sections.begin(), s.sections.end(), [](const PSection& a, const PSection& b) { return a.beat < b.beat; });
    if (s.sections.size() > 1000) s.sections.resize(1000);
    if (id.empty() || s == PSong {}) p.songs.erase(id); else p.songs[id] = std::move(s);
}
} // namespace tk::ops
