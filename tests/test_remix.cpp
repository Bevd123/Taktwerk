// Remix edits, judged by what comes out of renderOffline and by invariants over random edit sequences.
#include "doctest.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <set>
#include "tk/engine.h"
#include "tk/ops.h"
#include "tk/remix.h"
using namespace tk; using V = std::vector<int64_t>;
namespace {
constexpr double kBar = 4 * kPPQ, kSr = 44100;
/** tones and a little noise, so that every place in the file is different */
SamplePtr song(const char* id, double sec, unsigned seed = 1) {
    auto s = std::make_shared<Sample>(); s->id = id; s->name = "Lied"; std::mt19937 r(seed);
    for (int i = 0; i < (int)(sec * kSr); i++) { const double t = i / kSr, n = (double)(r() % 2001) / 1000 - 1; s->ch[0].push_back((float)(.2 * std::sin(6.283185307 * 220 * t) + .1 * std::sin(6.283185307 * (500 + 37 * t) * t) + .03 * n)); s->ch[1].push_back((float)(.2 * std::sin(6.283185307 * 330 * t) + .02 * n)); }
    return s;
}
Project base(double tempo = 120) { Project p = *Project::empty(); p.tempo = tempo; p.clips.clear(); p.samples["song"] = song("song", 20); PSong g; g.bpm = 120; p.songs["song"] = g; return p; }
PClip audio(const std::string& sample, double t, double d, int track = 0) { PClip c {}; c.type = PClip::Audio; c.ref = -1; c.sample = sample; c.t = t; c.d = d; c.track = track; c.gain = 1; c.rate = 1; c.uid = newUid(); return c; }
Audio render(const Project& p) { RenderOptions o; o.tail = 0; o.workers = 0; o.to = 4 * kBar; return renderOffline(std::make_shared<Project>(p), o); }
double rms(const std::vector<float>& a, size_t i, size_t n) { double s = 0; for (size_t k = i; k < i + n && k < a.size(); k++) s += (double)a[k] * a[k]; return std::sqrt(s / (double)n); }
/** difference of two renderings in dB below the first */
double diffDb(const Audio& a, const Audio& b) {
    double d = 0, s = 0; for (size_t i = 0; i < std::max(a.l.size(), b.l.size()); i++) { const float x = i < a.l.size() ? a.l[i] : 0, y = i < b.l.size() ? b.l[i] : 0, u = i < a.r.size() ? a.r[i] : 0, v = i < b.r.size() ? b.r[i] : 0; d += (x - y) * (x - y) + (u - v) * (u - v); s += x * x + u * u; }
    if (getenv("DBG")) { double mx = 0; size_t at = 0; int first = -1, last = 0; for (size_t i = 0; i < std::min(a.l.size(), b.l.size()); i++) { const double e = std::abs(a.l[i] - b.l[i]); if (e > mx) { mx = e; at = i; } if (e > 1e-4) { if (first < 0) first = (int)i; last = (int)i; } } std::printf("   max %.5f at %zu (%.2f ticks), >1e-4 from %d to %d\n", mx, at, at / 229.6875, first, last); for (size_t i = at > 2 ? at - 2 : 0; i < at + 4 && i < a.l.size(); i++) std::printf("      %zu: %.5f %.5f\n", i, a.l[i], b.l[i]); }
    return 10 * std::log10(d / std::max(1e-20, s) + 1e-20);
}
double levelErrorDb(const Audio& a, const Audio& b) { double m = 0; for (size_t i = 0; i + 4410 <= a.l.size() && i + 4410 <= b.l.size(); i += 4410) { const double x = rms(a.l, i, 4410), y = rms(b.l, i, 4410); if (x > .01) m = std::max(m, std::abs(20 * std::log10(y / x))); } return m; }
/** largest second difference: a click stands out of it */
double edge(const Audio& a) { double m = 0; for (size_t i = 2; i < a.l.size(); i++) m = std::max(m, (double)std::abs(a.l[i] - 2 * a.l[i - 1] + a.l[i - 2])); return m; }
const PAutoPoint pt(double t, float v, float c = 0, bool hold = false, bool smooth = false) { return { t, v, c, hold, smooth }; }

/* ---------- invariants ---------- */
void check(const Project& p) {
    std::set<int64_t> ids;
    for (const auto& c : p.clips) {
        CHECK(ids.insert(c.uid).second); CHECK(c.t >= -1e-6); CHECK(c.d >= remix::kMinTicks - 1e-3); CHECK(std::isfinite(c.off)); CHECK(c.fadeIn >= 0); CHECK(c.fadeOut >= 0); CHECK(c.track >= 0); CHECK(c.track < (int)p.tracks.size());
        if (c.type != PClip::Audio) continue;
        CHECK(p.sample(c.sample) != nullptr); CHECK(c.insert >= 0); CHECK(c.insert < (int)p.inserts.size());
        for (const auto& e : c.env) if (e.param.rfind("tx:", 0) != 0) for (size_t i = 0; i < e.pts.size(); i++) { CHECK(std::isfinite(e.pts[i].v)); CHECK(e.pts[i].v >= -1e-4f); CHECK(e.pts[i].v <= 1.0001f); if (i) CHECK(e.pts[i].t >= e.pts[i - 1].t - 1e-9); }
    }
    int overlaps = 0; for (size_t i = 0; i < p.clips.size(); i++) for (size_t k = i + 1; k < p.clips.size(); k++) { const auto &a = p.clips[i], &b = p.clips[k]; overlaps += a.track == b.track && a.t < b.t + b.d - 1e-3 && b.t < a.t + a.d - 1e-3; }
    CHECK(overlaps == 0);
    for (const auto& c : p.clips) { const auto m = remix::members(p, c.uid); CHECK(std::find(m.begin(), m.end(), c.uid) != m.end()); if (c.group.empty()) CHECK(m.size() == 1); else for (auto u : m) for (const auto& o : p.clips) if (o.uid == u) CHECK(o.group == c.group); }
}
}

/** the pieces of a cut: end and start equal to the last bit, same place in the song, same curve values, no fades of their own */
static void meets(const Project& p) {
    int joints = 0;
    for (const auto& a : p.clips) for (const auto& b : p.clips) {
        if (a.type != PClip::Audio || b.type != PClip::Audio || a.track != b.track || std::abs(a.t + a.d - b.t) > 1e-3) continue;
        joints++; CHECK(a.t + a.d == b.t); CHECK(std::abs(clipSource(p, a, a.d) - clipSource(p, b, 0)) < 1e-8);
        for (const auto& d : clipParams()) CHECK(std::abs(envReal(a, d.id, a.d) - envReal(b, d.id, 0)) <= (d.max - d.min) * 1e-6f);
        CHECK((a.fadeOut == 0 || a.fadeOut > 1)); CHECK((b.fadeIn == 0 || b.fadeIn > 1));
    }
    CHECK(joints == 3);
}
TEST_CASE("cut is inaudible") {
    struct Case { const char* name; void (*set)(Project&, PClip&); };
    const Case cases[] = {
        { "plain", [](Project&, PClip&) {} },
        { "offset and fades across the cuts", [](Project&, PClip& c) { c.off = 112; c.fadeIn = 300; c.fadeOut = 400; c.fadeShape = 1; } },
        { "overlapping fades", [](Project&, PClip& c) { c.fadeIn = 600; c.fadeOut = 600; } },
        { "reversed", [](Project&, PClip& c) { c.reverse = true; c.off = 64; } },
        { "stretched", [](Project&, PClip& c) { c.stretch = true; c.rate = 1.25f; } },
        { "rate and pitch", [](Project&, PClip& c) { c.rate = 1.5f; c.pitch = 3; } },
        { "gain and pan curves", [](Project&, PClip& c) {
            c.env = { { "gain", { pt(0, .8f, .7f), pt(400, .5f, -.5f, false, true), pt(800, .85f, 0, true), pt(1000, .7f), pt(1536, .83f) } }, { "pan", { pt(0, 0.f, 0, false, true), pt(1536, 1.f) } }, }; } },
        { "warp, record player", [](Project&, PClip& c) { c.warp = true; c.keepPitch = false; c.off = 192; } },
        { "speed curve, record player", [](Project&, PClip& c) { c.keepPitch = false; c.env = { { "speed", { pt(0, .5f), pt(600, .5f, .3f), pt(1536, .65f) } } }; } },
        { "tempo automation", [](Project& p, PClip&) { const int a = ops::addAuto(p, "tempo", 1536); p.autos[(size_t)a].pts = { pt(0, (120 - 20) / 280.f), pt(1536, (140 - 20) / 280.f) }; PClip k {}; k.type = PClip::Auto; k.track = 5; k.ref = a; k.t = 0; k.d = 1536; k.uid = newUid(); p.clips.push_back(k); } },
    };
    for (const auto& k : cases) {
        CAPTURE(std::string(k.name)); Project p = base(); p.clips.push_back(audio("song", 0, 4 * kBar)); const auto u = p.clips[0].uid; k.set(p, p.clips[0]);
        const auto before = render(p); const auto made = remix::cut(p, u, { 192, 768, 1008 });
        if (getenv("DBG")) { Audio a = before, b = render(p); for (size_t s : { (size_t)44100, (size_t)176400, (size_t)231525 }) { double best = 1e9, bd = 0; for (double d = -3; d <= 3; d += .02) { double e = 0; for (size_t i = s + 300; i < s + 4300; i++) { const double x = i + d; const size_t j = (size_t)x; const double y = a.l[j] + (x - j) * (a.l[j + 1] - a.l[j]); e += (y - b.l[i]) * (y - b.l[i]); } if (e < best) { best = e; bd = d; } } std::printf("   after %zu: best shift %.2f, rest %.5f\n", s, bd, std::sqrt(best / 4000)); } } CHECK(made.size() == 3); check(p); const auto after = render(p);
        const double db = diffDb(before, after); std::printf("cut %-34s difference %7.1f dB, level %.3f dB\n", k.name, db, levelErrorDb(before, after));
        CHECK(rms(before.l, 0, before.l.size()) > .02); CHECK(db < -80); meets(p);
    }
}
TEST_CASE("cut where a stretcher restarts: same level, no click") {
    for (const bool warp : { true, false }) {
        CAPTURE(warp); Project p = base(warp ? 132 : 120); p.clips.push_back(audio("song", 0, 4 * kBar));
        if (warp) p.clips[0].warp = true; else p.clips[0].env = { { "speed", { pt(0, .55f), pt(1536, .6f) } } };
        const auto before = render(p); remix::cut(p, p.clips[0].uid, { kBar, 2 * kBar + 96 }); check(p); const auto after = render(p);
        std::printf("cut stretcher warp=%d: difference %.1f dB, level %.3f dB, edge %.4f / %.4f\n", warp, diffDb(before, after), levelErrorDb(before, after), edge(before), edge(after));
        CHECK(levelErrorDb(before, after) < 1); CHECK(edge(after) < edge(before) * 1.3 + .005);
    }
}
TEST_CASE("cut where the clip's filters restart: same level, no click") {
    Project p = base(); p.clips.push_back(audio("song", 0, 4 * kBar)); p.clips[0].env = { { "eqL", { pt(100, .77f, -.6f), pt(1400, .1f) } }, { "filter", { pt(0, .5f), pt(700, .2f, .4f), pt(1536, .5f) } } };
    const auto before = render(p); remix::cut(p, p.clips[0].uid, { 192, 768, 1008 }); check(p); const auto after = render(p);
    std::printf("cut eq/filter curves: difference %.1f dB, level %.3f dB, edge %.4f / %.4f\n", diffDb(before, after), levelErrorDb(before, after), edge(before), edge(after));
    CHECK(levelErrorDb(before, after) < 1); CHECK(edge(after) < edge(before) * 1.3 + .005);
}
TEST_CASE("transition records stay on the clip that keeps the uid") {
    Project p = base(); p.clips.push_back(audio("song", 0, 4 * kBar)); const PEnv rec { "tx:k:a", { pt(5000, 7.f), pt(-3, -2.f) } }; p.clips[0].env = { rec }; const auto u = p.clips[0].uid;
    auto holders = [&](const Project& q) { V o; for (const auto& c : q.clips) for (const auto& e : c.env) { CHECK(e == rec); o.push_back(c.uid); } return o; };
    Project a = p; remix::cut(a, u, { 192, 768 }); CHECK(holders(a) == V { u });
    Project b = p; remix::stutter(b, u, 0, kBar, 96); CHECK(holders(b) == V { u });
    Project c = p; remix::repeat(c, u, kBar, 2 * kBar, 3); CHECK(holders(c) == V { u });
    Project d = p; remix::duplicateGroup(d, u, 4 * kBar); CHECK(holders(d) == V { u });
}
TEST_CASE("cutGrid cuts on the project grid, all stems alike") {
    Project p = base(); p.clips.push_back(audio("song", 48, 3 * kBar, 0)); p.clips.push_back(audio("song", 48, 3 * kBar, 1)); remix::group(p, { p.clips[0].uid, p.clips[1].uid });
    const auto made = remix::cutGrid(p, p.clips[0].uid, kBar); CHECK(made.size() == 6); CHECK(p.clips.size() == 8); check(p); CHECK(remix::members(p, made[0]).size() == 8);
    for (const auto& c : p.clips) CHECK((c.t == 48 || std::fmod(c.t, kBar) == 0));
    remix::ungroup(p, made[0]); CHECK(remix::members(p, made[0]).size() == 1);
}
TEST_CASE("beat tricks: right content, same length, no clicks, other tracks untouched") {
    Project p0 = base(); p0.clips.push_back(audio("song", 0, 4 * kBar, 0)); p0.clips.push_back(audio("song", 0, kBar, 3)); const auto u = p0.clips[0].uid; const auto other = p0.clips[1];
    Project solo = p0; solo.clips.pop_back(); const auto orig = render(solo); const auto limit = edge(orig) * 1.3 + .005;
    const size_t beat = 22050, fade = 200;
    auto same = [&](const Audio& a, size_t at, size_t from, size_t n) { double m = 0; for (size_t i = fade; i + fade < n; i++) m = std::max(m, (double)std::abs(a.l[at + i] - orig.l[from + i])); return m; };
    auto run = [&](const char* name, auto&& op, auto&& verify) {
        CAPTURE(name); Project p = p0; const V made = op(p); CHECK_FALSE(made.empty()); check(p);
        CHECK(std::find(p.clips.begin(), p.clips.end(), other) != p.clips.end());
        std::erase_if(p.clips, [](const PClip& c) { return c.track == 3; }); const auto a = render(p);
        std::printf("%-12s edge %.4f (source %.4f)\n", name, edge(a), edge(orig)); CHECK(edge(a) < limit); verify(p, a);
    };
    run("stutter", [&](Project& p) { return remix::stutter(p, u, kBar, 2 * kBar, 48); }, [&](const Project& p, const Audio& a) { CHECK(p.songLen() == 4 * kBar); for (int k = 0; k < 8; k++) CHECK(same(a, 4 * beat + (size_t)k * beat / 2, 4 * beat, beat / 2) < 1e-4); CHECK(same(a, 0, 0, 4 * beat) < 1e-4); CHECK(same(a, 8 * beat, 8 * beat, 8 * beat) < 1e-4); });
    run("reverse", [&](Project& p) { return remix::reverseRange(p, u, kBar, 2 * kBar); }, [&](const Project& p, const Audio& a) { CHECK(p.songLen() == 4 * kBar); double m = 0; for (size_t i = fade; i + fade < 4 * beat; i++) m = std::max(m, (double)std::abs(a.l[4 * beat + i] - orig.l[8 * beat - 1 - i])); CHECK(m < 2e-3); CHECK(same(a, 8 * beat, 8 * beat, 8 * beat) < 1e-4); });
    run("shuffle", [&](Project& p) { return remix::shuffle(p, u, 0, 2 * kBar, 96, 7); }, [&](const Project&, const Audio& a) {
        std::vector<int> from; for (int j = 0; j < 8; j++) for (int i = 0; i < 8; i++) if (same(a, (size_t)j * beat, (size_t)i * beat, beat) < 1e-4) from.push_back(i);
        REQUIRE(from.size() == 8); CHECK(from[0] == 0); CHECK(std::set<int>(from.begin(), from.end()).size() == 8); int moved = 0; for (int j = 1; j < 8; j++) { CHECK(from[(size_t)j] != from[(size_t)j - 1] + 1); moved += from[(size_t)j] != j; } CHECK(moved > 0); });
    run("repeat", [&](Project& p) { return remix::repeat(p, u, kBar, kBar + 192, 3); }, [&](const Project& p, const Audio&) { double e = 0; for (auto& c : p.clips) e = std::max(e, c.t + c.d); CHECK(e == 4 * kBar + 384); });
    run("remove", [&](Project& p) { return remix::removeRange(p, u, kBar, 2 * kBar, false); }, [&](const Project&, const Audio& a) { CHECK(rms(a.l, 4 * beat + fade, 4 * beat - 2 * fade) < 1e-5); CHECK(same(a, 8 * beat, 8 * beat, 8 * beat) < 1e-4); });
    run("close gap", [&](Project& p) { return remix::removeRange(p, u, kBar, 2 * kBar, true); }, [&](const Project& p, const Audio& a) { double e = 0; for (auto& c : p.clips) e = std::max(e, c.t + c.d); CHECK(e == 3 * kBar); CHECK(same(a, 4 * beat, 8 * beat, 8 * beat) < 1e-4); });
    Project p = p0; CHECK(remix::shuffle(p, u, 0, 192, 96, 1).empty()); CHECK(remix::stutter(p, u, 5 * kBar, 6 * kBar, 24).empty()); CHECK(remix::cut(p, u, { -5, 0, 4 * kBar }).empty()); CHECK(p == p0);
    Project q = p0; CHECK(remix::shuffle(q, u, 0, 2 * kBar, 96, 7).size() == 8); Project q2 = p0; remix::shuffle(q2, u, 0, 2 * kBar, 96, 7); for (size_t i = 0; i < q.clips.size(); i++) { CHECK(q.clips[i].t == q2.clips[i].t); CHECK(q.clips[i].off == q2.clips[i].off); }
}
TEST_CASE("parts sum to the original; keepOnly, move and duplicate keep the group") {
    Project p = base(); auto s = p.samples["song"]; st::Parts parts; std::shared_ptr<Sample> x[4]; std::mt19937 r(5);
    for (auto& q : x) { q = std::make_shared<Sample>(*s); for (auto& ch : q->ch) for (auto& v : ch) v = 0; }
    for (int c = 0; c < 2; c++) for (size_t i = 0; i < s->ch[c].size(); i++) { const float v = s->ch[c][i], a = v * .5f, b = v * .25f; x[0]->ch[c][i] = a; x[1]->ch[c][i] = b; x[2]->ch[c][i] = v - a - b; }
    parts.drums = x[0]; parts.bass = x[1]; parts.voice = x[2]; parts.rest = x[3];       // rest is silent
    const int ins = ops::addInsert(p); p.inserts[(size_t)ins].eqL = -6; p.inserts[(size_t)ins].vol = .6f;
    p.clips.push_back(audio("song", 0, 4 * kBar, 1)); p.clips[0].insert = ins; p.clips[0].fadeOut = 200; p.clips[0].env = { { "filter", { pt(0, .5f), pt(1536, .2f) } } }; p.clips.push_back(audio("song", 0, kBar, 2));
    const auto before = render(p); const auto made = remix::toParts(p, p.clips[0].uid, parts); REQUIRE(made.size() == 3); check(p);
    const auto after = render(p); std::printf("toParts: difference %.1f dB\n", diffDb(before, after)); CHECK(diffDb(before, after) < -80);
    std::set<int> inserts, tracks;
    for (auto u : made) for (auto& c : p.clips) if (c.uid == u) { inserts.insert(c.insert); tracks.insert(c.track); CHECK(c.insert != ins); CHECK(p.inserts[(size_t)c.insert].sends.count(ins) == 1); CHECK(p.songs.count(c.sample) == 1); CHECK_FALSE(c.color.empty()); CHECK(c.fadeOut == 200); CHECK(c.env.size() == 1); }
    CHECK(inserts.size() == 3); CHECK(tracks == std::set<int> { 1, 3, 4 }); CHECK(remix::members(p, made[0]).size() == 3);
    remix::keepOnly(p, made[0]); int muted = 0; for (auto u : made) for (auto& c : p.clips) if (c.uid == u) muted += c.mute; CHECK(muted == 2); remix::unmuteGroup(p, made[1]);
    CHECK_FALSE(remix::moveGroup(p, made[0], 0, -1)); CHECK(remix::moveGroup(p, made[0], 4 * kBar, 0)); check(p);
    const auto copy = remix::duplicateGroup(p, made[0], 8 * kBar); CHECK(copy.size() == 3); check(p); CHECK(remix::members(p, copy[0]).size() == 3);
}
TEST_CASE("slices play the clip again through the slicer") {
    Project p = base(); p.clips.push_back(audio("song", 0, 2 * kBar)); const auto before = render(p); const auto made = remix::toSlicer(p, p.clips[0].uid, 96); REQUIRE(made.size() == 1); check(p);
    CHECK(p.patterns.back().notes.back().size() == 8); const auto after = render(p);
    double sb = 0, sa = 0, ab = 0; for (size_t i = 2000; i < 170000; i++) { sb += (double)before.l[i] * before.l[i]; sa += (double)after.l[i] * after.l[i]; ab += (double)before.l[i] * after.l[i]; }
    std::printf("slicer: correlation %.3f, level %.1f dB\n", ab / std::sqrt(sa * sb + 1e-20), 10 * std::log10(sa / sb + 1e-20)); CHECK(ab / std::sqrt(sa * sb + 1e-20) > .9); CHECK(std::abs(10 * std::log10(sa / sb)) < 1);
}
TEST_CASE("random edits keep the project sound") {
    for (unsigned seed = 0; seed < 60; seed++) {
        CAPTURE(seed); std::mt19937 r(seed); auto n = [&](int k) { return (int)(r() % (unsigned)k); }; auto f = [&] { return (float)n(1001) / 1000; };
        Project p = base(n(2) ? 120 : 97.3); const int stems = 1 + n(3);
        for (int k = 0; k < stems; k++) p.clips.push_back(audio("song", 24.0 * n(3), 4 * kBar, k));
        for (auto& c : p.clips) { if (!n(4)) c.env.push_back({ "tx:k:a", { pt(5000, 7.f), pt(-3, -2.f) } }); c.fadeIn = n(2) ? n(900) : 0; c.fadeOut = n(2) ? n(900) : 0; c.off = n(200); c.reverse = !n(5); c.warp = !n(4); c.stretch = !n(5); c.rate = n(2) ? 1.f : .5f + f();
            if (n(2)) c.env.push_back({ "gain", { pt(n(300), f(), f() * 2 - 1, !n(5), !n(3)), pt(400 + n(300), f(), f() * 2 - 1), pt(900 + n(900), f()) } }); if (!n(4)) c.env.push_back({ "speed", { pt(0, f()), pt(800, f()) } }); }
        if (stems > 1) { V ids; for (auto& c : p.clips) ids.push_back(c.uid); remix::group(p, ids); }
        for (int step = 0; step < 8 && !p.clips.empty() && p.clips.size() < 150; step++) {
            const auto u = p.clips[(size_t)n((int)p.clips.size())].uid; double a = 24.0 * n(64) + (n(4) ? 0 : f()), b = a + 24.0 * (1 + n(16)); const double grid = 12.0 * (1 + n(8)); const int what = n(10); CAPTURE(step); CAPTURE(what);
            const Project old = p;
            switch (what) {
                case 0: remix::cut(p, u, { a, b, a + .3 }); break; case 1: remix::cutGrid(p, u, grid * 8); break; case 2: remix::stutter(p, u, a, b, grid); break; case 3: remix::reverseRange(p, u, a, b); break;
                case 4: remix::shuffle(p, u, a, b, grid, seed + (unsigned)step); break; case 5: remix::repeat(p, u, a, b, 2 + n(3)); break; case 6: remix::removeRange(p, u, a, b, false); break; case 7: remix::removeRange(p, u, a, b, true); break;
                case 8: remix::moveGroup(p, u, 24.0 * (n(9) - 4), n(3) - 1); break; default: remix::duplicateGroup(p, u, a * 3); break;
            }
            check(p);
            if (getenv("DBG")) for (size_t i = 0; i < p.clips.size(); i++) for (size_t k = i + 1; k < p.clips.size(); k++) { const auto &x = p.clips[i], &y = p.clips[k]; if (x.track == y.track && x.t < y.t + y.d - 1e-3 && y.t < x.t + x.d - 1e-3) { std::printf("seed %u step %d what %d a %f b %f grid %f: overlap tr %d [%f %f] [%f %f] stems %d\n", seed, step, what, a, b, grid, x.track, x.t, x.t + x.d, y.t, y.t + y.d, stems); std::exit(1); } }
            auto last = [](const Project& q) { double e = 0; for (const auto& c : q.clips) e = std::max(e, c.t + c.d); return e; };
            if (what == 2 || what == 3 || what == 4 || what == 6) CHECK(last(p) <= std::max(last(old), b) + 1e-6);
        }
    }
}
