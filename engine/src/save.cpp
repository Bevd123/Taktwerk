// Project -> JSON, the counterpart of model.cpp.
#include "json.hpp"
#include "tk/dsp.h"
#include "tk/ops.h"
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
std::string wav64(const Sample& s) {
    static const char* A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"; const uint32_t ch = s.ch[1].empty() ? 1 : 2, n = (uint32_t)s.frames() * ch * 3; std::string b; b.reserve(44 + n); auto w = [&](uint32_t x, int k) { for (int i = 0; i < k; i++) b += (char)(x >> (8 * i)); }; b += "RIFF"; w(36 + n, 4); b += "WAVEfmt "; w(16, 4); w(1, 2); w(ch, 2); w((uint32_t)s.sampleRate, 4); w((uint32_t)s.sampleRate * ch * 3, 4); w(ch * 3, 2); w(24, 2); b += "data"; w(n, 4);
    for (int i = 0; i < s.frames(); i++) for (uint32_t c = 0; c < ch; c++) w((uint32_t)(int32_t)std::lround(clampv(s.ch[c][(size_t)i], -1.f, 1.f) * 8388607.0), 3);
    std::string o; o.reserve(b.size() * 4 / 3 + 4); for (size_t i = 0; i < b.size(); i += 3) { const uint32_t x = (uint32_t)(uint8_t)b[i] << 16 | (i + 1 < b.size() ? (uint32_t)(uint8_t)b[i + 1] << 8 : 0) | (i + 2 < b.size() ? (uint8_t)b[i + 2] : 0u); o += A[x >> 18]; o += A[x >> 12 & 63]; o += i + 1 < b.size() ? A[x >> 6 & 63] : '='; o += i + 2 < b.size() ? A[x & 63] : '='; } return o;
}
}
std::string Project::save() const {
    const auto& D = Defs::get(); json j; j["format"] = "taktwerk"; j["version"] = 1; j["title"] = title; j["author"] = author; j["notes"] = notes; j["tempo"] = num(tempo); j["swing"] = num(swing); j["masterPitch"] = num(masterPitch); j["sig"] = { sigN, sigD }; if (xfade != .5f) j["xfade"] = num(xfade); j["loop"] = { { "on", loopOn }, { "a", num(loopA) }, { "b", num(loopB) } };
    for (const char* k : { "channels", "patterns", "tracks", "clips", "autos", "markers", "inserts" }) j[k] = json::array(); j["samples"] = json::object();
    for (auto& c : channels) j["channels"].push_back({ { "id", c.id }, { "name", c.name }, { "type", c.type }, { "color", c.color }, { "vol", num(c.vol) }, { "pan", num(c.pan) }, { "pitch", num(c.pitch) }, { "mute", c.mute }, { "solo", c.solo }, { "insert", c.insert }, { "cut", c.cut }, { "arpMode", c.arpMode }, { "arpRate", c.arpRate }, { "arpOct", c.arpOct }, { "arpGate", num(c.arpGate) }, { "echoN", c.echoN }, { "echoTime", num(c.echoTime) }, { "echoFb", num(c.echoFb) }, { "echoPitch", c.echoPitch }, { "params", params(c.params, def(D.instruments, c.type)) }, { "data", parsed(c.data) } });
    for (auto& p : patterns) { json n = json::object(); for (size_t c = 0; c < p.notes.size() && c < channels.size(); c++) if (!p.notes[c].empty()) { auto& l = n[channels[c].id] = json::array(); for (auto& x : p.notes[c]) { json q { { "id", "n" + std::to_string(x.uid) }, { "t", num(x.t) }, { "d", num(x.d) }, { "k", num(x.key) }, { "v", num(x.vel) }, { "p", num(x.pan) } }; if (x.fine != 0) q["fine"] = num(x.fine); if (x.slide) q["slide"] = true; if (x.mute) q["mute"] = true; if (x.step) q["step"] = true; l.push_back(std::move(q)); } } j["patterns"].push_back({ { "id", p.id }, { "name", p.name }, { "color", p.color }, { "len", num(p.len) }, { "notes", std::move(n) } }); }
    for (auto& t : tracks) j["tracks"].push_back({ { "id", t.id }, { "name", t.name }, { "color", t.color }, { "mute", t.mute }, { "solo", t.solo }, { "h", num(t.height) } });
    for (auto& a : autos) { json q = json::array(); for (auto& x : a.pts) { json y { { "t", num(x.t) }, { "v", num(x.v) }, { "c", num(x.c) } }; if (x.hold) y["hold"] = true; if (x.smooth) y["smooth"] = true; q.push_back(std::move(y)); } j["autos"].push_back({ { "id", a.id }, { "name", a.name }, { "color", a.color }, { "target", a.target }, { "len", num(a.len) }, { "points", std::move(q) } }); }
    for (auto& c : clips) { const bool pat = c.type == PClip::Pattern, au = c.type == PClip::Audio; if (!au && (c.ref < 0 || c.ref >= (int)(pat ? patterns.size() : autos.size()))) continue; json q { { "id", "k" + std::to_string(c.uid) }, { "track", c.track }, { "type", pat ? "pattern" : au ? "audio" : "auto" }, { "ref", au ? c.sample : pat ? patterns[(size_t)c.ref].id : autos[(size_t)c.ref].id }, { "t", num(c.t) }, { "d", num(c.d) }, { "off", num(c.off) } }; if (c.mute) q["mute"] = true; if (!c.color.empty()) q["color"] = c.color;
        if (au) { q["gain"] = num(c.gain); q["pitch"] = num(c.pitch); q["rate"] = num(c.rate); q["fadeIn"] = num(c.fadeIn); q["fadeOut"] = num(c.fadeOut); if (c.fadeShape) q["fadeShape"] = c.fadeShape; q["stretch"] = c.stretch; q["reverse"] = c.reverse; q["insert"] = c.insert; } j["clips"].push_back(std::move(q)); }
    for (auto& m : markers) j["markers"].push_back({ { "t", num(m.t) }, { "name", m.name } });
    for (auto& m : inserts) { json fx = json::array(), se = json::object(); for (auto& f : m.fx) if (f.type.empty()) fx.push_back(nullptr); else fx.push_back({ { "id", f.id }, { "type", f.type }, { "on", f.on }, { "mix", num(f.mix) }, { "params", params(f.params, def(D.effects, f.type)) }, { "data", parsed(f.data) } }); for (auto& [k, v] : m.sends) se[std::to_string(k)] = num(v); j["inserts"].push_back({ { "name", m.name }, { "color", m.color }, { "vol", num(m.vol) }, { "pan", num(m.pan) }, { "width", num(m.width) }, { "eqL", num(m.eqL) }, { "eqM", num(m.eqM) }, { "eqH", num(m.eqH) }, { "mute", m.mute }, { "solo", m.solo }, { "fx", std::move(fx) }, { "sends", std::move(se) } }); if (m.xside) j["inserts"].back()["xside"] = m.xside; }
    if (!samples.empty()) { j["audio"] = json::object(); for (auto& [id, s] : samples) { j["samples"][id] = { { "name", s->name }, { "dur", s->seconds() }, { "sr", s->sampleRate }, { "ch", s->ch[1].empty() ? 1 : 2 } }; j["audio"][id] = wav64(*s); } }
    return j.dump(-1, ' ', false, json::error_handler_t::replace);
}
void Project::saveFile(const std::string& f) const {
    const std::filesystem::path to(std::u8string(f.begin(), f.end())), tmp = to.string() + ".tmp"; { std::ofstream o(tmp, std::ios::binary); const auto s = save(); o.write(s.data(), (std::streamsize)s.size()); if (!o.flush()) throw std::runtime_error("Kann nicht speichern: " + f); } std::filesystem::rename(tmp, to);
}
std::shared_ptr<const Project> Project::empty() { auto p = std::make_shared<Project>(); p->title = "Unbenannt"; for (int i = 0; i < 17; i++) ops::addInsert(*p); ops::addPattern(*p, "Pattern 1"); ops::growTracks(*p, 32); return p; }
} // namespace tk
