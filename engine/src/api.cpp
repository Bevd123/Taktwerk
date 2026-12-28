#include "tk/api.h"
#include "tk/dsp.h"
#include "tk/engine.h"
#include "json.hpp"
#include <filesystem>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <sstream>
#include <stdexcept>
namespace tk {
static std::filesystem::path utf8Path(const std::string& s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); }
using nlohmann::json;
float ParamDef::norm(float x) const {
    if (!options.empty()) return options.size() < 2 ? 0 : clampv(x / (float)(options.size() - 1), 0.f, 1.f);
    x = clampv(x, min, max); if (curve == Exp) return std::log(x / min) / std::log(max / min); const float n = (x - min) / (max - min); return curve == Pow ? std::cbrt(n) : n;
}
float ParamDef::denorm(float n) const {
    n = clampv(n, 0.f, 1.f); if (!options.empty()) return std::round(n * (float)(options.size() - 1));
    float x = curve == Exp ? min * std::pow(max / min, n) : min + (curve == Pow ? n * n * n : n) * (max - min); if (step > 0) x = std::round(x / step) * step; return clampv(x, min, max);
}
int ModuleDef::index(std::string_view q) const { for (size_t i = 0; i < params.size(); i++) if (params[i].id == q) return (int)i; return -1; }
std::vector<float> ModuleDef::defaults() const { std::vector<float> o; for (auto& q : params) o.push_back(q.def); return o; }
static std::string& dir() { static std::string d = [] { const char* e = std::getenv("TK_ASSETS"); return std::string(e ? e : TK_ASSETS_DIR); }(); return d; }
std::string assetsDir() { return dir(); } void setAssetsDir(std::string d) { dir() = std::move(d); }
static json readJson(const std::string& f) { std::ifstream s(utf8Path(f), std::ios::binary); if (!s) throw std::runtime_error("Datei fehlt: " + f); return json::parse(s); }
const Defs& Defs::get() {
    static const Defs defs = [] { Defs o; const json j = readJson(assetsDir() + "/defs.json"); auto load = [&](const char* k, auto& into) { for (auto& m : j.at(k)) {
        ModuleDef d; d.id = m.at("id"); d.name = m.at("name"); d.cat = m.value("cat", ""); d.data = m.value("data", json::object()).dump();
        for (auto& q : m.at("params")) { ParamDef r; r.id = q.at("id"); r.name = q.value("name", r.id); r.min = q.at("min"); r.max = q.at("max"); r.def = q.at("def"); r.step = q.value("step", 0.f); r.unit = q.value("unit", ""); const auto c = q.value("curve", ""); r.curve = c == "exp" ? ParamDef::Exp : c == "pow" ? ParamDef::Pow : ParamDef::Lin; if (q.contains("options")) r.options = q.at("options").get<std::vector<std::string>>(); d.params.push_back(std::move(r)); }
        for (auto& q : m.at("presets")) { Preset r; r.name = q.at("name"); r.cat = q.value("cat", ""); for (auto& [id, val] : q.at("params").items()) if (const int i = d.index(id); i >= 0 && val.is_number()) r.params.emplace_back(i, val.template get<float>()); if (q.contains("data") && !q.at("data").is_null()) r.data = q.at("data").dump(); d.presets.push_back(std::move(r)); }
        into.emplace(d.id, std::move(d)); } }; load("instruments", o.instruments); load("effects", o.effects); return o; }();
    return defs;
}
Audio readWav(const std::string& path) {
    std::ifstream f(utf8Path(path), std::ios::binary); if (!f) throw std::runtime_error("Datei fehlt: " + path); std::string b((std::istreambuf_iterator<char>(f)), {}); auto u = [&](size_t o, int n) { uint32_t x = 0; for (int i = 0; i < n; i++) x |= (uint32_t)(uint8_t)b[o + (size_t)i] << (8 * i); return x; };
    if (b.size() < 44 || b.compare(0, 4, "RIFF") || b.compare(8, 4, "WAVE")) throw std::runtime_error("Keine WAV-Datei: " + path); Audio a; int ch = 0, bits = 0, fmt = 0;
    for (size_t o = 12; o + 8 <= b.size();) { const size_t n = u(o + 4, 4), d = o + 8; if (!b.compare(o, 4, "fmt ") && d + 16 <= b.size()) { fmt = (int)u(d, 2); ch = (int)u(d + 2, 2); a.sampleRate = u(d + 4, 4); bits = (int)u(d + 14, 2); if (fmt == 0xFFFE && n >= 26 && d + 26 <= b.size()) fmt = (int)u(d + 24, 2); }
        else if (!b.compare(o, 4, "data")) { const int by = bits / 8; if (ch < 1 || ch > 64 || !(bits == 8 || bits == 16 || bits == 24 || bits == 32) || !(fmt == 1 || (fmt == 3 && bits == 32)) || a.sampleRate < 1000 || a.sampleRate > 768000) throw std::runtime_error("Dieses WAV-Format wird nicht unterstützt: " + path); const size_t fr = std::min(n, b.size() - d) / (size_t)(by * ch); a.l.resize(fr); a.r.resize(fr);
            for (size_t i = 0; i < fr; i++) for (int c = 0; c < std::min(ch, 2); c++) { const size_t q = d + (i * (size_t)ch + (size_t)c) * (size_t)by; float x; if (fmt == 3) { const uint32_t w = u(q, 4); std::memcpy(&x, &w, 4); } else if (by == 1) x = ((float)u(q, 1) - 128) / 128; else x = (float)((int32_t)(u(q, by) << (32 - 8 * by)) / 2147483648.0); (c ? a.r : a.l)[i] = x; } if (ch == 1) a.r = a.l; }
        o = d + n + (n & 1); }
    return a;
}
void writeWav(const std::string& path, const Audio& a, int bits) {
    const int by = bits / 8; const uint32_t n = (uint32_t)(a.l.size() * 2 * (size_t)by); std::string b; b.reserve(44 + n); auto w = [&](uint32_t x, int k) { for (int i = 0; i < k; i++) b.push_back((char)(x >> (8 * i))); }; b += "RIFF"; w(36 + n, 4); b += "WAVEfmt "; w(16, 4); w(bits == 32 ? 3 : 1, 2); w(2, 2); w((uint32_t)a.sampleRate, 4); w((uint32_t)a.sampleRate * 2 * (uint32_t)by, 4); w((uint32_t)(2 * by), 2); w((uint32_t)bits, 2); b += "data"; w(n, 4);
    for (size_t i = 0; i < a.l.size(); i++) for (float x : { a.l[i], a.r[i] }) if (bits == 32) { uint32_t q; std::memcpy(&q, &x, 4); w(q, 4); } else w((uint32_t)(int32_t)std::lround(clampv(x, -1.f, 1.f) * (bits == 16 ? 32767.0 : 8388607.0)), by);
    std::ofstream f(utf8Path(path), std::ios::binary); f.write(b.data(), (std::streamsize)b.size()); if (!f) throw std::runtime_error("Kann nicht schreiben: " + path);
}
namespace { struct Builtin : SampleBank { std::unordered_map<std::string, SamplePtr> m; Builtin() { const auto d = assetsDir() + "/samples/"; for (auto& e : readJson(d + "index.json")) { auto a = readWav(d + e.at("file").get<std::string>()); auto s = std::make_shared<Sample>(); s->id = e.at("id"); s->name = e.at("name"); s->cat = e.at("cat"); s->bpm = e.at("bpm"); s->bars = e.at("bars"); s->sampleRate = a.sampleRate; const bool mono = a.l == a.r; s->ch[0] = std::move(a.l); if (!mono) s->ch[1] = std::move(a.r); m[s->id] = s; } }
    SamplePtr get(std::string_view id) const override { auto i = m.find(std::string(id)); return i == m.end() ? nullptr : i->second; } }; }
const SampleBank& builtinSamples() { static const Builtin b; return b; }
} // namespace tk
