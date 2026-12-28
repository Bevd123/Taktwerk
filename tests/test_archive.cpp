// The compact project file: lossless, fast, safe against damaged input.
#include "doctest.h"
#include "tk/archive.h"
#include "tk/dsp.h"
#include "tk/ops.h"
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>

using namespace tk;
namespace {
namespace fs = std::filesystem;
std::string tmpFile(const char* name) { return (fs::temp_directory_path() / (std::string("tkf3_") + name)).string(); }
std::string slurp(const std::string& f) { std::ifstream s(f, std::ios::binary); return std::string((std::istreambuf_iterator<char>(s)), {}); }
void spit(const std::string& f, const std::string& b) { std::ofstream s(f, std::ios::binary); s.write(b.data(), (std::streamsize)b.size()); }

enum Kind { Music16, Music24, Float, Noise16, Noise24, Silence, Extremes, Mixed, Weird };
/** tones over noise, quantised like a file of the given depth */
SamplePtr make(const char* id, Kind kind, int frames, bool stereo, uint32_t seed = 1) {
    auto s = std::make_shared<Sample>(); s->id = id; s->name = std::string("Sample ") + id; s->cat = "c"; s->sampleRate = 44100; s->bpm = 123.5f; s->bars = 2;
    std::mt19937 rng(seed); std::uniform_real_distribution<float> u(-1, 1);
    for (int c = 0; c < (stereo ? 2 : 1); c++) {
        s->ch[c].resize((size_t)frames);
        float lp = 0;
        for (int i = 0; i < frames; i++) {
            lp += .2f * (u(rng) - lp);
            float x = (float)(.4 * std::sin(i * .031 + c) + .2 * std::sin(i * .0071 * (1 + (i / 20000) % 5)) + .1 * lp);
            auto q = [](float v, float scale) { return std::floor(v * scale + .5f) / scale; };
            switch (kind) {
                case Music16: x = q(x, 32768); break;
                case Music24: x = q(x, 8388608); break;
                case Float: break;
                case Noise16: x = q(u(rng), 32768); break;
                case Noise24: x = q(u(rng), 8388608); break;
                case Silence: x = 0; break;
                case Extremes: x = (i / 3 + c) % 2 ? 1.f : -1.f; if (i % 1000 > 500) x = u(rng) > 0 ? 1.f : -1.f; break;
                case Mixed: x = i < frames / 3 ? q(x, 32768) : i < 2 * frames / 3 ? q(x, 8388608) : x; break;
                case Weird: { const float odd[] = { -0.f, NAN, INFINITY, -INFINITY, 2.5f, 1e-40f, -1.5f, .5f }; x = odd[rng() % 8]; break; }
            }
            s->ch[c][(size_t)i] = x;
        }
    }
    return s;
}
bool sameBits(const Sample& a, const Sample& b) {
    for (int c = 0; c < 2; c++) if (a.ch[c].size() != b.ch[c].size() || (!a.ch[c].empty() && std::memcmp(a.ch[c].data(), b.ch[c].data(), a.ch[c].size() * 4))) return false;
    return a.id == b.id && a.name == b.name && a.cat == b.cat && a.sampleRate == b.sampleRate && a.bpm == b.bpm && a.bars == b.bars;
}
Project with(std::vector<SamplePtr> list) { Project p = *Project::empty(); for (auto& s : list) p.samples[s->id] = s; return p; }
ProjectPtr roundTrip(const Project& p, const char* name) { const auto f = tmpFile(name); fs::remove(f); saveArchive(p, f); auto q = loadArchive(f); fs::remove(f); return q; }
}

TEST_CASE("archive: every kind of audio comes back bit for bit") {
    std::vector<SamplePtr> all; int n = 0;
    for (const Kind k : { Music16, Music24, Float, Noise16, Noise24, Silence, Extremes, Mixed, Weird })
        for (const bool stereo : { false, true }) { auto id = "s" + std::to_string(n++); all.push_back(make(id.c_str(), k, 30011, stereo, (uint32_t)n)); }
    for (const int frames : { 0, 1, 2, 5, 13, 255, 4095, 4096, 4097 }) { auto id = "len" + std::to_string(frames); all.push_back(make(id.c_str(), Music16, frames, true)); }
    const Project p = with(all);
    const auto q = roundTrip(p, "kinds.taktwerk");
    REQUIRE(q->samples.size() == all.size());
    for (const auto& s : all) { INFO(s->id); CHECK(sameBits(*s, *q->samples.at(s->id))); }
}

TEST_CASE("archive: project data, songs and curves survive; loadFile knows it by content") {
    Project p = *Project::loadFile(assetsDir() + "/demos/nachtfahrt.json");
    const auto s = make("song", Music16, 50000, true); ops::addSample(p, s);
    PClip c {}; c.type = PClip::Audio; c.ref = -1; c.sample = "song"; c.d = 384; c.gain = c.rate = 1; c.uid = newUid(); c.warp = true; c.keepPitch = false; c.group = "g1";
    ops::setEnv(c, "gain", { { 0, .2f, .5f, false, true }, { 96, 1, 0, true, false } }); p.clips.push_back(c);
    PSong song; song.bpm = 128; song.first = .25; song.root = 9; song.minor = true; song.marks = { { .25, 0 }, { 2.125, 4 } }; song.sections = { { 0, "Intro" }, { 32, "Drop" } }; ops::setSong(p, "song", song);
    const auto f = tmpFile("demo.bin"); saveArchive(p, f);
    CHECK(isArchive(f));
    const auto q = Project::loadFile(f);
    CHECK(q->songs == p.songs); CHECK(q->clips.back().env == p.clips.back().env); CHECK(q->clips.back().group == "g1"); CHECK(q->clips.back().warp); CHECK_FALSE(q->clips.back().keepPitch);
    CHECK(q->save(false) != ""); CHECK(q->channels == p.channels); CHECK(q->autos.size() == p.autos.size());
    CHECK(sameBits(*s, *q->samples.at("song")));
    const auto t = tmpFile("by_name.taktwerk"); p.saveFile(t); CHECK(isArchive(t)); CHECK(Project::loadFile(t)->songs == p.songs);
    CHECK_FALSE(isArchive(assetsDir() + "/demos/nachtfahrt.json")); CHECK_FALSE(isArchive("/no/such/file"));
    CHECK_THROWS_AS(loadArchive("/no/such/file"), std::runtime_error);
    CHECK_THROWS_AS(saveArchive(p, "/no/such/dir/x.taktwerk"), std::runtime_error);
    fs::remove(f); fs::remove(t);
}

TEST_CASE("archive: saving again copies unchanged audio, a broken old copy is packed anew, cancel keeps the file") {
    const auto a = make("a", Music16, 200000, true), b = make("b", Float, 100000, false);
    Project p = with({ a });
    const auto f = tmpFile("again.taktwerk"); fs::remove(f);
    saveArchive(p, f);
    const auto first = slurp(f);
    saveArchive(p, f); CHECK(slurp(f) == first);
    p.samples["b"] = b; saveArchive(p, f);
    CHECK(sameBits(*a, *loadArchive(f)->samples.at("a"))); CHECK(sameBits(*b, *loadArchive(f)->samples.at("b")));
    // a damaged block must not be carried into the next save
    auto bytes = slurp(f); bytes[bytes.find("SAMP") + 2000] ^= 1; spit(f, bytes);
    { LoadReport r; loadArchive(f, {}, &r); CHECK(r.lost.size() == 1); }
    saveArchive(p, f);
    CHECK(sameBits(*a, *loadArchive(f)->samples.at("a")));
    const auto good = slurp(f);
    p.samples["c"] = make("c", Music24, 3000000, true);
    CHECK_THROWS_AS(saveArchive(p, f, [](double) { return false; }), std::runtime_error);
    CHECK(slurp(f) == good);
    for (const auto& e : fs::directory_iterator(fs::temp_directory_path())) CHECK(e.path().string().find("again.taktwerk.tmp") == std::string::npos);
    double last = 0; bool rising = true; saveArchive(p, f, [&](double x) { rising &= x >= last - 1e-12 && x <= 1; last = x; return true; }); CHECK(rising); CHECK(last == 1);
    fs::remove(f);
}

TEST_CASE("archive: damaged and hostile files give errors, never crashes") {
    const Project p = with({ make("a", Music16, 9000, true), make("b", Float, 500, false), make("c", Noise24, 5000, true) });
    const auto f = tmpFile("fuzz.taktwerk"); fs::remove(f);
    saveArchive(p, f);
    const auto whole = slurp(f);
    // a cut archive opens with what is left and says so, or is refused when the project data themselves are gone
    for (size_t cut = 0; cut < whole.size(); cut += 1 + cut / 40) {
        spit(f, whole.substr(0, cut)); INFO(cut);
        try { LoadReport r; const auto q = loadArchive(f, {}, &r); CHECK_FALSE(r.lost.empty()); CHECK(q->samples.size() == 3); } catch (const std::runtime_error&) { CHECK(cut < whole.size() / 2); }
    }
    { auto b = whole; b[8] = 2; spit(f, b); CHECK_THROWS_WITH_AS(loadArchive(f), doctest::Contains("neueren Version"), std::runtime_error); }
    std::mt19937 rng(11);
    const char* env = std::getenv("TKF3_FUZZ"); const int rounds = env ? std::atoi(env) : 3000;
    int rejected = 0, loaded = 0;
    for (int k = 0; k < rounds; k++) {
        auto b = whole;
        for (int i = 1 + (int)(rng() % 4); i--;) {
            const size_t at = rng() % b.size();
            switch (rng() % 3) {
                case 0: b[at] = (char)rng(); break;
                case 1: for (size_t j = at; j < std::min(b.size(), at + 8); j++) b[j] = (char)0xff; break;
                default: for (size_t j = at; j < std::min(b.size(), at + 4); j++) b[j] = 0; break;
            }
        }
        spit(f, b);
        try { const auto q = loadArchive(f); loaded++; CHECK(q->samples.size() <= 3); } catch (const std::runtime_error&) { rejected++; }
    }
    CHECK(loaded > rounds * 9 / 10);
    CHECK(rejected + loaded == rounds);
    // block contents with a correct checksum, so that the decoder itself sees nonsense
    auto crc = [](const unsigned char* d, size_t n) { uint32_t c = ~0u; for (size_t i = 0; i < n; i++) { c ^= d[i]; for (int k = 0; k < 8; k++) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1; } return ~c; };
    const size_t chunk = whole.find("SAMP"); uint32_t meta, size; std::memcpy(&meta, &whole[chunk + 16], 4);
    const size_t block = chunk + 20 + meta; std::memcpy(&size, &whole[block], 4);
    for (int k = 0; k < rounds; k++) {
        auto b = whole;
        for (int i = 1 + (int)(rng() % 6); i--;) b[block + 8 + rng() % (rng() % 2 ? std::min<size_t>(size, 60) : size)] = (char)(rng() % 3 ? rng() : 0);
        const uint32_t c = crc((const unsigned char*)&b[block + 8], size); std::memcpy(&b[block + 4], &c, 4);
        spit(f, b);
        try { loadArchive(f); } catch (const std::runtime_error&) {}
    }
    // a sample that claims two billion frames
    auto b = whole;
    const size_t frames = chunk + 20 + meta - 16;
    const uint64_t huge = 0x7fffffff; std::memcpy(&b[frames], &huge, 8);
    const uint32_t c = crc((const unsigned char*)&b[chunk + 20], meta); std::memcpy(&b[chunk + 12], &c, 4);
    spit(f, b);
    { LoadReport r; const auto q = Project::loadFile(f, &r); CHECK_FALSE(r.lost.empty()); for (auto& [id, s] : q->samples) CHECK(s->frames() <= 9000); }
    fs::remove(f);
}

// TKF3_BIG=1: twenty minutes of stereo, four songs; TKF3_WAV=file,file: real material
TEST_CASE("archive: timing of twenty minutes" * doctest::skip(!std::getenv("TKF3_BIG"))) {
    auto now = [] { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
    for (const Kind kind : { Music16, Music24, Float }) {
        std::vector<SamplePtr> list;
        for (int k = 0; k < 4; k++) { auto id = "s" + std::to_string(k); list.push_back(make(id.c_str(), kind, 44100 * 300, true, (uint32_t)k)); }
        const Project p = with(list);
        const auto f = tmpFile("big.taktwerk"); fs::remove(f);
        double t = now(); saveArchive(p, f); const double first = now() - t;
        t = now(); saveArchive(p, f); const double again = now() - t;
        t = now(); const auto q = loadArchive(f); const double load = now() - t;
        std::printf("kind %d: save %.2f s, again %.2f s, load %.2f s, %.0f MB\n", (int)kind, first, again, load, fs::file_size(f) / 1e6);
        for (const auto& s : list) CHECK(sameBits(*s, *q->samples.at(s->id)));
        fs::remove(f);
    }
}

namespace {
/** stands in for an mp3 decoder: the "file" is 'F', channel count, then int16 frames. shift > 0: the audio comes later, as with another encoder delay */
struct FakeCodec { long shift = 0; float noise = 0; };
FakeCodec fake;
std::atomic<int> running { 0 }, mostRunning { 0 };
Audio fakeDecode(const std::vector<uint8_t>& f, const std::string& type) {
    if (type != "fake" || f.size() < 2 || f[0] != 'F') throw std::runtime_error("kaputt");
    const int now = ++running; int seen = mostRunning; while (now > seen && !mostRunning.compare_exchange_weak(seen, now)) {}
    const int ch = f[1]; const long n = (long)(f.size() - 2) / 2 / ch;
    Audio a; a.sampleRate = 44100; a.l.assign((size_t)std::max(0L, n + fake.shift), 0.f); a.r = a.l;
    std::mt19937 rng(5); std::uniform_real_distribution<float> u(-1, 1);
    for (long i = 0; i < (long)a.l.size(); i++) for (int c = 0; c < ch; c++) {
        const long from = i - fake.shift; if (from < 0 || from >= n) continue;
        int16_t v; std::memcpy(&v, &f[2 + 2 * (size_t)(from * ch + c)], 2);
        (c ? a.r : a.l)[(size_t)i] = v / 32768.f + fake.noise * u(rng);
    }
    if (ch == 1) a.r = a.l;
    --running;
    return a;
}
SamplePtr imported(const char* id, const char* name, int frames, bool stereo, uint32_t seed) {
    const auto pcm = make(id, Music16, frames, stereo, seed);
    auto bytes = std::make_shared<std::vector<uint8_t>>(); bytes->push_back('F'); bytes->push_back(stereo ? 2 : 1);
    for (int i = 0; i < frames; i++) for (int c = 0; c < (stereo ? 2 : 1); c++) { const auto v = (int16_t)std::lround(clampv(pcm->ch[c][(size_t)i], -1.f, .9999f) * 32768); bytes->push_back((uint8_t)(v & 255)); bytes->push_back((uint8_t)((v >> 8) & 255)); }
    auto s = std::make_shared<Sample>(*pcm); s->name = name; s->file = bytes; s->fileType = "fake";
    fake = {}; const Audio a = fakeDecode(*bytes, "fake"); s->ch[0] = a.l; if (stereo) s->ch[1] = a.r;
    return s;
}
/** largest difference away from the edges, where a shifted decoder has lost audio */
float differs(const Sample& a, const Sample& b) {
    if (a.frames() != b.frames() || a.ch[1].size() != b.ch[1].size()) return 1e9f;
    float d = 0; for (int c = 0; c < 2; c++) for (size_t i = 5000; i + 5000 < a.ch[c].size(); i++) d = std::max(d, std::abs(a.ch[c][i] - b.ch[c][i]));
    return d;
}
}

TEST_CASE("archive: imported files are kept as they are, and another decoder's delay is corrected") {
    std::vector<SamplePtr> songs { imported("a", "Eins", 300000, true, 1), imported("b", "Zwei", 200000, false, 2), imported("c", "Drei", 90000, true, 3),
        imported("d", "Vier", 90000, true, 4), imported("e", "Fünf", 90000, true, 5), imported("f", "Sechs", 90000, true, 6) };
    const auto wave = make("w", Music16, 20000, true); songs.push_back(wave);
    const Project p = with(songs);
    const auto f = tmpFile("imported.taktwerk"); fs::remove(f);
    saveArchive(p, f);
    size_t raw = 0; for (const auto& s : songs) if (s->file) raw += s->file->size();
    CHECK(fs::file_size(f) < raw + 250000);
    // no decoder, a failing one, a wrong length: the project opens, the songs are silent, the files are kept
    auto silentAndKept = [&](const char* why) {
        LoadReport r; const auto q = loadArchive(f, {}, &r);
        REQUIRE(r.lost.size() == 6); CHECK(r.lost[0].find(why) != std::string::npos);
        for (const auto& s : songs) if (s->file) { const Sample& got = *q->samples.at(s->id); CHECK(got.frames() == s->frames()); CHECK(*got.file == *s->file); CHECK(got.ch[0][1000] == 0.f); }
        CHECK(sameBits(*wave, *q->samples.at("w")));
        return q;
    };
    setAudioDecoder({});
    const auto mute = silentAndKept("Eins");
    setAudioDecoder([](const std::vector<uint8_t>&, const std::string&) -> Audio { throw std::runtime_error("Codec fehlt"); });
    silentAndKept("Codec fehlt");
    setAudioDecoder([](const std::vector<uint8_t>&, const std::string&) { Audio a; a.l.assign(10, 0); a.r = a.l; return a; });
    silentAndKept("Länge");
    // saved while silent, the songs come back with a working decoder, still lined up
    saveArchive(*mute, f); fake = { 1105, 0 }; setAudioDecoder(fakeDecode);
    { LoadReport r; const auto q = loadArchive(f, {}, &r); CHECK(r.lost.empty()); CHECK(differs(*songs[0], *q->samples.at("a")) == 0); }
    fake = {};
    setAudioDecoder(fakeDecode);
    for (const long shift : { 0L, 1105L, -1105L, 4096L, -37L }) for (const float noise : { 0.f, .002f }) {
        INFO(shift << " " << noise); fake = { shift, noise }; mostRunning = 0;
        const auto q = loadArchive(f);
        CHECK(mostRunning <= 4);
        for (const auto& s : songs) {
            INFO(s->name); const Sample& got = *q->samples.at(s->id);
            if (shift == 0 && noise == 0) CHECK(sameBits(*s, got)); else CHECK(differs(*s, got) <= noise * 1.01f);
            if (s->file) { REQUIRE(got.file); CHECK(*got.file == *s->file); CHECK(got.fileType == "fake"); }
        }
    }
    // an aligned project saves and opens again with the same result
    fake = { 1105, 0 }; const auto once = loadArchive(f); saveArchive(*once, f); const auto twice = loadArchive(f);
    CHECK(differs(*songs[0], *twice->samples.at("a")) == 0);
    // damaged bytes
    fake = {}; const auto whole = slurp(f); std::mt19937 rng(9);
    for (int k = 0; k < 150; k++) {
        auto b = whole; const size_t chunk = b.find("FILE"); b[k % 2 ? chunk + rng() % 17000 : rng() % b.size()] ^= (char)(1 + rng() % 255); spit(f, b);
        try { loadArchive(f); } catch (const std::runtime_error&) {}
    }
    setAudioDecoder({}); fs::remove(f);
}

TEST_CASE("archive: float audio without a file is stored smaller where that pays, and stays exact") {
    const auto quiet = std::make_shared<Sample>(); quiet->id = "q"; std::mt19937 rng(2); std::uniform_real_distribution<float> u(.25f, .45f);
    for (auto& c : quiet->ch) for (int i = 0; i < 100000; i++) c.push_back(u(rng) * 1.0000001f);       // one exponent, not 24 bit exact
    const Project p = with({ quiet });
    const auto f = tmpFile("planes.taktwerk"); fs::remove(f);
    saveArchive(p, f);
    CHECK(sameBits(*quiet, *loadArchive(f)->samples.at("q")));
    MESSAGE("same-exponent floats: ", fs::file_size(f) / 800000.0, " of raw");
    CHECK(fs::file_size(f) < 800000 * .85);
    const auto music = make("m", Float, 100000, true); const Project q = with({ music });
    fs::remove(f); saveArchive(q, f); CHECK(sameBits(*music, *loadArchive(f)->samples.at("m")));
    MESSAGE("float music: ", fs::file_size(f) / 800000.0, " of raw");
    fs::remove(f);
}

TEST_CASE("archive: damage costs only what is damaged; the project data are stored twice") {
    const auto a = make("a", Music16, 100000, true), b = make("b", Float, 30000, false);
    Project p = with({ a, b }); p.title = "Zweimal";
    const auto f = tmpFile("twice.taktwerk"); fs::remove(f); saveArchive(p, f);
    const auto whole = slurp(f);
    auto open = [&](const std::string& bytes, size_t lost) { spit(f, bytes); LoadReport r; const auto q = Project::loadFile(f, &r); CHECK(q->title == "Zweimal"); CHECK(r.lost.size() == lost); return q; };
    for (const size_t at : { (size_t)2, (size_t)17, (size_t)21, (size_t)100 }) { INFO(at); auto x = whole; x[at] ^= 4; open(x, 0); }
    const size_t chunk = whole.find("SAMP");
    for (const size_t at : { chunk + 2000, chunk + 20 + 200, chunk + 30000 }) {         // inside a block, or in its length field
        INFO(at); auto x = whole; x[at] ^= 16; const auto q = open(x, 1);
        size_t wrong = 0; for (size_t i = 0; i < 100000; i++) wrong += q->samples.at("a")->ch[0][i] != a->ch[0][i];
        CHECK(wrong <= 8192); CHECK(sameBits(*b, *q->samples.at("b")));
    }
    for (const size_t at : { chunk, chunk + 6, chunk + 20 }) { INFO(at); auto x = whole; x[at] ^= 64; const auto q = open(x, at == chunk + 6 ? 0 : 1); CHECK(sameBits(*b, *q->samples.at("b"))); CHECK(q->samples.at("a")->frames() == 100000); }
    fs::remove(f);
}

TEST_CASE("archive: JSON keeps peaks over full scale and the sample description, saving again changes nothing") {
    auto s = std::make_shared<Sample>(*make("x", Music24, 5000, true)); s->ch[0][7] = 1.75f; s->ch[1][9] = -3.f;
    auto t = make("y", Extremes, 5000, false);
    const auto q = Project::load(with({ s, t }).save());
    CHECK(sameBits(*s, *q->samples.at("x")));
    const auto again = Project::load(q->save()); CHECK(sameBits(*q->samples.at("y"), *again->samples.at("y")));
    PSong song; song.bpm = 100; song.gridSure = .25f; song.keySure = 7; Project p = *Project::empty(); ops::setSong(p, "bi/kick-house", song);
    CHECK(p.songs.at("bi/kick-house").keySure == 1); CHECK(Project::load(p.save())->songs == p.songs);
}
