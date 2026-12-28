// Project -> JSON, the counterpart of model.cpp.
#include "json.hpp"
#include "tk/archive.h"
#include "tk/dsp.h"
#include "safefile.h"
#include "tk/ops.h"
#include <bit>
#include <filesystem>
#include <fstream>
#include <stdexcept>
namespace tk {
using nlohmann::json;
namespace {
json num(double v) { if (v == std::floor(v) && std::abs(v) < 1e15) return (int64_t)v; return v; }
json num(float v) { if (v == std::floor(v) && std::abs(v) < 1e6f) return (int64_t)v; char b[32]; std::snprintf(b, sizeof b, "%.9g", (double)v); return std::stod(b); }   // round trips exactly, keeps the file short
json parsed(const std::string& s) { auto j = json::parse(s, nullptr, false); return j.is_discarded() ? json::object() : j; }
json params(const std::vector<float>& v, const ModuleDef* d) { json o = json::object(); if (d) for (size_t i = 0; i < v.size() && i < d->params.size(); i++) o[d->params[i].id] = num(v[i]); return o; }
const ModuleDef* def(const std::unordered_map<std::string, ModuleDef>& m, const std::string& t) { auto i = m.find(t); return i == m.end() ? nullptr : &i->second; }
json points(const std::vector<PAutoPoint>& pts) {
    json q = json::array();
    for (auto& x : pts) { json y { { "t", num(x.t) }, { "v", num(x.v) }, { "c", num(x.c) } }; if (x.hold) y["hold"] = true; if (x.smooth) y["smooth"] = true; q.push_back(std::move(y)); }
    return q;
}
std::string wav64(const Sample& s) {
    static const char* A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    // 24 bit, read back as value / 2^23; audio that goes over full scale keeps its peaks as float WAV
    bool over = false; for (const auto& c : s.ch) for (const float x : c) over |= x > 1.f || x < -1.f;
    const uint32_t ch = s.ch[1].empty() ? 1 : 2, by = over ? 4 : 3, n = (uint32_t)s.frames() * ch * by; std::string b; b.reserve(44 + n);
    auto w = [&](uint32_t x, int k) { for (int i = 0; i < k; i++) b += (char)(x >> (8 * i)); };
    b += "RIFF"; w(36 + n, 4); b += "WAVEfmt "; w(16, 4); w(over ? 3 : 1, 2); w(ch, 2); w((uint32_t)s.sampleRate, 4); w((uint32_t)s.sampleRate * ch * by, 4); w(ch * by, 2); w(by * 8, 2); b += "data"; w(n, 4);
    for (int i = 0; i < s.frames(); i++) for (uint32_t c = 0; c < ch; c++) {
        const float x = std::isfinite(s.ch[c][(size_t)i]) ? s.ch[c][(size_t)i] : 0.f;
        if (over) w(std::bit_cast<uint32_t>(x), 4); else w((uint32_t)(int32_t)clampv(std::lround((double)x * 8388608.0), -8388608L, 8388607L), 3);
    }
    std::string o; o.reserve(b.size() * 4 / 3 + 4); for (size_t i = 0; i < b.size(); i += 3) { const uint32_t x = (uint32_t)(uint8_t)b[i] << 16 | (i + 1 < b.size() ? (uint32_t)(uint8_t)b[i + 1] << 8 : 0) | (i + 2 < b.size() ? (uint8_t)b[i + 2] : 0u); o += A[x >> 18]; o += A[x >> 12 & 63]; o += i + 1 < b.size() ? A[x >> 6 & 63] : '='; o += i + 2 < b.size() ? A[x & 63] : '='; } return o;
}
}
std::string Project::save(bool audio) const {
    const auto& D = Defs::get(); json j; j["format"] = "taktwerk"; j["version"] = 1; j["title"] = title; j["author"] = author; j["notes"] = notes; j["tempo"] = num(tempo); j["swing"] = num(swing); j["masterPitch"] = num(masterPitch); j["sig"] = { sigN, sigD }; if (xfade != .5f) j["xfade"] = num(xfade); j["loop"] = { { "on", loopOn }, { "a", num(loopA) }, { "b", num(loopB) } };
    for (const char* k : { "channels", "patterns", "tracks", "clips", "autos", "markers", "inserts" }) j[k] = json::array(); j["samples"] = json::object();
    for (auto& c : channels) j["channels"].push_back({ { "id", c.id }, { "name", c.name }, { "type", c.type }, { "color", c.color }, { "vol", num(c.vol) }, { "pan", num(c.pan) }, { "pitch", num(c.pitch) }, { "mute", c.mute }, { "solo", c.solo }, { "insert", c.insert }, { "cut", c.cut }, { "arpMode", c.arpMode }, { "arpRate", c.arpRate }, { "arpOct", c.arpOct }, { "arpGate", num(c.arpGate) }, { "echoN", c.echoN }, { "echoTime", num(c.echoTime) }, { "echoFb", num(c.echoFb) }, { "echoPitch", c.echoPitch }, { "params", params(c.params, def(D.instruments, c.type)) }, { "data", parsed(c.data) } });
    for (auto& p : patterns) { json n = json::object(); for (size_t c = 0; c < p.notes.size() && c < channels.size(); c++) if (!p.notes[c].empty()) { auto& l = n[channels[c].id] = json::array(); for (auto& x : p.notes[c]) { json q { { "id", "n" + std::to_string(x.uid) }, { "t", num(x.t) }, { "d", num(x.d) }, { "k", num(x.key) }, { "v", num(x.vel) }, { "p", num(x.pan) } }; if (x.fine != 0) q["fine"] = num(x.fine); if (x.slide) q["slide"] = true; if (x.mute) q["mute"] = true; if (x.step) q["step"] = true; l.push_back(std::move(q)); } } j["patterns"].push_back({ { "id", p.id }, { "name", p.name }, { "color", p.color }, { "len", num(p.len) }, { "notes", std::move(n) } }); }
    for (auto& t : tracks) j["tracks"].push_back({ { "id", t.id }, { "name", t.name }, { "color", t.color }, { "mute", t.mute }, { "solo", t.solo }, { "h", num(t.height) } });
    for (auto& a : autos) j["autos"].push_back({ { "id", a.id }, { "name", a.name }, { "color", a.color }, { "target", a.target }, { "len", num(a.len) }, { "points", points(a.pts) } });
    for (auto& c : clips) { const bool pat = c.type == PClip::Pattern, au = c.type == PClip::Audio; if (!au && (c.ref < 0 || c.ref >= (int)(pat ? patterns.size() : autos.size()))) continue; json q { { "id", "k" + std::to_string(c.uid) }, { "track", c.track }, { "type", pat ? "pattern" : au ? "audio" : "auto" }, { "ref", au ? c.sample : pat ? patterns[(size_t)c.ref].id : autos[(size_t)c.ref].id }, { "t", num(c.t) }, { "d", num(c.d) }, { "off", num(c.off) } }; if (c.mute) q["mute"] = true; if (!c.color.empty()) q["color"] = c.color;
        if (au) { q["gain"] = num(c.gain); q["pitch"] = num(c.pitch); q["rate"] = num(c.rate); q["fadeIn"] = num(c.fadeIn); q["fadeOut"] = num(c.fadeOut); if (c.fadeShape) q["fadeShape"] = c.fadeShape; q["stretch"] = c.stretch; q["reverse"] = c.reverse; q["insert"] = c.insert; }
        if (c.warp) q["warp"] = true; if (!c.keepPitch) q["keepPitch"] = false; if (!c.group.empty()) q["group"] = c.group;
        for (auto& e : c.env) { q["env"].push_back({ { "p", e.param }, { "points", points(e.pts) } }); }
        j["clips"].push_back(std::move(q)); }
    for (auto& m : markers) j["markers"].push_back({ { "t", num(m.t) }, { "name", m.name } });
    for (auto& m : inserts) { json fx = json::array(), se = json::object(); for (auto& f : m.fx) if (f.type.empty()) fx.push_back(nullptr); else fx.push_back({ { "id", f.id }, { "type", f.type }, { "on", f.on }, { "mix", num(f.mix) }, { "params", params(f.params, def(D.effects, f.type)) }, { "data", parsed(f.data) } }); for (auto& [k, v] : m.sends) se[std::to_string(k)] = num(v); j["inserts"].push_back({ { "name", m.name }, { "color", m.color }, { "vol", num(m.vol) }, { "pan", num(m.pan) }, { "width", num(m.width) }, { "eqL", num(m.eqL) }, { "eqM", num(m.eqM) }, { "eqH", num(m.eqH) }, { "mute", m.mute }, { "solo", m.solo }, { "fx", std::move(fx) }, { "sends", std::move(se) } }); if (m.xside) j["inserts"].back()["xside"] = m.xside; }
    if (!songs.empty()) { auto& all = j["songs"] = json::object(); for (auto& [id, s] : songs) { json marks = json::array(), parts = json::array(); for (auto& m : s.marks) marks.push_back({ num(m.sec), num(m.beat) }); for (auto& q : s.sections) parts.push_back({ { "beat", num(q.beat) }, { "name", q.name } });
        json& o = all[id] = { { "bpm", num(s.bpm) }, { "first", num(s.first) }, { "beatsPerBar", s.beatsPerBar }, { "root", s.root }, { "minor", s.minor } }; if (s.gridSure != 0) o["gridSure"] = num(s.gridSure); if (s.keySure != 0) o["keySure"] = num(s.keySure); if (!marks.empty()) o["marks"] = std::move(marks); if (!parts.empty()) o["sections"] = std::move(parts); } }
    for (auto& [id, s] : samples) { j["samples"][id] = { { "name", s->name }, { "dur", s->seconds() }, { "sr", s->sampleRate }, { "ch", s->ch[1].empty() ? 1 : 2 } }; if (s->bpm != 0) j["samples"][id]["bpm"] = num(s->bpm); if (s->bars != 0) j["samples"][id]["bars"] = num(s->bars); if (!s->cat.empty()) j["samples"][id]["cat"] = s->cat; if (audio) j["audio"][id] = wav64(*s); }
    return j.dump(-1, ' ', false, json::error_handler_t::replace);
}
void Project::saveFile(const std::string& f) const {
    if (f.size() > 9 && f.compare(f.size() - 9, 9, ".taktwerk") == 0) return saveArchive(*this, f);
    const auto s = save();
    SafeFile out(f);
    out.write(s.data(), s.size());
    out.commit();
}
std::shared_ptr<const Project> Project::empty() { auto p = std::make_shared<Project>(); p->title = "Unbenannt"; for (int i = 0; i < 17; i++) ops::addInsert(*p); ops::addPattern(*p, "Pattern 1"); ops::growTracks(*p, 32); return p; }
} // namespace tk
