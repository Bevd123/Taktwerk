// Pure note tools and theory, same expectations as the web version's test/notes.test.cjs.
#include <set>
#include "Driver.h"
#include "logic/NoteTools.h"
#include "logic/Theory.h"
using namespace ui;
namespace {
tk::PNote n(double t, double d, int k, float v = .8f) { tk::PNote x {}; x.t = t; x.d = d; x.key = (float)k; x.vel = v; x.uid = tk::newUid(); return x; }
std::vector<int> keys(const nt::Notes& l) { std::vector<int> a; for (auto& x : l) a.push_back((int)x.key); return a; }
std::vector<double> times(const nt::Notes& l) { std::vector<double> a; for (auto& x : l) a.push_back(x.t); return a; }
std::vector<double> lens(const nt::Notes& l) { std::vector<double> a; for (auto& x : l) a.push_back(x.d); return a; }
const std::vector<int>& minorSteps() { return theory::scale("minor")->steps; }
}
TEST_CASE("notetools: scales and chords") {
    CHECK(theory::scales().size() >= 20); const auto& maj = theory::scale("major")->steps;
    CHECK(theory::snapKey(61, 0, maj) == 60); CHECK(theory::snapKey(61, 0, maj, 1) == 62); CHECK(theory::invertIv({ 0, 4, 7 }, 1) == std::vector<int> { 4, 7, 12 });
    CHECK(theory::degreeKey(7, 0, minorSteps()) == 72); CHECK(theory::degreeKey(-1, 0, minorSteps()) == 58); CHECK(theory::moveDegrees(60, 2, 0, minorSteps()) == 63); CHECK(theory::chordName({ 60, 63, 67, 70 }) == "Cm7");
    for (int k = 0; k < 120; k++) if (theory::inScale(k, 3, minorSteps())) CHECK(theory::moveDegrees(k, 0, 3, minorSteps()) == k);
}
TEST_CASE("notetools: quantise, swing, humanise") {
    nt::Notes a { n(26, 20, 60), n(50, 30, 62) }; a[0].step = true;
    const auto q = nt::quantize(a, 24, 1, true, true); CHECK(times(q) == std::vector<double> { 24, 48 }); CHECK(lens(q) == std::vector<double> { 24, 24 }); CHECK(a[0].t == 26); CHECK(!q[0].step); CHECK(q[0].uid == a[0].uid);
    CHECK(nt::quantize(a, 24, .5)[0].t == 25); CHECK(nt::swing({ n(24, 24, 60) }, 1)[0].t == 38);
    nt::RandomOpts o; o.seed = 5; o.time = 9; o.vel = .3; const auto r1 = nt::randomize(a, o), r2 = nt::randomize(a, o); CHECK(times(r1) == times(r2)); CHECK(r1[0].vel == r2[0].vel); for (auto& x : r1) { CHECK(x.t >= 0); CHECK(x.vel <= 1); }
    nt::Rng g(1); CHECK(g() == doctest::Approx(nt::Rng(1)()));
}
TEST_CASE("notetools: arpeggio, strum, flam, chop, glue, legato, slice") {
    const nt::Notes c { n(0, 96, 60), n(0, 96, 64), n(0, 96, 67) };
    nt::ArpOpts a; a.gate = 1; const auto arp = nt::arpeggiate(c, a); CHECK(times(arp) == std::vector<double> { 0, 24, 48, 72 }); CHECK(keys(arp) == std::vector<int> { 60, 64, 67, 60 });
    CHECK(times(nt::strum(c, 10)) == std::vector<double> { 0, 5, 10 }); CHECK(keys(nt::strum(c, 10, 1)) == std::vector<int> { 67, 64, 60 });
    CHECK(nt::flam({ n(48, 24, 60) }, 6, 2).size() == 3);
    const auto ch = nt::chop({ n(0, 96, 60) }, 24); CHECK(ch.size() == 4); std::set<int64_t> ids; for (auto& x : ch) ids.insert(x.uid); CHECK(ids.size() == 4);
    const auto g = nt::glue(ch); CHECK(times(g) == std::vector<double> { 0 }); CHECK(lens(g) == std::vector<double> { 96 });
    CHECK(lens(nt::legato({ n(0, 10, 60), n(48, 10, 62) }, 0, 0, 1, 96)) == std::vector<double> { 48, 48 });
    const auto s = nt::slice({ n(0, 96, 60) }, [](const tk::PNote&) { return std::optional<double>(24); }); CHECK(times(s) == std::vector<double> { 0, 24 }); CHECK(lens(s) == std::vector<double> { 24, 72 });
}
TEST_CASE("notetools: flips, inversion, range, transpose, lfo, claw") {
    const nt::Notes a { n(0, 24, 60), n(48, 48, 67) };
    CHECK(times(nt::flipH(a)) == std::vector<double> { 72, 0 }); CHECK(keys(nt::flipV(a)) == std::vector<int> { 67, 60 });
    auto inv = keys(nt::invertChords({ n(0, 9, 60), n(0, 9, 64), n(0, 9, 67) })); std::sort(inv.begin(), inv.end()); CHECK(inv == std::vector<int> { 64, 67, 72 });
    CHECK(keys(nt::limitRange({ n(0, 9, 90), n(0, 9, 20) }, 48, 71)) == std::vector<int> { 66, 56 }); CHECK(keys(nt::transpose({ n(0, 9, 60) }, 1, 0, 0, &minorSteps())) == std::vector<int> { 62 });
    CHECK(nt::lfo({ n(96, 9, 60) }, nt::Prop::Vel, 0, 384, 1, 0, .5)[0].vel == 1);
    const auto cl = nt::claw({ n(0, 48, 60), n(48, 48, 60) }, 96, .5); CHECK(cl[0].t == 0); CHECK(cl[1].t > 48); CHECK(cl[1].t + cl[1].d == 96);
}
TEST_CASE("notetools: steps, block span, text") {
    CHECK(nt::isStepList(nt::everySteps(2, 16))); CHECK(!nt::isStepList({ n(0, 48, 60) })); CHECK(times(nt::rotate(nt::everySteps(8, 16), -24, 384)) == std::vector<double> { 168, 360 });
    CHECK(nt::blockSpan({ n(0, 300, 60) }) == 384); CHECK(nt::blockSpan({ n(0, 90, 60) }) == 96);
    CHECK(nt::fmtPos(385) == "2:01:01"); CHECK(*nt::parsePos("2:01:01") == 385); CHECK(*nt::parseLen("1:12") == 36); CHECK(*nt::parseKey("C#5") == 61); CHECK(*nt::parseKey("Db5") == 61); CHECK(!nt::parseKey("x")); CHECK(!nt::parsePos("a:b")); CHECK(nt::noteName(60) == "C5");
    const auto st = nt::stepNote(3, .5f); CHECK((st.t == 72 && st.d == 24 && st.key == 60 && st.step && st.uid != 0)); CHECK(nt::stepIndex(st) == 3);
}
TEST_CASE("notetools: generators stay in scale, in range and are seeded") {
    for (uint32_t seed = 1; seed < 40; seed++) {
        nt::GenOpts o; o.seed = seed; o.root = 2; o.style = (int)seed % 6; o.rhythm = (int)seed % 5; o.prog = (int)seed % 8; o.bass = true; o.oct = 5;
        for (const auto& g : { nt::genMelody(o), nt::genBass(o), nt::genChords(o) }) {
            CHECK(!g.empty()); for (auto& x : g) { CHECK(theory::inScale((int)x.key, 2, minorSteps())); CHECK(x.t >= 0); CHECK(x.t < 1536); CHECK(x.d > 0); CHECK(x.t + x.d <= 1566); }
        }
    }
    nt::GenOpts o; o.seed = 7; CHECK(times(nt::genMelody(o)) == times(nt::genMelody(o))); CHECK(keys(nt::genMelody(o)) == keys(nt::genMelody(o)));
    nt::GenOpts d; d.style = 0; d.role = 0; d.bars = 2; const auto k = nt::genDrums(d); for (double s : { 0, 4, 8, 12 }) CHECK(std::any_of(k.begin(), k.end(), [s](auto& x) { return x.t == s * 24; })); CHECK(nt::isStepList(k));
    CHECK(nt::drumRole("Open Hat") == 4); CHECK(nt::drumRole("Lead") == -1); CHECK(nt::drumRole("Kick") == 0);
}
