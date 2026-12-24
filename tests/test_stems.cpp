// Stem import. The MP4 test needs ffmpeg and is skipped without it.
#include "doctest.h"
#include "tk/stems.h"
#include <cstdlib>
#include <filesystem>
#include <fstream>
using namespace tk; namespace fs = std::filesystem;
static Audio tone(float f, double sec, double sr = 44100) { Audio a; a.sampleRate = sr; for (int i = 0; i < sec * sr; i++) { a.l.push_back(.3f * std::sin(k2Pi * f * (float)i / (float)sr)); a.r.push_back(a.l.back() * .5f); } return a; }
static float freq(const Audio& a) { int z = 0; const size_t s = a.l.size() / 4, e = a.l.size() * 3 / 4; for (size_t i = s; i < e; i++) z += a.l[i - 1] < 0 && a.l[i] >= 0; return (float)(z * a.sampleRate / (double)(e - s)); }
TEST_CASE("part names") {
    CHECK(partNames({ "/x/Mein Song - Drums.wav", "/x/Mein Song - Bass.wav", "/x/Mein Song - Vocals.wav" }) == std::vector<std::string>{ "Drums", "Bass", "Vocals" });
    CHECK(partNames({ "drums_128bpm.wav", "bass_128bpm.wav" }) == std::vector<std::string>{ "Drums", "Bass" }); CHECK(partNames({ "a/vocals.wav", "a/other.wav" }) == std::vector<std::string>{ "Vocals", "Other" }); CHECK(isStemFile("Track.STEM.MP4")); CHECK_FALSE(isStemFile("Track.mp4"));
}
TEST_CASE("separate files become aligned tracks with own inserts, and render as their sum") {
    const auto d = fs::temp_directory_path() / "tk-stems"; fs::create_directories(d); std::vector<std::string> f; for (auto [n, hz] : { std::pair{ "Lied - Drums.wav", 110.f }, { "Lied - Bass.wav", 220.f }, { "Lied - Vocals.wav", 440.f } }) { f.push_back((d / n).string()); writeWav(f.back(), tone(hz, 2), 24); }
    const auto base = Project::loadFile(assetsDir() + "/demos/hinterhof.json"); auto p = addStems(*base, readStems(f), base->barTicks() * 2, 120); CHECK(p->tempo == 120); REQUIRE(p->clips.size() == base->clips.size() + 3); const auto* c = &p->clips[base->clips.size()];
    for (int i = 0; i < 3; i++) { CHECK(c[i].t == base->barTicks() * 2); CHECK(c[i].d == doctest::Approx(384).epsilon(.01)); CHECK(c[i].track == c[0].track + i); CHECK(p->sample(c[i].sample)); for (auto& q : base->channels) CHECK(q.insert != c[i].insert); for (int k = 0; k < i; k++) CHECK(c[k].insert != c[i].insert); for (auto& q : base->clips) CHECK((q.track != c[i].track || q.t >= c[i].t + c[i].d || q.t + q.d <= c[i].t)); }
    Project e = *base; e.clips.clear(); for (auto& m : e.inserts) for (auto& x : m.fx) x.type.clear(); auto only = addStems(e, readStems(f), 0, 120); RenderOptions o; o.tail = 0; o.workers = 0; const auto a = renderOffline(only, o); double err = 0; for (size_t i = 2000; i < 80000; i++) { float w = 0; for (float hz : { 110.f, 220.f, 440.f }) w += .3f * std::sin(k2Pi * hz * (float)i / 44100); err = std::max(err, (double)std::abs(a.l[i] - w)); } CHECK(err < .01);
}
TEST_CASE("NI stem file: demuxed AAC is identical to what ffmpeg reads") {
    if (std::system("ffmpeg -version > /dev/null 2>&1")) { MESSAGE("ffmpeg fehlt, uebersprungen"); return; } const auto d = (fs::temp_directory_path() / "tk-stems").string(); fs::create_directories(d); const std::string q = " -loglevel error -y ";
    REQUIRE(!std::system(("ffmpeg" + q + "-f lavfi -i sine=100:d=3 -f lavfi -i sine=200:d=3 -f lavfi -i sine=400:d=3 -f lavfi -i sine=800:d=3 -f lavfi -i sine=1600:d=3 -map 0 -map 1 -map 2 -map 3 -map 4 -ar 44100 -ac 2 -c:a aac -b:a 160k '" + d + "/x.stem.mp4'").c_str()));
    std::ifstream in(d + "/x.stem.mp4", std::ios::binary); std::vector<uint8_t> f((std::istreambuf_iterator<char>(in)), {}); in.close();
    // add the metadata atom: moov is the last box in this file, so it can simply grow
    const std::string j = R"({"version":1,"stems":[{"name":"Drums","color":"#009E73"},{"name":"Bass","color":"#D55E00"},{"name":"Synths","color":"#CC79A7"},{"name":"Vox","color":"#56B4E9"}]})"; auto be = [](uint32_t v) { return std::string { (char)(v >> 24), (char)(v >> 16), (char)(v >> 8), (char)v }; };
    size_t moov = 0; for (size_t o = 0; o + 8 <= f.size();) { const uint32_t n = (uint32_t)f[o] << 24 | (uint32_t)f[o + 1] << 16 | (uint32_t)f[o + 2] << 8 | f[o + 3]; if (!std::memcmp(&f[o + 4], "moov", 4)) moov = o; if (n < 8) break; o += n; } REQUIRE(moov > 0);
    for (size_t o = moov + 8; o + 8 <= f.size();) { const uint32_t n = (uint32_t)f[o] << 24 | (uint32_t)f[o + 1] << 16 | (uint32_t)f[o + 2] << 8 | f[o + 3]; if (!std::memcmp(&f[o + 4], "udta", 4)) { std::memcpy(&f[o + 4], "free", 4); break; } if (n < 8) break; o += n; }
    const std::string s = be((uint32_t)j.size() + 8) + "stem" + j, u = be((uint32_t)s.size() + 8) + "udta" + s; f.insert(f.end(), u.begin(), u.end()); const uint32_t len = (uint32_t)(f.size() - moov); for (int i = 0; i < 4; i++) f[moov + (size_t)i] = (uint8_t)(len >> (24 - 8 * i)); { std::ofstream w(d + "/y.stem.mp4", std::ios::binary); w.write((const char*)f.data(), (std::streamsize)f.size()); }
    const auto m = demuxStems(f); REQUIRE(m.tracks.size() == 5); REQUIRE(m.names.size() == 4); CHECK(m.names[3].first == "Vox"); CHECK(m.tracks[0].codec == "mp4a");
    auto dec = [&](const std::vector<uint8_t>& a) { { std::ofstream w(d + "/t.aac", std::ios::binary); w.write((const char*)a.data(), (std::streamsize)a.size()); } if (std::system(("ffmpeg" + q + "-i '" + d + "/t.aac' -c:a pcm_f32le '" + d + "/t.wav'").c_str())) throw std::runtime_error("ffmpeg"); return readWav(d + "/t.wav"); };
    const auto parts = readStems({ d + "/y.stem.mp4" }, dec); REQUIRE(parts.size() == 4); const float want[4] = { 200, 400, 800, 1600 }; for (size_t i = 0; i < 4; i++) { CHECK(freq(parts[i].audio) == doctest::Approx(want[i]).epsilon(.01)); CHECK(parts[i].audio.l.size() / 44100.0 == doctest::Approx(3).epsilon(.03)); } CHECK(parts[0].name == "Drums"); CHECK(parts[0].colour == "#009E73");
    REQUIRE(!std::system(("ffmpeg" + q + "-i '" + d + "/x.stem.mp4' -map 0:2 -c copy '" + d + "/ref.aac'").c_str())); std::ifstream r(d + "/ref.aac", std::ios::binary); std::vector<uint8_t> ref((std::istreambuf_iterator<char>(r)), {}); CHECK(ref.size() == m.tracks[2].adts.size());
    // damaged files end in an error, never in a crash
    for (size_t n : { (size_t)0, (size_t)20, f.size() / 2, f.size() - 300 }) { auto x = f; x.resize(n); CHECK_THROWS_AS(demuxStems(x), std::runtime_error); } uint32_t z = 7; for (int k = 0; k < 300; k++) { auto x = f; for (int i = 0; i < 20; i++) { z = z * 1664525u + 1013904223u; x[moov + z % (x.size() - moov)] = (uint8_t)(z >> 13); } try { demuxStems(x); } catch (const std::runtime_error&) {} }
}

TEST_CASE("hostile WAV headers and MP4 offsets end in an error") {
    const auto d = fs::temp_directory_path() / "tk-stems"; fs::create_directories(d); const auto f = (d / "h.wav").string(); writeWav(f, tone(440, .1), 16); std::ifstream in(f, std::ios::binary); const std::string good((std::istreambuf_iterator<char>(in)), {}); in.close();
    auto with = [&](size_t at, std::initializer_list<int> v) { auto x = good; for (int b : v) x[at++] = (char)b; std::ofstream o(f, std::ios::binary); o.write(x.data(), (std::streamsize)x.size()); }; with(34, { 64, 0 }); CHECK_THROWS_AS(readWav(f), std::runtime_error); with(34, { 0, 0 }); CHECK_THROWS_AS(readWav(f), std::runtime_error); with(22, { 0, 0 }); CHECK_THROWS_AS(readWav(f), std::runtime_error); with(24, { 0, 0, 0, 0 }); CHECK_THROWS_AS(readWav(f), std::runtime_error);
    // one AAC track whose only chunk lies at 2^64 - 16
    auto be = [](uint64_t v, int n) { std::string s; for (int i = n; i-- > 0;) s += (char)(v >> (8 * i)); return s; }; auto box = [&](const char* t, const std::string& c) { return be(c.size() + 8, 4) + t + c; }; const std::string z4 = be(0, 4);
    const std::string esds = box("esds", z4 + std::string("\x04\x12", 2) + std::string(13, 0) + std::string("\x05\x02\x12\x10", 4)), entry = box("mp4a", std::string(28, 0) + esds), stbl = box("stbl", box("stsd", z4 + be(1, 4) + entry) + box("stsz", z4 + be(100, 4) + be(1, 4)) + box("stsc", z4 + be(1, 4) + be(1, 4) + be(1, 4) + be(1, 4)) + box("co64", z4 + be(1, 4) + be(~0ull - 15, 8)));
    const std::string trak = box("trak", box("mdia", box("mdhd", std::string(12, 0) + be(44100, 4) + z4 + z4) + box("hdlr", z4 + z4 + "soun" + std::string(12, 0)) + box("minf", stbl))), file = box("moov", trak); CHECK_THROWS_AS(demuxStems(std::vector<uint8_t>(file.begin(), file.end())), std::runtime_error);
}
