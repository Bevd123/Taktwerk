#include "tk/stems.h"
#include "json.hpp"
#include <cctype>
#include <filesystem>
#include <fstream>
#include <set>
#include <stdexcept>
namespace tk {
namespace {
struct Box { std::string type; size_t a = 0, b = 0; explicit operator bool() const { return b > 0; } };
struct Reader {
    const std::vector<uint8_t>& d;
    uint8_t u8(size_t o) const { if (o >= d.size()) throw std::runtime_error("Die Stem-Datei ist unvollständig."); return d[o]; }
    uint32_t u32(size_t o) const { return (uint32_t)u8(o) << 24 | (uint32_t)u8(o + 1) << 16 | (uint32_t)u8(o + 2) << 8 | u8(o + 3); }
    uint64_t u64(size_t o) const { return (uint64_t)u32(o) << 32 | u32(o + 4); }
    std::string str(size_t o, size_t n) const { std::string s; for (size_t i = 0; i < n; i++) s += (char)u8(o + i); return s; }
    std::vector<Box> boxes(size_t a, size_t b) const {
        std::vector<Box> out; while (a + 8 <= b) { uint64_t n = u32(a); size_t h = 8; const auto t = str(a + 4, 4); if (n == 1) { if (a + 16 > b) break; n = u64(a + 8); h = 16; } else if (n == 0) n = b - a; if (n < h || n > b - a) break; out.push_back({ t, a + h, a + (size_t)n }); a += (size_t)n; } return out;
    }
    Box child(Box x, std::initializer_list<const char*> path) const { for (auto* t : path) { if (!x) return {}; Box f; for (auto& c : boxes(x.a, x.b)) if (c.type == t) { f = c; break; } x = f; } return x; }
};
struct Asc { int type = 0, rate = 0, ch = 0; };
/** AudioSpecificConfig out of an esds box */
Asc findAsc(const Reader& r, size_t o, size_t b) {
    while (o + 2 < b) { const int tag = r.u8(o++); size_t n = 0; for (int k = 0; k < 4 && o < b; k++) { const auto c = r.u8(o++); n = n << 7 | (c & 127u); if (!(c & 128)) break; }
        if (tag == 3) { const int f = r.u8(o + 2); const size_t start = o; o += 3 + (f & 128 ? 2 : 0) + (f & 64 ? 1 + r.u8(start + 3) : 0) + (f & 32 ? 2 : 0); } else if (tag == 4) o += 13; else if (tag == 5) { const int x = r.u8(o), y = r.u8(o + 1); return { x >> 3, (x & 7) << 1 | y >> 7, y >> 3 & 15 }; } else o += n; }
    return {};
}
bool readTrack(const Reader& r, Box trak, Mp4Track& t) {
    const Box mdia = r.child(trak, { "mdia" }), hd = r.child(mdia, { "hdlr" }), mh = r.child(mdia, { "mdhd" }), st = r.child(mdia, { "minf", "stbl" }); if (!hd || !mh || !st || r.str(hd.a + 8, 4) != "soun") return false;
    const double scale = std::max(1u, r.u32(mh.a + (r.u8(mh.a) ? 20 : 12))); const Box sd = r.child(st, { "stsd" }), sz = r.child(st, { "stsz" }), sc = r.child(st, { "stsc" }), c32 = r.child(st, { "stco" }), c64 = r.child(st, { "co64" }), co = c32 ? c32 : c64; if (!sd || !sz || !sc || !co) return false;
    const auto entries = r.boxes(sd.a + 8, sd.b); if (entries.empty()) return false; const Box e = entries[0]; t.codec = e.type;
    if (const Box el = r.child(trak, { "edts", "elst" })) { const bool w = r.u8(el.a) == 1; const uint32_t n = r.u32(el.a + 4); for (uint32_t i = 0; i < n && i < 64; i++) { const size_t o = el.a + 8 + i * (w ? 20 : 12); const int64_t m = w ? (int64_t)r.u64(o + 8) : (int32_t)r.u32(o + 4); if (m >= 0) { t.skip = (double)m / scale; break; } } }
    Asc c; if (e.type == "mp4a") for (size_t o = e.a; o + 8 < e.b; o++) if (r.u32(o) == 0x65736473) { c = findAsc(r, o + 8, e.b); break; }
    if (c.type < 1 || c.type > 4 || c.rate > 12) return true;                                    // codec not supported: adts stays empty
    const uint32_t n = r.u32(sz.a + 8), fixed = r.u32(sz.a + 4), nc = r.u32(co.a + 4), ns = r.u32(sc.a + 4); if (n > r.d.size() || nc > r.d.size() || !ns) throw std::runtime_error("Die Stem-Datei ist beschädigt."); uint32_t s = 0, run = 0;
    for (uint32_t k = 0; k < nc && s < n; k++) { while (run + 1 < ns && r.u32(sc.a + 8 + (run + 1) * 12) <= k + 1) run++; uint64_t o = c32 ? r.u32(co.a + 8 + k * 4) : r.u64(co.a + 8 + k * 8);
        for (uint32_t q = r.u32(sc.a + 12 + run * 12); q-- && s < n; s++) { const uint32_t z = fixed ? fixed : r.u32(sz.a + 12 + s * 4), L = z + 7; if (L > 8191 || o > r.d.size() || z > r.d.size() - o) throw std::runtime_error("Die Stem-Datei ist unvollständig.");
            const uint8_t h[7] = { 0xff, 0xf1, (uint8_t)((c.type - 1) << 6 | c.rate << 2 | c.ch >> 2), (uint8_t)((c.ch & 3) << 6 | L >> 11), (uint8_t)(L >> 3), (uint8_t)((L & 7) << 5 | 31), 0xfc }; t.adts.insert(t.adts.end(), h, h + 7); t.adts.insert(t.adts.end(), r.d.begin() + (std::ptrdiff_t)o, r.d.begin() + (std::ptrdiff_t)(o + z)); o += z; } }
    return true;
}
bool sep(char c) { return std::strchr(" \t-_.()[]", c) != nullptr; }
std::string stem(const std::string& p) { return std::filesystem::path(std::u8string(p.begin(), p.end())).stem().string(); }
}
Mp4Stems demuxStems(const std::vector<uint8_t>& f) {
    const Reader r { f }; Box moov; for (auto& b : r.boxes(0, f.size())) if (b.type == "moov") moov = b; if (!moov) throw std::runtime_error("Das ist keine lesbare MP4-Datei."); Mp4Stems o;
    for (auto& b : r.boxes(moov.a, moov.b)) if (b.type == "trak") { Mp4Track t; if (readTrack(r, b, t)) o.tracks.push_back(std::move(t)); }
    if (const Box s = r.child(moov, { "udta", "stem" })) { auto t = r.str(s.a, s.b - s.a); t.erase(t.find_last_not_of('\0') + 1); const auto j = nlohmann::json::parse(t, nullptr, false); if (j.is_object() && j.contains("stems") && j["stems"].is_array()) for (auto& q : j["stems"]) if (q.is_object()) { auto get = [&](const char* k) { return q.contains(k) && q[k].is_string() ? q[k].get<std::string>() : std::string(); }; o.names.emplace_back(get("name"), get("color")); } }
    return o;
}
bool isStemFile(std::string_view n) { std::string s(n); for (auto& c : s) c = (char)std::tolower((unsigned char)c); return s.ends_with(".stem.mp4") || s.ends_with(".stem.m4a"); }
std::vector<std::string> partNames(const std::vector<std::string>& files) {
    std::vector<std::string> n; for (auto& f : files) n.push_back(stem(f)); if (n.size() < 2) return n;
    // cut the common beginning and end at word borders
    auto common = [&](const std::vector<std::string>& l, bool rev) { auto at = [&](const std::string& s, size_t i) { return s[rev ? s.size() - 1 - i : i]; }; size_t k = 0; for (;; k++) { bool same = true; for (auto& s : l) if (k + 1 >= s.size() || at(s, k) != at(l[0], k)) same = false; if (!same) break; } while (k > 0 && !sep(at(l[0], k - 1))) k--; return k; };
    const size_t a = common(n, false); auto m = n; for (auto& s : m) s = s.substr(a); const size_t b = common(m, true);
    for (size_t i = 0; i < m.size(); i++) { auto s = m[i].substr(0, m[i].size() - b); while (!s.empty() && sep(s.front())) s.erase(0, 1); while (!s.empty() && sep(s.back())) s.pop_back(); if (s.empty()) s = n[i]; s[0] = (char)std::toupper((unsigned char)s[0]); m[i] = s; }
    return m;
}
std::vector<StemPart> readStems(const std::vector<std::string>& paths, const AacDecoder& aac, const FileDecoder& file) {
    std::vector<StemPart> out;
    if (paths.size() == 1) {
        if (!isStemFile(paths[0])) throw std::runtime_error("Bitte eine .stem.mp4-Datei oder mehrere Audiodateien auf einmal wählen."); std::ifstream f(std::filesystem::path(std::u8string(paths[0].begin(), paths[0].end())), std::ios::binary); if (!f) throw std::runtime_error("Datei fehlt: " + paths[0]); const std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), {});
        const auto m = demuxStems(d); if (m.tracks.size() < 3) throw std::runtime_error("Die Datei enthält keine einzelnen Stems."); if (!aac) throw std::runtime_error("Auf diesem System fehlt ein AAC-Decoder für .stem.mp4. Bitte einzelne WAV-Dateien verwenden.");
        for (size_t i = 1; i < m.tracks.size(); i++) { auto& t = m.tracks[i]; if (t.adts.empty()) throw std::runtime_error("Dieses Stem-Format (" + t.codec + ") wird nicht unterstützt. Bitte als AAC oder als WAV-Dateien exportieren."); StemPart p; if (i - 1 < m.names.size()) { p.name = m.names[i - 1].first; p.colour = m.names[i - 1].second; } if (p.name.empty()) p.name = "Stem " + std::to_string(i); p.audio = aac(t.adts); const auto k = (std::ptrdiff_t)std::min<size_t>((size_t)std::llround(t.skip * p.audio.sampleRate), p.audio.l.size()); p.audio.l.erase(p.audio.l.begin(), p.audio.l.begin() + k); p.audio.r.erase(p.audio.r.begin(), p.audio.r.begin() + k); out.push_back(std::move(p)); }
        return out;
    }
    if (paths.empty()) throw std::runtime_error("Keine Datei gewählt."); const auto names = partNames(paths); for (size_t i = 0; i < paths.size(); i++) out.push_back({ names[i], "", file ? file(paths[i]) : readWav(paths[i]) }); return out;
}
ProjectPtr addStems(const Project& src, std::vector<StemPart> parts, double tick, double tempo) {
    auto p = std::make_shared<Project>(src); if (parts.empty()) return p; if (tempo >= 20 && tempo <= 300) p->tempo = tempo; const int n = (int)parts.size(); tick = std::max(0.0, tick); std::vector<double> len; double end = tick; for (auto& q : parts) { len.push_back(std::max(1.0, std::round((double)q.audio.l.size() / q.audio.sampleRate * p->tempo / 60 * kPPQ))); end = std::max(end, tick + len.back()); }
    int tr = 0; for (;; tr++) { bool free = true; for (auto& c : p->clips) if (c.track >= tr && c.track < tr + n && c.t < end && c.t + c.d > tick) free = false; if (free) break; } while ((int)p->tracks.size() < tr + n) p->tracks.push_back({ false, false });
    std::set<int> busy { 0 }; for (auto& c : p->channels) busy.insert(c.insert); for (auto& c : p->clips) if (c.type == PClip::Audio) busy.insert(c.insert); for (size_t i = 0; i < p->inserts.size(); i++) { for (auto& [k, v] : p->inserts[i].sends) busy.insert(k); for (auto& f : p->inserts[i].fx) if (!f.type.empty()) busy.insert((int)i); }
    int ins = 0, id = 1; for (int i = 0; i < n; i++) { auto& q = parts[(size_t)i]; do ins++; while (busy.count(ins)); while ((int)p->inserts.size() <= ins) { PInsert x {}; x.name = "Insert " + std::to_string(p->inserts.size()); x.vol = .8f; x.width = 1; x.fx.resize(8); x.sends[0] = .8f; p->inserts.push_back(std::move(x)); } p->inserts[(size_t)ins].name = q.name;
        auto s = std::make_shared<Sample>(); do s->id = "stem" + std::to_string(id++); while (p->samples.count(s->id)); s->name = q.name; s->sampleRate = q.audio.sampleRate; const bool mono = q.audio.l == q.audio.r; s->ch[0] = std::move(q.audio.l); if (!mono) s->ch[1] = std::move(q.audio.r); p->samples[s->id] = s;
        PClip c {}; c.type = PClip::Audio; c.track = tr + i; c.ref = -1; c.sample = s->id; c.t = tick; c.d = len[(size_t)i]; c.gain = 1; c.rate = 1; c.insert = ins; p->clips.push_back(std::move(c)); }
    return p;
}
} // namespace tk
