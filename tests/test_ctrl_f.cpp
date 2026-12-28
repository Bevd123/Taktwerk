// Controller F: the project file must never lose work (round trips, failing writes, kills, damage, hostile input) and the separation must keep its promises.
#include "doctest.h"
#include "tk/archive.h"
#include "tk/ops.h"
#include "tk/sampletools.h"
#include "tk/separate.h"
#include "tk/stretch.h"
#include "json.hpp"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <set>
#include <thread>
#if defined(__linux__)
#include <csignal>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

using namespace tk;
namespace {
namespace fs = std::filesystem;
using json = nlohmann::json;
fs::path dir() { static const fs::path d = [] { const char* e = std::getenv("TKF_TMP"); fs::path p = e ? fs::path(e) : fs::temp_directory_path() / "tkctrlf"; fs::create_directories(p); return p; }(); return d; }
std::string file(const std::string& name) { const auto u = (dir() / fs::path(std::u8string(name.begin(), name.end()))).u8string(); return std::string(u.begin(), u.end()); }
std::string slurp(const std::string& f) { std::ifstream s(fs::path(std::u8string(f.begin(), f.end())), std::ios::binary); return { std::istreambuf_iterator<char>(s), {} }; }
void spit(const std::string& f, const std::string& b) { std::ofstream s(f, std::ios::binary | std::ios::trunc); s.write(b.data(), (std::streamsize)b.size()); }
int rounds(const char* env, int def) { const char* e = std::getenv(env); return e ? std::atoi(e) : def; }

struct Gen {
    std::mt19937 r; explicit Gen(uint32_t s) : r(s) {}
    int i(int lo, int hi) { return lo + (int)(r() % (uint32_t)(hi - lo + 1)); }
    float f(float lo, float hi) { return lo + (hi - lo) * (float)(r() % 1000003) / 1000003.f; }
    double d(double lo, double hi) { return lo + (hi - lo) * (double)r() / 4294967295.0; }
    bool b() { return r() & 1; }
    std::string s() { static const char* parts[] = { "a", "B", " ", "ü", "ß", "Ö", "€", "\"", "\\", "/", "\n", "{", "}", "日", "🎵", "'", "%s", "-" }; std::string o; for (int n = i(0, 8); n--;) o += parts[i(0, 17)]; return o; }
    std::vector<PAutoPoint> points(double len, double vlo = 0, double vhi = 1) {
        std::vector<PAutoPoint> p; double t = 0; for (int n = i(1, 6); n--;) { t += d(0, len / 4); p.push_back({ t, f((float)vlo, (float)vhi), f(-1, 1), b(), b() }); } return p;
    }
};

SamplePtr noise(const std::string& id, Gen& g, int frames, bool stereo) {
    auto s = std::make_shared<Sample>(); s->id = id; s->name = "N " + g.s(); s->sampleRate = g.b() ? 44100 : 48000;
    for (int c = 0; c < (stereo ? 2 : 1); c++) { s->ch[c].resize((size_t)frames); for (auto& x : s->ch[c]) x = (float)g.i(-30000, 30000) / 32768.f; }
    return s;
}

/** every field of the model, inside the ranges the loader accepts */
Project random(uint32_t seed) {
    Gen g(seed); const auto& D = Defs::get(); Project p;
    p.title = g.s(); p.author = g.s(); p.notes = g.s(); p.tempo = g.d(10, 999); p.swing = g.f(0, 1); p.masterPitch = g.f(-4800, 4800); p.xfade = g.f(0, 1); p.sigN = g.i(1, 64); p.sigD = g.i(1, 64);
    p.loopOn = g.b(); p.loopA = g.d(0, 1e6); p.loopB = g.d(0, 1e7);
    std::vector<std::string> inst, fxt; for (auto& [k, v] : D.instruments) inst.push_back(k); for (auto& [k, v] : D.effects) fxt.push_back(k); std::sort(inst.begin(), inst.end()); std::sort(fxt.begin(), fxt.end());
    auto params = [&](const ModuleDef& d) { auto v = d.defaults(); for (size_t k = 0; k < v.size(); k++) if (g.b()) v[k] = g.f(d.params[k].min, d.params[k].max); return v; };
    for (int k = 0, n = g.i(0, 5); k < n; k++) {
        const auto& d = D.instruments.at(inst[(size_t)g.i(0, (int)inst.size() - 1)]);
        PChannel c {}; c.id = "c" + std::to_string(k); c.name = g.s(); c.type = d.id; c.data = g.b() ? "{}" : R"({"sample":"bi/kick-house","x":[1.5,"ü"]})"; c.vol = g.f(0, 1); c.pan = g.f(-1, 1); c.pitch = g.f(-4800, 4800); c.mute = g.b(); c.solo = g.b(); c.insert = g.i(0, 1000); c.cut = g.i(0, 1000);
        c.arpMode = g.i(0, 5); c.arpRate = g.i(0, 5); c.arpOct = g.i(1, 4); c.arpGate = g.f(.01f, 1); c.echoN = g.i(0, 8); c.echoTime = g.f(1, 1e5f); c.echoFb = g.f(0, 1); c.echoPitch = g.i(-48, 48); c.params = params(d); c.color = g.s(); p.channels.push_back(c);
    }
    for (int k = 0, n = g.i(1, 4); k < n; k++) {
        PPattern q {}; q.id = "p" + std::to_string(k); q.name = g.s(); q.len = g.b() ? 384 * g.i(1, 4) : g.d(1, 5000); q.color = g.s(); q.notes.resize(p.channels.size());
        for (auto& l : q.notes) { double t = 0; for (int m = g.i(0, 6); m--;) { t += g.d(0, 100); PNote x {}; x.t = t; x.d = g.d(0, 400); x.key = g.f(-128, 256); x.vel = g.f(0, 1); x.pan = g.f(-1, 1); x.fine = g.b() ? 0 : g.f(-1200, 1200); x.slide = g.b(); x.mute = g.b(); x.step = g.b(); l.push_back(x); } }
        p.patterns.push_back(q);
    }
    for (int k = 0, n = g.i(17, 24); k < n; k++) {
        PInsert m {}; m.name = g.s(); m.vol = g.f(0, 1); m.pan = g.f(-1, 1); m.width = g.f(0, 2); m.eqL = g.f(-18, 18); m.eqM = g.f(-18, 18); m.eqH = g.f(-18, 18); m.mute = g.b(); m.solo = g.b(); m.color = g.s(); m.xside = g.i(0, 2); m.fx.resize(8);
        for (int s = 0; s < 8; s++) if (g.i(0, 7) == 0) { const auto& d = D.effects.at(fxt[(size_t)g.i(0, (int)fxt.size() - 1)]); auto& x = m.fx[(size_t)s]; x.id = "f" + std::to_string(k) + "_" + std::to_string(s); x.type = d.id; x.data = "{}"; x.on = g.b(); x.mix = g.f(0, 1); x.params = params(d); }
        for (int s = g.i(0, 2); s--;) m.sends[g.i(0, n - 1)] = g.f(0, 1);
        p.inserts.push_back(m);
    }
    for (int k = 0, n = g.i(0, 4); k < n; k++) {
        PAuto a {}; a.id = "a" + std::to_string(k); a.name = g.s(); a.color = g.s(); a.len = g.d(0, 1e5); a.pts = g.points(a.len);
        a.target = g.b() || p.channels.empty() ? (g.b() ? "tempo" : "mx/1/vol") : "ch/c0/vol"; p.autos.push_back(a);
    }
    for (int k = 0, n = g.i(0, 3); k < n; k++) p.samples["s" + std::to_string(k)] = noise("s" + std::to_string(k), g, g.i(1, 9000), g.b());
    for (int k = 0, n = g.i(0, 14); k < n; k++) {
        PClip c {}; c.type = (PClip::Type)g.i(0, 2); c.track = g.i(0, 100); c.t = g.d(0, 1e6); c.d = g.d(0, 1e5); c.off = g.d(-1e4, 1e4); c.mute = g.b(); c.color = g.b() ? "" : g.s(); c.gain = 1; c.rate = 1; c.ref = -1;
        if (c.type == PClip::Pattern) c.ref = g.i(0, (int)p.patterns.size() - 1);
        else if (c.type == PClip::Auto) { if (p.autos.empty()) continue; c.ref = g.i(0, (int)p.autos.size() - 1); }
        else {
            c.sample = p.samples.empty() || g.b() ? "bi/kick-house" : p.samples.begin()->first; c.gain = g.f(0, 100); c.pitch = g.f(-4800, 4800); c.rate = g.f(.01f, 100); c.fadeIn = g.d(0, 1e4); c.fadeOut = g.d(0, 1e4); c.fadeShape = g.i(0, 1); c.stretch = g.b(); c.reverse = g.b(); c.insert = g.i(0, 1000);
        }
        c.warp = c.type == PClip::Audio && g.b(); c.keepPitch = g.b(); c.group = g.b() ? "" : g.s();
        if (c.type == PClip::Audio) { for (const char* name : { "gain", "pan", "speed", "eqLow", "filter" }) if (g.i(0, 3) == 0) ops::setEnv(c, name, g.points(c.d)); if (g.i(0, 4) == 0) ops::setEnv(c, "tx:k1:out", g.points(c.d, -5, 500)); }
        p.clips.push_back(c);
    }
    ops::growTracks(p, g.i(24, 40)); for (auto& t : p.tracks) if (g.i(0, 3) == 0) { t.id = g.s(); t.name = g.s(); t.color = g.s(); t.mute = g.b(); t.solo = g.b(); t.height = g.f(.3f, 6); }
    for (int k = g.i(0, 3); k--;) p.markers.push_back({ g.d(0, 1e6), g.s() });
    for (auto& [id, s] : p.samples) if (g.b()) { PSong q; q.bpm = g.d(60, 200); q.first = g.d(0, 2); q.beatsPerBar = g.i(1, 12); q.root = g.i(-1, 11); q.minor = g.b(); if (g.b()) q.marks = { { .5, 0 }, { 1.0, 1 }, { 2.25, 4 } }; if (g.b()) q.sections = { { 0, g.s() }, { 16, "Drop" } }; ops::setSong(p, id, q); }
    for (auto& a : p.autos) a.addr = p.resolve(a.target);
    return p;
}

/** uids are new on every load and samples are other objects: compare the rest, then the audio by itself */
Project plain(Project p) { for (auto& c : p.clips) c.uid = 0; for (auto& q : p.patterns) for (auto& l : q.notes) for (auto& n : l) n.uid = 0; p.samples.clear(); return p; }
std::string differs(const Project& a, const Project& b) {
    const Project x = plain(a), y = plain(b); std::string o;
#define F(m) if (!(x.m == y.m)) o += " " #m;
    F(title) F(tempo) F(swing) F(masterPitch) F(xfade) F(sigN) F(sigD) F(channels) F(patterns) F(clips) F(autos) F(tracks) F(inserts) F(loopOn) F(loopA) F(loopB) F(author) F(notes) F(markers) F(songs)
#undef F
    return o;
}
/** largest sample difference; -1 if a sample or its description is missing */
double audioError(const Project& a, const Project& b, std::string* meta = nullptr) {
    double m = 0; if (a.samples.size() != b.samples.size()) return -1;
    for (auto& [id, s] : a.samples) {
        const auto i = b.samples.find(id); if (i == b.samples.end()) return -1; const Sample& t = *i->second;
        for (int c = 0; c < 2; c++) { if (s->ch[c].size() != t.ch[c].size()) return -1; for (size_t k = 0; k < s->ch[c].size(); k++) m = std::max(m, std::abs((double)s->ch[c][k] - t.ch[c][k])); }
        if (meta && (s->name != t.name || s->cat != t.cat || s->bpm != t.bpm || s->bars != t.bars || s->sampleRate != t.sampleRate)) *meta = "sample description";
    }
    return m;
}

Project small(int version, int frames = 60000) {
    Gen g(100 + (uint32_t)version); Project p = *Project::empty(); p.title = "v" + std::to_string(version); p.samples["s"] = noise("s", g, frames, true); ops::addChannel(p, "supersaw");
    PClip c {}; c.type = PClip::Audio; c.ref = -1; c.sample = "s"; c.d = 384; c.gain = 1; c.rate = 1; c.uid = newUid(); p.clips.push_back(c); return p;
}
bool readable(const std::string& f, std::string& title) { try { const auto p = Project::loadFile(f); title = p->title; return p->samples.count("s") == 1; } catch (const std::exception& e) { title = e.what(); return false; } }
}

TEST_CASE("ctrl-f: random projects with every field survive save, load and save again, as JSON and as archive") {
    const int n = rounds("TKF_RANDOM", 300); int bad = 0; std::set<std::string> what;
    const auto f = file("rand.taktwerk");
    for (int k = 0; k < n; k++) {
        const Project p = random((uint32_t)k);
        {   const auto a = Project::load(p.save()); const auto d = differs(p, *a); std::string meta; const double e = audioError(p, *a, &meta);
            if (!d.empty()) what.insert("json:" + d); if (e < 0 || e > 1.0 / 8388608) what.insert("json: audio"); if (!meta.empty()) what.insert("json: " + meta);
            const auto b = Project::load(a->save()); if (!differs(*a, *b).empty() || audioError(*a, *b) != 0) what.insert("json not stable:" + differs(*a, *b)); }
        {   std::error_code ec; fs::remove(f, ec); saveArchive(p, f); const auto a = loadArchive(f); std::string meta; const double e = audioError(p, *a, &meta); const auto d = differs(p, *a);
            if (!d.empty()) what.insert("archive:" + d); if (e != 0) what.insert("archive: audio"); if (!meta.empty()) what.insert("archive: " + meta);
            saveArchive(*a, f); const auto b = loadArchive(f); if (!differs(*a, *b).empty() || audioError(*a, *b) != 0) what.insert("archive not stable"); }
    }
    for (auto& w : what) std::printf("[f] round trip: %s\n", w.c_str());
    for (auto& w : what) if (w.rfind("json: sample description", 0) != 0) bad++;   // bpm and category are not part of the JSON format
    CHECK(bad == 0);
}

TEST_CASE("ctrl-f: the demos come back unchanged") {
    for (const char* name : { "nachtfahrt", "betonhimmel", "hinterhof", "morgenroete", "walzwerk" }) {
        const auto p = Project::loadFile(assetsDir() + "/demos/" + name + ".json"); const auto f = file(std::string(name) + ".taktwerk");
        CHECK_MESSAGE(differs(*p, *Project::load(p->save())).empty(), name << differs(*p, *Project::load(p->save())));
        p->saveFile(f); const auto q = Project::loadFile(f); CHECK_MESSAGE(differs(*p, *q).empty(), name << differs(*p, *q));
        RenderOptions o; o.workers = 0; o.tail = 0; o.to = 4 * p->barTicks(); const Audio a = renderOffline(p, o), b = renderOffline(q, o); CHECK(a.l == b.l); CHECK(a.r == b.r);
    }
}

#if defined(__linux__)
TEST_CASE("ctrl-f: a write error while saving keeps the old file") {
    std::signal(SIGXFSZ, SIG_IGN); rlimit was {}; getrlimit(RLIMIT_FSIZE, &was);
    for (const char* name : { "full.taktwerk", "full.json" }) {
        const auto f = file(name); small(1).saveFile(f); const auto good = slurp(f);
        int failed = 0, silent = 0, left = 0; const Project next = small(2, 120000);
        next.saveFile(file(std::string("probe-") + name)); const size_t full = slurp(file(std::string("probe-") + name)).size();
        std::mt19937 r(5);
        for (int k = 0; k < 40; k++) {
            rlimit lim = was; lim.rlim_cur = k < 4 ? (rlim_t)(full - 1 - (size_t)k) : (rlim_t)(r() % full);
            setrlimit(RLIMIT_FSIZE, &lim);
            bool threw = false; try { next.saveFile(f); } catch (const std::exception&) { threw = true; }
            setrlimit(RLIMIT_FSIZE, &was);
            failed += threw; if (!threw) { silent++; std::printf("[f] %s: limit %zu of %zu: no error\n", name, (size_t)lim.rlim_cur, full); }
            if (threw) CHECK_MESSAGE(slurp(f) == good, name << " limit " << (size_t)lim.rlim_cur); else spit(f, good);
        }
        for (const auto& e : fs::directory_iterator(dir())) if (e.path().filename().string().rfind(std::string(name) + ".tmp", 0) == 0) { left++; fs::remove(e.path()); }
        std::printf("[f] %s: %d write errors reported, %d silent, temporary files left behind: %d\n", name, failed, silent, left);
        CHECK(silent == 0); CHECK_MESSAGE(left == 0, name << " leaves its temporary file");
    }
}

TEST_CASE("ctrl-f: killing the process while it saves leaves a readable file") {
    const int n = rounds("TKF_KILL", 80);
    for (const char* name : { "kill.taktwerk", "kill.json" }) {
        const auto f = file(name); const Project a = small(1, 400000), b = small(2, 700000); a.saveFile(f);
        std::mt19937 r(9); int broken = 0, seenB = 0;
        for (int k = 0; k < n; k++) {
            const pid_t child = fork();
            if (child == 0) { for (;;) { try { b.saveFile(f); a.saveFile(f); } catch (...) { _exit(1); } } }
            usleep(200 + r() % 60000); kill(child, SIGKILL); int st = 0; waitpid(child, &st, 0);
            std::string title; if (!readable(f, title)) { broken++; std::printf("[f] %s broken after kill: %s\n", name, title.c_str()); a.saveFile(f); } else seenB += title == "v2";
        }
        int left = 0; for (const auto& e : fs::directory_iterator(dir())) if (e.path().filename().string().find(std::string(name) + ".tmp") == 0) { left++; fs::remove(e.path()); }
        std::printf("[f] %s: %d kills, %d broken, newer version seen %d times, %d temporary files left\n", name, n, broken, seenB, left);
        CHECK(broken == 0);
    }
}
#endif

TEST_CASE("ctrl-f: two saves to the same file at once") {
    for (const char* name : { "two.taktwerk", "two.json" }) {
        const auto f = file(name); const Project a = small(1, 300000), b = small(2, 300000); int broken = 0, errors = 0;
        for (int k = 0; k < 25; k++) {
            std::atomic<int> err { 0 };
            std::thread x([&] { try { a.saveFile(f); } catch (...) { err++; } }), y([&] { try { b.saveFile(f); } catch (...) { err++; } });
            x.join(); y.join(); errors += err; std::string t; if (!readable(f, t)) broken++; else { const auto p = Project::loadFile(f); if (audioError(p->title == "v1" ? a : b, *p) > 1.0 / 8388608) broken++; }
        }
        std::printf("[f] %s: 25 concurrent pairs, %d broken files, %d save errors\n", name, broken, errors);
        CHECK_MESSAGE(broken == 0, name);
    }
}

TEST_CASE("ctrl-f: saving over the loaded file, twice, with changed audio") {
    for (const char* name : { "over.taktwerk", "over.json" }) {
        const auto f = file(name); small(1).saveFile(f); auto p = Project::loadFile(f); p->saveFile(f); p->saveFile(f); CHECK(audioError(*p, *Project::loadFile(f)) == 0);
        Project q = *p; q.samples["s"] = st::gain(*q.samples["s"], .5f); q.saveFile(f); CHECK(audioError(q, *Project::loadFile(f)) <= 1.0 / 8388608);
    }
}

TEST_CASE("ctrl-f: paths with umlauts and very long names") {
    const std::string sub = "Ärger mit Öl & Füßen – 日本 🎵"; fs::create_directories(dir() / fs::path(std::u8string(sub.begin(), sub.end())));
    for (const char* ext : { ".taktwerk", ".json" }) {
        const auto f = file(sub + "/Über alles" + ext); small(1).saveFile(f); CHECK(Project::loadFile(f)->title == "v1");
        for (const size_t len : { 200, 250, 255 }) {
            const std::string name = std::string(len - std::strlen(ext), 'x') + ext; std::string err;
            try { small(1, 100).saveFile(file(name)); } catch (const std::exception& e) { err = e.what(); }
            std::printf("[f] file name of %zu bytes (%s): %s\n", len, ext, err.empty() ? "saved" : err.substr(0, 60).c_str());
            if (len <= 240) CHECK(err.empty());
        }
    }
}

TEST_CASE("ctrl-f: edited audio is never stored as the imported file") {
    Gen g(4); auto s = std::make_shared<Sample>(*noise("s", g, 44100, true)); s->file = std::make_shared<const std::vector<uint8_t>>(1000, (uint8_t)7); s->fileType = "mp3";
    const Sample& x = *s; const auto other = noise("o", g, 3000, true);
    std::vector<std::pair<const char*, SamplePtr>> all { { "gain", st::gain(x, .5f) }, { "normalize", st::normalize(x) }, { "fadeIn", st::fadeIn(x) }, { "fadeOut", st::fadeOut(x) }, { "trim", st::trim(x, .1, .5) }, { "cutOut", st::cutOut(x, .1, .2) }, { "insertAt", st::insertAt(x, *other, .2) },
        { "silence", st::silence(x, .1, .2) }, { "dcRemove", st::dcRemove(x) }, { "toMono", st::toMono(x) }, { "toStereo", st::toStereo(x) }, { "swapStereo", st::swapStereo(x) }, { "resample", st::resample(x, 48000) }, { "crossfadeLoop", st::crossfadeLoop(x) }, { "gate", st::gate(x) }, { "denoise", st::denoise(x) },
        { "reversed", reversed(x) }, { "stretched", stretched(x, 1.3, 0) }, { "pitched", stretched(x, 1, 3) } };
    int k = 0; for (auto& t : st::sliceAt(x, { .2, .5 })) all.push_back({ k++ ? "slice b" : "slice a", t });
    for (auto& [name, r] : all) {
        REQUIRE(r); const bool same = r->ch[0] == x.ch[0] && r->ch[1] == x.ch[1] && r->sampleRate == x.sampleRate;
        CHECK_MESSAGE((same || !r->file), name << " keeps the file of the original although the audio changed");
    }
}

TEST_CASE("ctrl-f: what damage costs: one bad byte or a cut anywhere in an archive") {
    Project p = small(1, 200000); Gen g(8); p.samples["t"] = noise("t", g, 200000, true); const auto f = file("dmg.taktwerk"); saveArchive(p, f); const auto whole = slurp(f);
    std::mt19937 r(3); int flips = 0, lost = 0, unreadable = 0, cuts = 0, cutLost = 0;
    for (int k = 0; k < 400; k++) { auto b = whole; b[r() % b.size()] ^= (char)(1 << (r() % 8)); spit(f, b); flips++; try { loadArchive(f); } catch (const std::runtime_error& e) { lost++; unreadable += std::strlen(e.what()) < 10; } }
    for (int k = 1; k <= 100; k++) { spit(f, whole.substr(0, whole.size() * (size_t)k / 101)); cuts++; try { loadArchive(f); } catch (const std::runtime_error&) { cutLost++; } }
    std::printf("[f] single bit flips: %d of %d refuse the whole project; truncations: %d of %d\n", lost, flips, cutLost, cuts);
    CHECK(unreadable == 0); CHECK(lost == 0); CHECK(cutLost <= 25);      // only a cut inside the first copy of the project data may refuse
}

namespace {
uint32_t crc(const char* d, size_t n) { uint32_t c = ~0u; for (size_t i = 0; i < n; i++) { c ^= (uint8_t)d[i]; for (int k = 0; k < 8; k++) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1; } return ~c; }
void put32(std::string& s, size_t at, uint32_t v) { std::memcpy(&s[at], &v, 4); }
uint32_t get32(const std::string& s, size_t at) { uint32_t v; std::memcpy(&v, &s[at], 4); return v; }
/** recompute every checksum that can still be located, so that nonsense reaches the parsers */
void fixChecksums(std::string& b) {
    for (size_t at = 16; at + 16 <= b.size();) {
        uint64_t n; std::memcpy(&n, &b[at + 4], 8); if (n > b.size() - at - 16) return; const size_t d = at + 16; const std::string type = b.substr(at, 4);
        if (type == "PROJ" || type == "END ") put32(b, at + 12, crc(&b[d], (size_t)n));
        else if (n >= 4) { const uint32_t m = get32(b, d); if ((uint64_t)m <= n - 4) { put32(b, at + 12, crc(&b[d + 4], m));
            if (type == "SAMP") for (size_t q = d + 4 + m; q + 8 <= d + n;) { const uint32_t len = get32(b, q); if (len > d + n - q - 8) break; put32(b, q + 4, crc(&b[q + 8], len)); q += 8 + len; } } }
        if (type == "END ") return; at = d + (size_t)n;
    }
}
}

TEST_CASE("ctrl-f: hostile archives with correct checksums neither crash nor allocate wildly") {
    Gen g(2); Project p = small(1, 20000); p.samples["f"] = noise("f", g, 5000, false);
    { auto s = std::make_shared<Sample>(*noise("m", g, 30000, true)); for (int c = 0; c < 2; c++) for (auto& x : s->ch[c]) x *= .7071f; p.samples["m"] = s; }
    { auto s = std::make_shared<Sample>(*noise("z", g, 5000, true)); s->file = std::make_shared<const std::vector<uint8_t>>(3000, (uint8_t)3); s->fileType = "mp3"; p.samples["z"] = s; }
    setAudioDecoder([](const std::vector<uint8_t>&, const std::string&) { Audio a; a.l.assign(5000, 0); a.r = a.l; return a; });
    const auto f = file("hostile.taktwerk"); saveArchive(p, f); const auto whole = slurp(f);
    std::mt19937 r(12); const int n = rounds("TKF_FUZZ", 1500); int ok = 0, no = 0; double slowest = 0;
    for (int k = 0; k < n; k++) {
        auto b = whole;
        for (int m = 1 + (int)(r() % 6); m--;) {
            const size_t at = r() % b.size(); const uint32_t junk[] = { 0, 1, 0xffffffffu, 0x7fffffffu, 0x80000000u, 0x10000, 4096, 299999, (uint32_t)r() };
            switch (r() % 4) {
                case 0: b[at] = (char)r(); break;
                case 1: if (at + 4 <= b.size()) put32(b, at, junk[r() % 9]); break;
                case 2: b.erase(at, 1 + r() % 100); break;
                default: b.insert(at, b.substr(r() % b.size(), r() % 200)); break;
            }
        }
        fixChecksums(b); spit(f, b);
        const auto t0 = std::chrono::steady_clock::now();
        try { loadArchive(f); ok++; } catch (const std::runtime_error&) { no++; }
        slowest = std::max(slowest, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    }
    std::printf("[f] hostile archives: %d opened, %d refused, slowest %.2f s\n", ok, no, slowest);
    CHECK(slowest < 5);
}

TEST_CASE("ctrl-f: hostile values in the new JSON fields") {
    const Project p = random(77); const json base = json::parse(p.save()); std::mt19937 r(21);
    const std::vector<json> junk { nullptr, true, -1, 0, 1e300, -1e300, 4e9, "", std::string(5000, 'z'), json::array(), json::object(), json::array({ 1, 2 }), json::array({ json::array({ 1e300, -1e300 }) }) };
    int ok = 0, no = 0; const int n = rounds("TKF_FUZZ", 1500);
    for (int k = 0; k < n; k++) {
        json j = base;
        for (int m = 1 + (int)(r() % 4); m--;) {
            json* at = &j[std::vector<const char*> { "clips", "songs", "tracks", "markers", "inserts", "samples", "audio", "xfade" }[r() % 8]];
            for (int d = 0; d < 6 && at->is_structured() && !at->empty() && (d == 0 || r() % 3); d++) { auto it = at->begin(); std::advance(it, (long)(r() % at->size())); at = &*it; }
            *at = junk[r() % junk.size()];
        }
        try { const auto q = Project::load(j.dump(-1, ' ', false, json::error_handler_t::replace)); ok++; if (k % 50 == 0) { const auto f = file("j.taktwerk"); saveArchive(*q, f); loadArchive(f); } } catch (const std::runtime_error&) { no++; }
    }
    std::printf("[f] hostile JSON: %d loaded, %d refused\n", ok, no);
    std::string deep = R"({"format":"taktwerk","channels":)" + std::string(3000000, '['); CHECK_THROWS_AS(Project::load(deep), std::runtime_error);
    deep = R"({"format":"taktwerk","channels":[],"x":)" + std::string(200000, '[') + std::string(200000, ']') + "}"; CHECK_NOTHROW(Project::load(deep));
}

TEST_CASE("ctrl-f: what can be saved can be opened") {
    // the loader has limits; the writer does not check them
    Project p = *Project::empty(); for (int i = 0; i < 260; i++) ops::addInsert(p);
    const auto f = file("limit.taktwerk"); std::string err; try { p.saveFile(f); Project::loadFile(f); } catch (const std::exception& e) { err = e.what(); }
    std::printf("[f] %zu inserts: %s\n", p.inserts.size(), err.empty() ? "saved and opened" : err.c_str());
    CHECK(err.empty());
}

/* ---------- separation ---------- */
namespace {
Sample tone(int frames, double sr, bool stereo, uint32_t seed = 1) {
    Sample s; s.id = "x"; s.name = "x"; s.sampleRate = sr; std::mt19937 r(seed); std::uniform_real_distribution<float> u(-.3f, .3f);
    for (int c = 0; c < (stereo ? 2 : 1); c++) { s.ch[c].resize((size_t)frames); for (int i = 0; i < frames; i++) s.ch[c][(size_t)i] = (float)(.4 * std::sin(i * .02) * (i % 22050 < 3000) + .2 * std::sin(i * .11 + c)) + .3f * u(r); }
    return s;
}
double sumError(const Sample& x, const st::Parts& p) {
    double m = 0; for (int c = 0; c < 2; c++) for (size_t i = 0; i < x.ch[c].size(); i++) { const float v = std::isfinite(x.ch[c][i]) ? x.ch[c][i] : 0.f;
        const float sum = p.drums->ch[c][i] + p.bass->ch[c][i] + p.voice->ch[c][i] + p.rest->ch[c][i]; m = std::max(m, std::abs((double)sum - v)); } return m;
}
long rssMb() { std::ifstream f("/proc/self/status"); std::string l; while (std::getline(f, l)) if (l.rfind("VmHWM:", 0) == 0) return std::atol(l.c_str() + 6) / 1024; return 0; }
}

TEST_CASE("ctrl-f: separation parts add up for every shape of input") {
    for (const double sr : { 8000.0, 44100.0, 48000.0, 96000.0, 192000.0 }) for (const int n : { 0, 1, 2, 63, 2047, 2048, 2049, 30000 }) for (const bool stereo : { false, true }) {
        Sample x = tone(n, sr, stereo); if (!n && stereo) continue; const auto p = st::separate(x); INFO(sr << " Hz " << n << " frames " << stereo); REQUIRE(p.rest);
        CHECK(p.rest->frames() == n); CHECK(sumError(x, p) < 1e-6);
    }
    for (const float level : { 0.f, 1e-30f, 4.f, 1e4f }) { Sample x = tone(30000, 44100, true); for (int c = 0; c < 2; c++) for (auto& v : x.ch[c]) v *= level; const auto p = st::separate(x); REQUIRE(p.rest);
        double bad = 0; for (auto& q : { p.drums, p.bass, p.voice, p.rest }) for (float v : q->ch[0]) bad += !std::isfinite(v); INFO("level " << level); CHECK(bad == 0); CHECK(sumError(x, p) <= 1e-6 * std::max(1.f, level)); }
    { Sample x = tone(90000, 44100, true); x.ch[0][100] = NAN; x.ch[1][40000] = INFINITY; x.ch[0][80000] = -INFINITY; const auto p = st::separate(x); REQUIRE(p.rest); for (auto& q : { p.drums, p.bass, p.voice, p.rest }) for (int c = 0; c < 2; c++) { bool fin = true; for (float v : q->ch[c]) fin &= std::isfinite(v); CHECK(fin); } CHECK(sumError(x, p) < 1e-6); }
    { Sample x = tone(1000000, 44100, false); const auto a = st::separate(x), b = st::separate(x); CHECK(a.voice->ch[0] == b.voice->ch[0]); CHECK(sumError(x, a) < 1e-6); }
}

TEST_CASE("ctrl-f: separation can be cancelled at any time") {
    const Sample x = tone(70 * 44100, 44100, true);
    for (const double after : { 0.0, .05, .3, 1.0, 2.5 }) {
        const auto t0 = std::chrono::steady_clock::now(); double asked = -1; auto el = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
        const auto p = st::separate(x, [&](double) { if (el() < after) return true; asked = el(); return false; });
        const double stop = asked < 0 ? 0 : el() - asked; std::printf("[f] cancel after %.2f s: returned %.2f s later%s\n", after, stop, asked < 0 ? " (already finished)" : "");
        if (asked >= 0) CHECK(!p.rest); CHECK(stop < 4);
    }
}

TEST_CASE("ctrl-f: separation memory and time" * doctest::skip(!std::getenv("TKF_BIG"))) {
    for (const int minutes : { 4, 20 }) {
        const Sample x = tone(minutes * 60 * 44100, 44100, true); const auto t0 = std::chrono::steady_clock::now(); const long before = rssMb(); const auto p = st::separate(x); REQUIRE(p.rest);
        std::printf("[f] separate %d min stereo: %.1f s, peak memory %ld MB (before %ld MB, input %d MB, parts %d MB)\n", minutes, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), rssMb(), before, minutes * 60 * 44100 * 8 / 1000000, minutes * 60 * 44100 * 32 / 1000000);
    }
}
