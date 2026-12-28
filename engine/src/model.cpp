// Project JSON -> tk::Project. Mirrors loadProject()/importFile() of the web version.
#include "tk/archive.h"
#include "tk/dsp.h"
#include "tk/model.h"
#include "external_host.h"
#include "json.hpp"
#include "tk/ops.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <unordered_map>

namespace tk {
namespace {
using nlohmann::json;

// far above real projects, low enough that loading a hostile file stays cheap
constexpr size_t kMaxChannels = 2000, kMaxPatterns = 10000, kMaxNoteLists = 2000000 /* channels x patterns */,
    kMaxNotes = 2000000, kMaxClips = 100000, kMaxAutos = 10000, kMaxPoints = 1000000, kMaxTracks = 10000, kMaxSongs = 10000, kMaxMarks = 1000000, kMaxRecordBytes = 8000000;

[[noreturn]] void broken(const std::string& what) { throw std::runtime_error("Die Projektdatei ist beschädigt: " + what); }

// Scalars are forgiving (missing or wrong type = web default), limits keep damaged values from hanging the sequencer.
double num(const json& o, const char* k, double def, double lo = -1e9, double hi = 1e9) {
    const auto i = o.find(k);
    if (i == o.end()) return def;
    const double x = i->is_number() ? i->get<double>() : i->is_boolean() ? (double)i->get<bool>() : def;
    return std::isfinite(x) ? clampv(x, lo, hi) : def;
}
float numf(const json& o, const char* k, double def, double lo = -1e9, double hi = 1e9) { return (float)num(o, k, def, lo, hi); }
int numi(const json& o, const char* k, int def, int lo, int hi) { return (int)std::lround(num(o, k, def, lo, hi)); }
bool flag(const json& o, const char* k, bool def = false) { return num(o, k, def) != 0; }
std::string str(const json& o, const char* k, const std::string& def = {}) {
    const auto i = o.find(k);
    return i != o.end() && i->is_string() ? i->get<std::string>() : def;
}
// Containers are strict: a wrong type means the file is damaged.
const json& member(const json& o, const char* k, json::value_t type) {
    static const json none;
    const auto i = o.find(k);
    if (i == o.end() || i->is_null()) return none;
    if (i->type() != type) broken(std::string("Feld \"") + k + "\" hat den falschen Typ.");
    return *i;
}
const json& arr(const json& o, const char* k) { return member(o, k, json::value_t::array); }
const json& obj(const json& o, const char* k) { return member(o, k, json::value_t::object); }
const json& object(const json& o, const char* what) { if (!o.is_object()) broken(std::string(what) + " ist kein Objekt."); return o; }
std::string dataText(const json& o) { const auto i = o.find("data"); return i != o.end() && !i->is_null() ? i->dump() : "{}"; }

std::vector<float> params(const ModuleDef* d, const json& o) {
    if (!d) return {};
    auto out = d->defaults();
    for (const auto& [id, val] : obj(o, "params").items())
        if (const int i = d->index(id); i >= 0 && (val.is_number() || val.is_boolean())) out[(size_t)i] = numf(obj(o, "params"), id.c_str(), out[(size_t)i]);
    return out;
}
/** params and definition of an external module: values are stored by id, whatever the installed version lists */
void external(const std::string& type, const std::string& data, const json& o, std::vector<float>& out, PExt& e) {
    std::vector<std::pair<std::string, float>> stored;
    for (const auto& [id, val] : obj(o, "params").items()) if (val.is_number() || val.is_boolean()) stored.push_back({ id, numf(obj(o, "params"), id.c_str(), 0) });
    ext::describe(type, data, stored, out, e);
}
const ModuleDef* module(const std::unordered_map<std::string, ModuleDef>& m, const std::string& id) {
    const auto i = m.find(id);
    return i == m.end() ? nullptr : &i->second;
}

bool base64(const std::string& s, std::string& out) {
    uint32_t acc = 0; int bits = 0;
    out.reserve(s.size() / 4 * 3);
    for (const char c : s) {
        int v;
        if (c >= 'A' && c <= 'Z') v = c - 'A'; else if (c >= 'a' && c <= 'z') v = c - 'a' + 26; else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+') v = 62; else if (c == '/') v = 63; else if (c == '=') break; else if (c == '\n' || c == '\r' || c == ' ') continue; else return false;
        acc = (acc << 6) | (uint32_t)v; bits += 6;
        if (bits >= 8) { bits -= 8; out.push_back((char)(acc >> bits)); }
    }
    return true;
}
/** 16/24/32 bit PCM or 32 bit float; false if unreadable */
bool decodeWav(const std::string& b, Sample& s) {
    auto u = [&](size_t o, int n) { uint32_t x = 0; for (int i = 0; i < n; i++) x |= (uint32_t)(uint8_t)b[o + (size_t)i] << (8 * i); return x; };
    if (b.size() < 44 || b.compare(0, 4, "RIFF") || b.compare(8, 4, "WAVE")) return false;
    int ch = 0, bits = 0, fmt = 0;
    for (size_t o = 12; o + 8 <= b.size();) {
        const size_t n = u(o + 4, 4), d = o + 8;
        if (!b.compare(o, 4, "fmt ") && d + 16 <= b.size()) {
            fmt = (int)u(d, 2); ch = (int)u(d + 2, 2); s.sampleRate = u(d + 4, 4); bits = (int)u(d + 14, 2);
            if (fmt == 0xFFFE && n >= 26 && d + 26 <= b.size()) fmt = (int)u(d + 24, 2);
        } else if (!b.compare(o, 4, "data")) {
            const bool pcm = fmt == 1 && (bits == 16 || bits == 24 || bits == 32), flt = fmt == 3 && bits == 32;
            if (!(pcm || flt) || ch < 1 || ch > 32 || s.sampleRate < 1000 || s.sampleRate > 768000) return false;
            const int by = bits / 8;
            const size_t frames = std::min(n, b.size() - d) / (size_t)(by * ch);
            for (int c = 0; c < std::min(ch, 2); c++) {
                s.ch[c].resize(frames);
                for (size_t i = 0; i < frames; i++) {
                    const uint32_t w = u(d + (i * (size_t)ch + (size_t)c) * (size_t)by, by);
                    float x;
                    if (flt) { std::memcpy(&x, &w, 4); if (!std::isfinite(x)) x = 0; }
                    else x = (float)((int32_t)(w << (32 - bits)) / 2147483648.0);
                    s.ch[c][i] = x;
                }
            }
            return frames > 0;
        }
        o = d + n + (n & 1);
    }
    return false;
}

// Ranges of js/core/params.js
ParamDef range(const char* id, const char* name, float lo, float hi, float def, float step = 0, const char* unit = "") {
    ParamDef d; d.id = id; d.name = name; d.min = lo; d.max = hi; d.def = def; d.step = step; d.unit = unit; return d;
}
const std::vector<ParamDef>& channelDefs() {
    static const std::vector<ParamDef> defs = [] {
        std::vector<ParamDef> d { range("vol", "Lautstärke", 0, 1, .8f), range("pan", "Panorama", -1, 1, 0), range("pitch", "Tonhöhe", -1200, 1200, 0, 1, "ct"),
            range("arpMode", "Arp", 0, 5, 0), range("arpRate", "Arp-Rate", 0, 5, 3), range("arpOct", "Oktaven", 1, 4, 1, 1), range("arpGate", "Gate", .05f, 1, .8f, 0, "%"),
            range("echoN", "Echos", 0, 8, 0, 1), range("echoTime", "Echo-Zeit", 6, 192, 36, 6), range("echoFb", "Echo-Pegel", .1f, .95f, .55f, 0, "%"), range("echoPitch", "Echo-Pitch", -12, 12, 0, 1, "HT") };
        d[3].options = { "Aus", "Auf", "Ab", "Auf/Ab", "Zufall", "Akkord" };
        d[4].options = { "1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32" };
        return d;
    }();
    return defs;
}
const std::vector<ParamDef>& insertDefs() {
    static const std::vector<ParamDef> d { range("vol", "Lautstärke", 0, 1, .8f), range("pan", "Panorama", -1, 1, 0), range("width", "Stereobreite", 0, 2, 1, 0, "%"),
        range("eqL", "EQ Tief", -18, 18, 0, 0, "dB"), range("eqM", "EQ Mitte", -18, 18, 0, 0, "dB"), range("eqH", "EQ Hoch", -18, 18, 0, 0, "dB") };
    return d;
}

std::vector<std::string_view> split(std::string_view s) {
    std::vector<std::string_view> out;
    for (size_t a = 0;;) {
        const size_t b = s.find('/', a);
        out.push_back(s.substr(a, b == std::string_view::npos ? b : b - a));
        if (b == std::string_view::npos) return out;
        a = b + 1;
    }
}
int toIndex(std::string_view s, size_t size) {
    size_t x = 0;
    if (s.empty() || s.size() > 6) return -1;
    for (const char c : s) { if (c < '0' || c > '9') return -1; x = x * 10 + (size_t)(c - '0'); }
    return x < size ? (int)x : -1;
}

double roundUpToBar(double end, double bar) { return std::max(bar, std::ceil(end / bar) * bar); }

void limit(size_t n, size_t max, const char* what) { if (n > max) broken(std::string("zu viele ") + what + "."); }

void readChannels(const json& j, Project& P) {
    const auto& defs = Defs::get();
    limit(arr(j, "channels").size(), kMaxChannels, "Kanäle");
    for (const auto& c : arr(j, "channels")) {
        object(c, "Ein Kanal");
        PChannel o {};
        o.id = str(c, "id", "c" + std::to_string(P.channels.size())); o.type = str(c, "type"); o.name = str(c, "name", o.type); o.data = dataText(c);
        o.vol = numf(c, "vol", .8, 0, 1); o.pan = numf(c, "pan", 0, -1, 1); o.pitch = numf(c, "pitch", 0, -4800, 4800);
        o.mute = flag(c, "mute"); o.solo = flag(c, "solo"); o.insert = numi(c, "insert", 0, 0, 1000); o.cut = numi(c, "cut", 0, 0, 1000);
        o.arpMode = numi(c, "arpMode", 0, 0, 5); o.arpRate = numi(c, "arpRate", 3, 0, 5); o.arpOct = numi(c, "arpOct", 1, 1, 4); o.arpGate = numf(c, "arpGate", .8, .01, 1);
        o.echoN = numi(c, "echoN", 0, 0, 8); o.echoTime = numf(c, "echoTime", 36, 1, 1e5); o.echoFb = numf(c, "echoFb", .55, 0, 1); o.echoPitch = numi(c, "echoPitch", 0, -48, 48);
        if (isExternal(o.type)) external(o.type, o.data, c, o.params, o.ext); else o.params = params(module(defs.instruments, o.type), c);
        o.color = str(c, "color");
        P.channels.push_back(std::move(o));
    }
}

void readPatterns(const json& j, Project& P) {
    const auto& list = arr(j, "patterns");
    if (list.is_null()) { P.patterns.push_back({ "p0", "Pattern 1", 0, std::vector<std::vector<PNote>>(P.channels.size()) }); return; }
    limit(list.size(), kMaxPatterns, "Patterns");
    limit(list.size() * P.channels.size(), kMaxNoteLists, "Kanal-Pattern-Kombinationen");
    std::unordered_map<std::string_view, size_t> channelAt;
    for (size_t i = 0; i < P.channels.size(); i++) channelAt.emplace(P.channels[i].id, i);
    size_t total = 0;
    const double bar = P.barTicks();
    for (const auto& p : list) {
        object(p, "Ein Pattern");
        PPattern o { str(p, "id", "p" + std::to_string(P.patterns.size())), str(p, "name"), num(p, "len", 0, 0, 1e7), std::vector<std::vector<PNote>>(P.channels.size()), str(p, "color") };
        if (o.len > 0) o.len = std::max(o.len, 1.0);
        double end = 0;                                        // like patLen(): every note counts, step notes by their step
        for (const auto& [cid, notes] : obj(p, "notes").items()) {
            if (!notes.is_array()) broken("Noten eines Patterns sind keine Liste.");
            const auto found = channelAt.find(cid);
            const size_t ch = found == channelAt.end() ? P.channels.size() : found->second;
            limit(total += notes.size(), kMaxNotes, "Noten");
            for (const auto& n : notes) {
                object(n, "Eine Note");
                const PNote x { num(n, "t", 0, 0, 1e7), num(n, "d", kStep, 0, 1e7), numf(n, "k", 60, -128, 256), numf(n, "v", .8, 0, 1), numf(n, "p", 0, -1, 1), numf(n, "fine", 0, -1200, 1200), flag(n, "slide"), flag(n, "mute"), flag(n, "step"), newUid() };
                end = std::max(end, flag(n, "step") ? (std::floor(x.t / kStep) + 1) * kStep : x.t + x.d);
                if (ch < P.channels.size()) o.notes[ch].push_back(x);
            }
        }
        for (auto& v : o.notes) std::stable_sort(v.begin(), v.end(), [](const PNote& a, const PNote& b) { return a.t < b.t; });
        // step notes and orphans can change the automatic length, which PNote cannot express
        if (o.len == 0 && roundUpToBar(end - .5, bar) != P.patLen(o)) o.len = roundUpToBar(end - .5, bar);
        P.patterns.push_back(std::move(o));
    }
}

std::vector<PAutoPoint> readPoints(const json& list) {
    std::vector<PAutoPoint> out;
    for (const auto& q : list) {
        object(q, "Ein Automationspunkt");
        out.push_back({ num(q, "t", 0), numf(q, "v", .5, -1e6, 1e6), numf(q, "c", 0, -1, 1), flag(q, "hold"), flag(q, "smooth") });
    }
    return out;
}

void readAutos(const json& j, Project& P) {
    limit(arr(j, "autos").size(), kMaxAutos, "Automationen");
    size_t total = 0;
    for (const auto& a : arr(j, "autos")) {
        object(a, "Eine Automation");
        limit(total += arr(a, "points").size(), kMaxPoints, "Automationspunkte");
        PAuto o { str(a, "id"), str(a, "name"), str(a, "target"), {}, num(a, "len", P.barTicks(), 0, 1e7), {}, str(a, "color") };
        o.pts = readPoints(arr(a, "points")); o.fine = flag(a, "fine");
        std::stable_sort(o.pts.begin(), o.pts.end(), [](const PAutoPoint& x, const PAutoPoint& y) { return x.t < y.t; });
        P.autos.push_back(std::move(o));
    }
}

using IdIndex = std::unordered_map<std::string_view, int>;
template <class T> IdIndex indexIds(const std::vector<T>& v) {
    IdIndex out;
    for (size_t i = 0; i < v.size(); i++) out.emplace(v[i].id, (int)i);
    return out;
}
int findId(const IdIndex& ids, const std::string& id) {
    const auto i = ids.find(id);
    return i == ids.end() ? -1 : i->second;
}

void readClips(const json& j, Project& P) {
    limit(arr(j, "clips").size(), kMaxClips, "Clips");
    const IdIndex patterns = indexIds(P.patterns), autos = indexIds(P.autos);
    size_t points = 0, records = 0;
    for (const auto& c : arr(j, "clips")) {
        object(c, "Ein Clip");
        const std::string type = str(c, "type"), ref = str(c, "ref");
        PClip o {};
        if (type == "pattern") { o.type = PClip::Pattern; o.ref = findId(patterns, ref); }
        else if (type == "auto") { o.type = PClip::Auto; o.ref = findId(autos, ref); }
        else if (type == "audio") { o.type = PClip::Audio; o.ref = -1; o.sample = ref; }
        else continue;
        o.track = numi(c, "track", 0, 0, 100000); o.t = num(c, "t", 0, 0, 1e7); o.d = num(c, "d", P.barTicks(), 0, 1e7); o.off = num(c, "off", 0, -1e7, 1e7);
        o.mute = flag(c, "mute"); o.gain = numf(c, "gain", 1, 0, 100); o.pitch = numf(c, "pitch", 0, -4800, 4800); o.rate = numf(c, "rate", 1, .01, 100);
        if (o.rate == 0) o.rate = 1;
        o.fadeIn = num(c, "fadeIn", 0, 0, 1e7); o.fadeOut = num(c, "fadeOut", 0, 0, 1e7); o.fadeShape = numi(c, "fadeShape", 0, 0, 1);
        o.stretch = flag(c, "stretch"); o.reverse = flag(c, "reverse"); o.insert = numi(c, "insert", 0, 0, 1000); o.uid = newUid(); o.color = str(c, "color");
        o.warp = flag(c, "warp"); o.keepPitch = flag(c, "keepPitch", true); o.group = str(c, "group");
        for (const auto& e : arr(c, "env")) {
            object(e, "Eine Clip-Kurve");
            const size_t n = arr(e, "points").size();
            if (isRecord({ str(e, "p"), {} })) limit(records += n, kMaxRecordBytes, "Übergangsdaten"); else limit(points += n, kMaxPoints, "Automationspunkte");
            ops::setEnv(o, str(e, "p"), readPoints(arr(e, "points")));
        }
        P.clips.push_back(std::move(o));
    }
}

void readInserts(const json& j, Project& P) {
    const auto& defs = Defs::get();
    const auto& list = arr(j, "inserts");
    const size_t n = list.is_null() ? 17 : std::max<size_t>(1, list.size());
    if (n > 256) broken("zu viele Mixer-Inserts.");
    for (size_t i = 0; i < n; i++) {
        static const json empty = json::object();
        const json& m = i < list.size() ? object(list[i], "Ein Insert") : empty;
        PInsert o { str(m, "name", i ? "Insert " + std::to_string(i) : "Master"), numf(m, "vol", .8, 0, 1), numf(m, "pan", 0, -1, 1), numf(m, "width", 1, 0, 2),
            numf(m, "eqL", 0, -18, 18), numf(m, "eqM", 0, -18, 18), numf(m, "eqH", 0, -18, 18), flag(m, "mute"), flag(m, "solo"), std::vector<PFx>(8), {}, str(m, "color") };
        o.xside = numi(m, "xside", 0, 0, 2);
        const auto& fx = arr(m, "fx");
        for (size_t s = 0; s < std::min<size_t>(8, fx.size()); s++) {
            if (fx[s].is_null()) continue;
            const json& f = object(fx[s], "Ein Effekt");
            const std::string type = str(f, "type");
            o.fx[s] = { str(f, "id", "f" + std::to_string(i) + "-" + std::to_string(s)), type, dataText(f), flag(f, "on", true), numf(f, "mix", 1, 0, 1), params(module(defs.effects, type), f) };
            if (isExternal(type)) external(type, o.fx[s].data, f, o.fx[s].params, o.fx[s].ext);
        }
        if (m.find("sends") == m.end()) { if (i) o.sends[0] = .8f; }
        else for (const auto& [k, val] : obj(m, "sends").items())
            if (const int t = toIndex(k, n); t >= 0 && val.is_number()) o.sends[t] = numf(obj(m, "sends"), k.c_str(), .8, 0, 1);
        P.inserts.push_back(std::move(o));
    }
}

void readSongs(const json& j, Project& P) {
    const auto& songs = obj(j, "songs");
    limit(songs.size(), kMaxSongs, "Songs");
    size_t marks = 0;
    for (const auto& [id, v] : songs.items()) {
        object(v, "Ein Song");
        PSong s;
        s.bpm = num(v, "bpm", 0); s.first = num(v, "first", 0); s.beatsPerBar = numi(v, "beatsPerBar", 4, 1, 32); s.root = numi(v, "root", -1, -1, 11); s.minor = flag(v, "minor");
        s.gridSure = numf(v, "gridSure", 0, 0, 1); s.keySure = numf(v, "keySure", 0, 0, 1);
        limit(marks += arr(v, "marks").size() + arr(v, "sections").size(), kMaxMarks, "Taktmarken");
        for (const auto& m : arr(v, "marks"))
            if (m.is_array() && m.size() == 2 && m[0].is_number() && m[1].is_number()) s.marks.push_back({ m[0].get<double>(), m[1].get<double>() });
        for (const auto& q : arr(v, "sections")) { object(q, "Ein Songteil"); s.sections.push_back({ num(q, "beat", 0), str(q, "name") }); }
        ops::setSong(P, id, std::move(s));
    }
}

void readAudio(const json& j, Project& P) {
    const auto& meta = obj(j, "samples");
    for (const auto& [id, text] : obj(j, "audio").items()) {
        auto s = std::make_shared<Sample>();
        std::string bytes;
        // one unreadable sample must not lose the whole project (the web version only warns)
        if (!text.is_string() || !base64(text.get_ref<const std::string&>(), bytes) || !decodeWav(bytes, *s)) continue;
        s->id = id; s->name = "Sample";
        if (const auto m = meta.find(id); m != meta.end() && m->is_object()) { s->name = str(*m, "name", s->name); s->cat = str(*m, "cat"); s->bpm = numf(*m, "bpm", 0, 0, 1000); s->bars = numf(*m, "bars", 0, 0, 1e6); }
        P.samples[id] = std::move(s);
    }
}
} // namespace

float PAuto::value(double tick) const {
    auto cl = [](double x) { return (float)clampv(x, 0.0, 1.0); };
    if (pts.empty()) return .5f;
    const auto it = std::upper_bound(pts.begin(), pts.end(), tick, [](double t, const PAutoPoint& p) { return t < p.t; });
    if (it == pts.begin()) return cl(pts.front().v);
    if (it == pts.end()) return cl(pts.back().v);
    const PAutoPoint &a = *(it - 1), &b = *it;
    double x = (tick - a.t) / (b.t - a.t);
    if (a.hold) return cl(x >= 1 ? b.v : a.v);
    x = clampv(x, 0.0, 1.0);
    if (a.c != 0) {
        const double e = std::log(.5 - .49 * std::min(1.0, std::abs((double)a.c))) / std::log(.5);
        x = a.c > 0 ? 1 - std::pow(1 - x, e) : std::pow(x, e);
    }
    if (a.smooth) x = x * x * (3 - 2 * x);
    return cl((double)a.v + ((double)b.v - (double)a.v) * x);
}

double Project::patLen(const PPattern& p) const {
    if (p.len > 0) return p.len;
    double end = 0;
    for (const auto& list : p.notes) for (const auto& n : list) end = std::max(end, n.t + n.d);
    return roundUpToBar(end - .5, barTicks());
}
double Project::songLen() const {
    double end = 0;
    for (const auto& c : clips) end = std::max(end, c.t + c.d);
    return roundUpToBar(end, barTicks());
}

ParamAddr Project::resolve(std::string_view path) const {
    ParamAddr r;
    auto found = [&](ParamAddr::Kind k, int a, int b, int c, const ParamDef& d) { r.kind = k; r.a = a; r.b = b; r.c = c; r.def = d; return r; };
    if (path == "tempo") return found(ParamAddr::Tempo, 0, 0, 0, range("tempo", "Tempo", 20, 300, 130, .01f, "BPM"));
    if (path == "swing") return found(ParamAddr::Swing, 0, 0, 0, range("swing", "Swing", 0, 1, 0, 0, "%"));
    if (path == "masterPitch") return found(ParamAddr::MasterPitch, 0, 0, 0, range("masterPitch", "Master-Tonhöhe", -1200, 1200, 0, 1, "ct"));
    if (path == "xfade") return found(ParamAddr::XFade, 0, 0, 0, range("xfade", "Crossfader", 0, 1, .5f));
    const auto a = split(path);
    if (a.size() < 3) return r;
    if (a[0] == "ch") {
        size_t ch = 0;
        while (ch < channels.size() && channels[ch].id != a[1]) ch++;
        if (ch == channels.size()) return r;
        if (a[2] == "p") {
            const auto* d = a.size() > 3 ? moduleDef(channels[ch]) : nullptr;
            const int i = d ? d->index(a[3]) : -1;
            return i < 0 ? r : found(ParamAddr::ChParam, (int)ch, 0, i, d->params[(size_t)i]);
        }
        if (a[2] == "on") return found(ParamAddr::ChOn, (int)ch, 0, 0, range("on", "Aktiv", 0, 1, 1, 0, "%"));
        const auto& defs = channelDefs();
        for (size_t i = 0; i < defs.size(); i++)
            if (defs[i].id == a[2]) return found(i == 0 ? ParamAddr::ChVol : i == 1 ? ParamAddr::ChPan : i == 2 ? ParamAddr::ChPitch : ParamAddr::ChOther, (int)ch, 0, (int)i, defs[i]);
        return r;
    }
    if (a[0] != "mx") return r;
    const int m = toIndex(a[1], inserts.size());
    if (m < 0) return r;
    if (a[2] == "send") {
        const int to = a.size() > 3 ? toIndex(a[3], inserts.size()) : -1;
        return to < 0 ? r : found(ParamAddr::Send, m, to, 0, range("send", "Send-Pegel", 0, 1, .8f));
    }
    if (a[2] == "fx") {
        if (a.size() < 5) return r;
        const auto& fx = inserts[(size_t)m].fx;
        for (size_t s = 0; s < fx.size(); s++) {
            if (fx[s].type.empty() || fx[s].id != a[3]) continue;
            if (a[4] == "~mix") return found(ParamAddr::FxMix, m, (int)s, 0, range("~mix", "Mix", 0, 1, 1, 0, "%"));
            if (a[4] == "~on") return found(ParamAddr::FxOn, m, (int)s, 0, range("~on", "An", 0, 1, 1, 0, "%"));
            const auto* d = moduleDef(fx[s]);
            const int i = d ? d->index(a[4]) : -1;
            return i < 0 ? r : found(ParamAddr::FxParam, m, (int)s, i, d->params[(size_t)i]);
        }
        return r;
    }
    if (a[2] == "on") return found(ParamAddr::InsOn, m, 0, 0, range("on", "Aktiv", 0, 1, 1, 0, "%"));
    static constexpr ParamAddr::Kind kinds[] { ParamAddr::InsVol, ParamAddr::InsPan, ParamAddr::InsWidth, ParamAddr::InsEqL, ParamAddr::InsEqM, ParamAddr::InsEqH };
    const auto& defs = insertDefs();
    for (size_t i = 0; i < defs.size(); i++) if (defs[i].id == a[2]) return found(kinds[i], m, 0, 0, defs[i]);
    return r;
}

SamplePtr Project::sample(std::string_view id) const {
    const auto i = samples.find(std::string(id));
    return i != samples.end() ? i->second : builtinSamples().get(id);
}

std::shared_ptr<const Project> Project::load(std::string_view text) {
    json j;
    try { j = json::parse(text); } catch (const json::exception&) { throw std::runtime_error("Die Datei ist kein Taktwerk-Projekt (ungültiges JSON)."); }
    if (!j.is_object() || str(j, "format") != "taktwerk" || !j.contains("channels") || !j["channels"].is_array()) throw std::runtime_error("Die Datei ist kein Taktwerk-Projekt.");
    auto P = std::make_shared<Project>();
    try {
        P->title = str(j, "title", "Unbenannt");
        P->tempo = num(j, "tempo", 130, 10, 999); P->swing = numf(j, "swing", 0, 0, 1); P->masterPitch = numf(j, "masterPitch", 0, -4800, 4800);
        P->xfade = numf(j, "xfade", .5, 0, 1);
        if (const auto& sig = arr(j, "sig"); sig.size() == 2 && sig[0].is_number() && sig[1].is_number()) {
            P->sigN = (int)clampv(sig[0].get<double>(), 1.0, 64.0); P->sigD = (int)clampv(sig[1].get<double>(), 1.0, 64.0);
        }
        readChannels(j, *P);
        readPatterns(j, *P);
        readAutos(j, *P);
        readClips(j, *P);
        limit(arr(j, "tracks").size(), kMaxTracks, "Spuren");
        for (const auto& t : arr(j, "tracks")) { object(t, "Eine Spur"); P->tracks.push_back({ flag(t, "mute"), flag(t, "solo"), str(t, "id"), str(t, "name", "Spur " + std::to_string(P->tracks.size() + 1)), str(t, "color"), numf(t, "h", 1, .3, 6) }); }
        ops::growTracks(*P, 24); P->author = str(j, "author"); P->notes = str(j, "notes");
        limit(arr(j, "markers").size(), kMaxTracks, "Marker"); for (const auto& m : arr(j, "markers")) { object(m, "Ein Marker"); P->markers.push_back({ num(m, "t", 0, 0, 1e7), str(m, "name") }); }
        readInserts(j, *P);
        const auto& loop = obj(j, "loop");
        P->loopA = 0; P->loopB = 1536;
        if (!loop.is_null()) { P->loopOn = flag(loop, "on"); P->loopA = num(loop, "a", 0, 0, 1e7); P->loopB = num(loop, "b", 1536, 0, 1e7); }
        readSongs(j, *P);
        readAudio(j, *P);
        for (auto& a : P->autos) a.addr = P->resolve(a.target);
    } catch (const json::exception& e) { broken(e.what()); }
    return P;
}

std::shared_ptr<const Project> Project::loadFile(const std::string& path, LoadReport* report) {
    if (report) report->lost.clear();
    if (isArchive(path)) return loadArchive(path, {}, report);
    std::ifstream f(std::filesystem::path(std::u8string(path.begin(), path.end())), std::ios::binary);
    if (!f) throw std::runtime_error("Datei kann nicht gelesen werden: " + path);
    const std::string text((std::istreambuf_iterator<char>(f)), {});
    return load(text);
}
} // namespace tk
