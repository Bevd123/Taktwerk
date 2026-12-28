// Every continuous instrument parameter can be faded on a sounding note: it changes the sound, without clicks,
// and ends up where a note started with the end value is (where that is meaningful).
#include "doctest.h"
#include "tk/api.h"
#include "tk/dsp.h"
#include <algorithm>
#include <cstdio>
#include <map>
#include <string>
using namespace tk;

namespace {
struct St { std::vector<float> l, r; };
using Set = std::vector<std::pair<std::string, float>>;
constexpr double kSr = 44100;
void run(Instrument& m, St& o, int frames, int block = 128) {
    const size_t at = o.l.size(); o.l.resize(at + (size_t)frames, 0.f); o.r.resize(at + (size_t)frames, 0.f);
    for (int k = 0; k < frames;) { const int n = std::min(frames - k, block); m.render(&o.l[at + (size_t)k], &o.r[at + (size_t)k], n); k += n; }
}
double energy(const St& s, size_t a, size_t b) { double e = 0; for (size_t i = a; i < b; i++) e += (double)s.l[i] * s.l[i] + (double)s.r[i] * s.r[i]; return e / (double)(b - a); }
double rough(const St& s, size_t a, size_t b) { double m = 0; for (size_t i = std::max<size_t>(a, 2); i < b; i++) for (auto* c : { &s.l, &s.r }) m = std::max(m, (double)std::abs((*c)[i] - 2 * (*c)[i - 1] + (*c)[i - 2])); return m; }
bool finite(const St& s) { for (size_t i = 0; i < s.l.size(); i++) if (!std::isfinite(s.l[i]) || !std::isfinite(s.r[i])) return false; return true; }
/** largest sample difference relative to the peak of a */
double differs(const St& a, const St& b, size_t from) { float d = 0, p = 1e-3f; for (size_t i = from; i < a.l.size(); i++) { d = std::max({ d, std::abs(a.l[i] - b.l[i]), std::abs(a.r[i] - b.r[i]) }); p = std::max({ p, std::abs(a.l[i]), std::abs(a.r[i]) }); } return d / p; }

/** a long, plain note on which the parameter is audible */
Set base(const std::string& id, const std::string& name) {
    Set x = { { "s", 1.f }, { "a", .002f }, { "chorus", 0 }, { "drive", 0 } };
    auto add = [&](const char* n, float v) { x.push_back({ n, v }); };
    add("fType", 0); add("fCut", 2500); add("fRes", .1f);
    if (name == "d") add("s", .2f);
    if (name == "lfoRate") add("lfoPitch", 40), add("rumble", .8f);
    if (name != "fEnv") add("fEnv", name[0] == 'f' && name.size() == 2 ? .5f : 0.f);
    if (name == "lfoRate") add(id == "keys" ? "apan" : id == "drumpad" ? "width" : "lfoAmp", .6f), add("lfoCut", 1200);
    if (name == "pA" || name == "pD" || name == "pS") add("pEnv", .5f);
    if (name == "lRate") add("lPos", .5f);
    if (name == "uniDet" || name == "uniSpr") add("uni", 3), add("voices", 2);
    if (name == "subW") add("sub", .6f);
    if (name == "modAmt" || name == "fi3" || name == "pan3" || name == "ph3" || name == "co3") add("vol3", .4f);
    if (name == "modAmt") add("mod", 1);
    if (name == "percV" || name == "percD") add("perc", 1);
    if (name == "percD") add("percV", 1);
    if (name == "lesA") add("les", 2);
    if (name == "dblI" || name == "dbl") add("dbl", .7f);
    if (id == "acid") add("d", 6), add("fD", 4);
    if (id == "sampler") add("loop", 1), add("end", .8f), add("lStart", .3f);
    if (id == "drumsynth") { add("body", .8f); add("dec", 3); add("nDec", 3);
        if (name == "nFreq" || name == "nRes" || name == "noise" || name == "nDec") add("noise", .5f), add("body", .05f);
        if (name == "mFreq" || name == "metal") add("metal", .5f);
        if (name == "pEnv" || name == "pDec") add("pDec", 1), add("pEnv", 24); }
    if (id == "subbass" && (name == "punch" || name == "pDec")) add("pDec", .5f), add("punch", 24);
    if (id == "fm") { for (int k = 1; k <= 6; k++) x.push_back({ "s" + std::to_string(k), .8f }); if (name.size() >= 2 && name.back() >= '2' && name.back() <= '6') x.push_back({ std::string("l") + name.back(), .5f }); if (name == "fb" || name.back() == '6') add("alg", 0), add("l5", .6f), add("l6", .5f); }
    return x;
}
std::unique_ptr<Instrument> make(const std::string& id, const Set& set, const std::string& name, float value) {
    auto m = makeInstrument(id); REQUIRE(m); m->prepare(kSr); m->setData(m->def.data, builtinSamples());
    auto x = m->def.defaults(); for (auto& [n, v] : set) { const int i = m->def.index(n); if (i >= 0) x[(size_t)i] = v; }
    const int i = m->def.index(name); if (i >= 0) x[(size_t)i] = value;
    for (size_t k = 0; k < x.size(); k++) m->setParam((int)k, x[k], true); m->setTempo(120); m->settle(); return m;
}
float key0(const std::string& id) { return id == "drumpad" || id == "slicer" ? 60.f : 57.f; }

/** parameters that by design only shape what a note does at its start (or at its end): id or instrument.id -> reason */
const std::map<std::string, std::string> kStartOnly = {
    { "a", "attack is over" }, { "fA", "filter attack is over" }, { "pA", "envelope attack is over" }, { "a1", "attack is over" }, { "a2", "attack is over" }, { "a3", "attack is over" }, { "a4", "attack is over" }, { "a5", "attack is over" }, { "a6", "attack is over" },
    { "r", "release only" }, { "fR", "release only" }, { "rl1", "release only" }, { "rl2", "release only" }, { "rl3", "release only" }, { "rl4", "release only" }, { "rl5", "release only" }, { "rl6", "release only" },
    { "glide", "acts on the next note change" }, { "vMod", "velocity .8 is neutral" }, { "velT", "velocity .8 is neutral" }, { "acc", "only accented notes (velocity above .85)" },
    { "click", "transient of a few ms" }, { "keys.hard", "sets the attack only" }, { "pluck.noise", "6 ms attack noise" }, { "triosc.uni", "unison count for the next note" }, { "wavetable.uni", "unison count for the next note" }, { "pluck.dblI", "choice for the next note" },
    { "drumsynth.burst", "clap bursts are over after the first ms" }, { "drumpad.width", "default pads are centred mono" }, { "sampler.start", "where playback began" }, { "slicer.a", "attack is over" },
};
/** acts on the sounding note, but history keeps it from matching a fresh note: what the old value already did stays */
const std::map<std::string, std::string> kHistory = {
    { "pluck", "bright pick damp decay width tune dbl" },      // the string remembers its excitation and losses
    { "drumsynth", "freq pEnv pDec dec nDec fm" },             // one-shot: phase and envelope level
    { "keys", "decay tune honky" }, { "slicer", "d" }, { "drumpad", "decay tune" },
    { "sampler", "root tune fine lStart lXf end" },            // playback position
    { "fm", "d1 d2 d3 d4 d5 d6 l1 l2 l3 l4 l5 l6" }, { "organ", "percV percD" }, { "subbass", "punch pDec" }, { "wavetable", "pD" }, { "granular", "tune" },
};
bool listed(const std::map<std::string, std::string>& m, const std::string& id, const std::string& p) { const auto i = m.find(id); return i != m.end() && (" " + i->second + " ").find(" " + p + " ") != std::string::npos; }
}

TEST_CASE("livesynth: every continuous parameter fades on a sounding note") {
    const int lead = 4096, sweep = 8192, tail = 22016, n = lead + sweep + tail;
    int live = 0, atStart = 0, inst = 0;
    for (auto& [id, d] : Defs::get().instruments) {
        inst++;
        for (const ParamDef& p : d.params) {
            if (!p.options.empty() || p.id == "mono") continue;
            const Set x = base(id, p.id);
            float from = p.denorm(.25f), to = p.denorm(.75f);
            if (p.id == "level") from = -12, to = 0;
            if (p.id == "start") from = 0, to = .2f;
            if (p.id == "lStart") from = .1f, to = .5f;
            if (p.id == "end") from = .9f, to = .6f;
            if (p.id == "pDec") from = .6f * p.max, to = p.max;   // the punch must still be running when the sweep starts
            auto a = make(id, x, p.id, from), same = make(id, x, p.id, from), end = make(id, x, p.id, to);
            for (auto* m : { a.get(), same.get(), end.get() }) m->noteOn({ 1, key0(id), .8f });
            St s, u, e; run(*a, s, lead); run(*same, u, n); run(*end, e, n);
            const int i = d.index(p.id); REQUIRE(i >= 0);
            for (int k = 0; k < sweep; k += 128) { a->setParam(i, p.denorm(p.norm(from) + (float)(k + 128) / sweep * (p.norm(to) - p.norm(from))), false); run(*a, s, 128); }
            run(*a, s, tail);
            INFO(id << " " << p.id); CHECK(finite(s));
            const double change = differs(u, s, (size_t)lead);
            if (change < 1e-4) {
                atStart++; const bool known = kStartOnly.count(p.id) || kStartOnly.count(id + "." + p.id);
                if (!known) std::printf("[live] no effect: %s.%s\n", id.c_str(), p.id.c_str());
                CHECK(known); continue;
            }
            live++;
            // no step: not rougher than the roughest of the two settings
            const double ref = std::max({ rough(u, (size_t)lead, (size_t)n), rough(e, (size_t)lead, (size_t)n), 2e-3 });
            const double ratio = rough(s, (size_t)lead, (size_t)n) / ref;
            if (ratio > 2) std::printf("[live] rough %s.%s ratio %.1f\n", id.c_str(), p.id.c_str(), ratio);
            CHECK(ratio < 4);
            // level of the last quarter second against a note that had the end value all along
            const size_t a0 = (size_t)(n - 11008), a1 = (size_t)n; const double want = energy(e, a0, a1), got = energy(s, a0, a1);
            if (!listed(kHistory, id, p.id) && p.id != "d" && want > 1e-7) {   // a changed decay keeps the level already reached
                const double db = 10 * std::log10((got + 1e-12) / (want + 1e-12));
                if (std::abs(db) > 1.5) std::printf("[live] steady %s.%s %+.1f dB\n", id.c_str(), p.id.c_str(), db);
                CHECK(std::abs(db) < 3);
            }
        }
    }
    CHECK(inst == 14);
    std::printf("[live] %d parameters act on a sounding note, %d only at its start or end\n", live, atStart);
}

TEST_CASE("livesynth: switches on a sounding note crossfade") {
    const std::pair<const char*, const char*> list[] = { { "supersaw", "fType" }, { "supersaw", "voices" }, { "supersaw", "shape" }, { "acid", "wave" }, { "subbass", "shape" },
        { "triosc", "w1" }, { "wavetable", "table" }, { "organ", "perc" }, { "fm", "fb" } };
    for (auto [id, name] : list) {
        CAPTURE(std::string(id)); CAPTURE(std::string(name));
        Set x = base(id, name); if (std::string(name) == "perc") x.push_back({ "perc", 1 }), x.push_back({ "percD", 2 }), x.push_back({ "percV", 1 });
        auto probe = make(id, x, name, 0); const int i = probe->def.index(name); REQUIRE(i >= 0); const ParamDef& p = probe->def.params[(size_t)i];
        const float from = std::string(name) == "perc" ? 1.f : p.min, to = p.options.empty() ? p.max : std::string(id) == "supersaw" && std::string(name) == "fType" ? 2.f : (float)p.options.size() - 1;
        auto a = make(id, x, name, from), same = make(id, x, name, from), end = make(id, x, name, to);
        for (auto* m : { a.get(), same.get(), end.get() }) m->noteOn({ 1, 57, .8f });
        St s, u, e; run(*a, s, 4096); run(*same, u, 16384); run(*end, e, 16384); a->setParam(i, to, false); run(*a, s, 12288);
        CHECK(differs(u, s, 5000) > .01);
        CHECK(rough(s, 4096, 6000) < 2.5 * std::max({ rough(u, 4096, 16384), rough(e, 4096, 16384), 2e-3 }));
    }
}

TEST_CASE("livesynth: fades do not depend on the block size") {
    for (auto& [id, d] : Defs::get().instruments) {
        auto play = [&, id = id](int block) {
            auto m = make(id, base(id, ""), "", 0); St s; m->noteOn({ 1, key0(id), .9f }); run(*m, s, 2048, block);
            for (size_t i = 0; i < d.params.size(); i++) if (d.params[i].id != "level" && d.params[i].id != "mono") m->setParam((int)i, d.params[i].denorm(.7f), false);
            run(*m, s, 8192, block);
            for (size_t i = 0; i < d.params.size(); i++) if (d.params[i].id != "level" && d.params[i].id != "mono") m->setParam((int)i, d.params[i].denorm(.3f), false);
            run(*m, s, 8192, block); return s;
        };
        const St a = play(128); CAPTURE(std::string(id)); CHECK(finite(a));
        for (int block : { 1, 37 }) { CAPTURE(block); const St b = play(block); CHECK(differs(a, b, 0) <= 1e-3); }
    }
}
