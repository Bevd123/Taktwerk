#include "tk/synth.h"
namespace tk {
static constexpr float kTop = 16000;     // same filter ceiling as the web version
SynthBase::SynthBase(const ModuleDef& d, float t, int maxPoly) : Instrument(d), voices((size_t)maxPoly + 8), trim(t), poly(maxPoly) {
    stdWave(0);   // builds the shared tables here, never on the audio thread
    I = { p("a"), p("d"), p("s"), p("r"), p("fType"), p("fCut"), p("fRes"), p("fEnv"), p("fKey"), p("fA"), p("fD"), p("fS"), p("fR"), p("lfoShape"), p("lfoRate"), p("lfoPitch"), p("lfoCut"), p("lfoAmp"), p("mono"), p("glide"), p("drive"), p("chorus"), p("level") };
}
void SynthBase::prepare(double s) {
    sr = s; for (auto& x : voices) x = {}; faded = false; counter = 0; last = -1; grid = 0; tailLeft = 0; tailLen = (int64_t)(.08 * s); lfo.ph = 0; cl[0].ph = cl[1].ph = 0;
    const double cs = s / kChunk; for (auto* q : { &sCut, &sRes, &sPitch, &sAmp, &sLfoCut, &sSus, &sFEnv, &sFSus, &sKey }) q->time(.012, cs); for (auto* q : { &sLevel, &sDry, &sPre, &sWet, &sCh }) q->time(.012, s);
    for (auto& c : ch) c.prepare((int)(.03 * s)); chHp.reset(); chHp.set(Svf::HP, 180, 1, 0, s); for (int c = 0; c < 2; c++) { osU[c].reset(); osD[c].reset(); }
    sPitch.snap(pitchTarget); prepared(); for (size_t i = 0; i < v.size(); i++) setParam((int)i, v[i], true);
}
void SynthBase::setParam(int i, float x, bool now) {
    if (!now && v[(size_t)i] != x) faded = true;
    v[(size_t)i] = x; auto go = [&](Smooth& q, float t) { now ? q.snap(t) : q.set(t); };
    if (i == I.fCut) go(sCut, std::log2(std::max(16.f, x))); else if (i == I.fRes) go(sRes, x); else if (i == I.level) go(sLevel, dbGain(x) * trim); else if (i == I.lfoAmp) go(sAmp, x); else if (i == I.lfoCut) go(sLfoCut, x); else if (i == I.chorus) go(sCh, x * .8f);
    else if (i == I.drive) { const float k = 1 + x * x * 24; go(sPre, k); go(sWet, x > 0 ? 1.15f / std::pow(k, .1f) : 0); go(sDry, x > 0 ? 0.f : 1.f); }
    else if (i == I.s) go(sSus, x); else if (i == I.fEnv) go(sFEnv, x); else if (i == I.fS) go(sFSus, x); else if (i == I.fKey) go(sKey, x); else if (i == I.d || i == I.r || i == I.fD || i == I.fR) timesChanged = true;
    if (I.level < 0) sLevel.snap(trim); if (I.drive < 0) { sDry.snap(1); sWet.snap(0); }
    paramChanged(i);
}
/** Frees voices that have died away. Their rest is still rendered up to the end of the control chunk, unless a note event
 *  comes first: both places are the same for every block size. */
void SynthBase::purge() { for (auto& x : voices) if (x.done) x.used = x.done = false; }
void SynthBase::noteOn(const Note& n) {
    purge();
    const int mode = (int)par(I.mono); const float gl = par(I.glide), lf = std::log2(keyFreq(n.key) * cents(n.fine)); const bool held = last >= 0 && voices[(size_t)last].used && voices[(size_t)last].held && !voices[(size_t)last].dying;
    tailLeft = tailLen;
    auto ramp = [&](SynthVoice& x, float from, float to, double sec) { x.lf = from; x.lfTo = to; x.lfLeft = std::max(1, (int)(sec * sr)); x.lfInc = (to - from) / x.lfLeft; x.fresh = true; };
    if (mode == 2 && held) {   // legato: same voice, new pitch
        auto& x = voices[(size_t)last]; x.id = n.id; x.key = n.key; x.vel = n.vel; x.gateLeft = -1; x.amp.resume(x.amp.pk); x.fenv.resume(x.fenv.pk); ramp(x, x.lf, lf, gl > 0 ? gl : .004); lastLf = lf; counter++; startVoice(last, true); return;
    }
    if (mode) { for (auto& x : voices) if (x.used && !x.dying) { x.dying = true; x.held = false; x.amp.kill(sr); } }
    else { int live = 0; size_t old = 0; int64_t o = INT64_MAX; for (size_t i = 0; i < voices.size(); i++) if (voices[i].used && !voices[i].dying) { live++; if (voices[i].order < o) { o = voices[i].order; old = i; } } if (live >= poly) { voices[old].dying = true; voices[old].held = false; voices[old].amp.kill(sr); } }
    size_t slot = voices.size(); int64_t o = INT64_MAX; for (size_t i = 0; i < voices.size(); i++) if (!voices[i].used) { slot = i; break; }
    if (slot == voices.size()) for (size_t i = 0; i < voices.size(); i++) if (voices[i].order < o) { o = voices[i].order; slot = i; }
    counter++; auto& x = voices[slot]; const bool glide = gl > .001f && last >= 0 && (mode != 2 || held); const float from = last >= 0 && voices[(size_t)last].used ? voices[(size_t)last].lf : lastLf;
    x = {}; x.used = x.held = true; x.id = n.id; x.order = counter; x.key = n.key; x.vel = n.vel; x.pan = n.pan; x.velGain = std::pow(std::max(n.vel, .01f) / .8f, 1.4f); if (glide) ramp(x, from, lf, gl); else { x.lf = x.lfTo = lf; }
    float longest = 0; x.own = ownEnvelope(longest); if (x.own) x.amp.start(.0012, 1, 1, .005, sr); else x.amp.start(std::max(par(I.a, .002f), .0015f), par(I.d, .1f), par(I.s, 1), par(I.r, .05f), sr);
    x.fType = I.fCut < 0 ? 5 : (int)par(I.fType); if (x.fType < 5) {
        x.fenv.start(par(I.fA), par(I.fD), par(I.fS), par(I.fR), sr); x.f[0].reset(); x.f[1].reset();
    }
    last = (int)slot; lastLf = lf; startVoice((int)slot, false);
}
void SynthBase::noteOff(int64_t id) {
    purge();
    for (size_t i = 0; i < voices.size(); i++) { auto& x = voices[i]; if (!x.used || !x.held || x.dying || x.id != id) continue; x.held = false; float r = 0; x.fenv.release(); if (x.own && ownEnvelope(r)) x.gateLeft = x.gateLen = gateFrames(r); else x.amp.release(); releaseVoice((int)i); }
}
int SynthBase::gateFrames(float release) const { return (int)((release * 1.5 + .012) * sr); }
void SynthBase::kill(int64_t id) { purge(); for (auto& x : voices) if (x.used && !x.dying && (id < 0 || x.id == id)) { x.dying = true; x.held = false; x.amp.kill(sr); } }
void SynthBase::slide(float key, double sec) { purge(); const float to = std::log2(keyFreq(key)); for (auto& x : voices) if (x.used && x.held) { x.key = key; x.lfTo = to; x.lfLeft = std::max(1, (int)(std::max(sec, .004) * sr)); x.lfInc = (to - x.lf) / x.lfLeft; x.fresh = true; } lastLf = to; }
void SynthBase::updateFilter(SynthVoice& x, float det) {
    static constexpr Svf::Type T[5] = { Svf::LP, Svf::LP, Svf::HP, Svf::BP, Svf::Notch }; const float r = sRes.y, base = clampv(std::exp2(sCut.y) * x.fKeyMul, 16.f, kTop), f = std::min(base * cents(det), (float)sr * .49f); const auto t = T[x.fType];
    if (x.fType == 1) { x.f[0].set(t, f, -3 + r * 5, 0, sr); x.f[1].set(t, f, r * 20, 0, sr); } else x.f[0].set(t, f, x.fType == 2 || x.fType == 0 ? r * 22 : .5f + r * 14, 0, sr);
}
/** switches the filter type of a sounding voice: old and new filter run side by side for 20 ms */
void SynthBase::changeFilter(SynthVoice& x, int type) {
    x.gType = x.fType; x.g[0] = x.f[0]; x.g[1] = x.f[1]; x.xfade = (int)(.02 * sr); x.fType = type;
    if (x.gType >= 5) { x.f[0].reset(); x.f[1].reset(); } else if (type == 1) x.f[1].reset();
    if (type < 5 && x.fenv.st == Env::Off) { x.fenv.start(par(I.fA), par(I.fD), par(I.fS), par(I.fR), sr); x.fenv.y = x.held ? par(I.fS) : 0.f; x.fenv.st = x.held ? Env::Hold : Env::Release; }
}
void SynthBase::render(float* L, float* R, int total) {
    float ml[kChunk], mr[kChunk], vl[kChunk], vr[kChunk], env[kChunk];
    for (int at = 0; at < total;) {
        const int n = std::min(kChunk - grid, total - at); std::fill(ml, ml + n, 0.f); std::fill(mr, mr + n, 0.f);
        if (grid == 0) { lfoVal = I.lfoRate >= 0 ? lfo.value((int)par(I.lfoShape)) : 0; if (I.lfoRate >= 0) lfo.advance(par(I.lfoRate), kChunk, sr); sPitch.set(pitchTarget); sCut.skip(1); sRes.skip(1); sPitch.skip(1); amp = sAmp.skip(1); bend = sPitch.y + lfoVal * par(I.lfoPitch); cutMod = lfoVal * sLfoCut.skip(1); for (auto* q : { &sSus, &sFEnv, &sFSus, &sKey }) q->skip(1);
            for (auto& x : voices) if (x.used) { if (!x.own && I.s >= 0) { if (x.held && std::abs(sSus.y - x.amp.s) > 1e-6f) x.keep = true; x.amp.sustain(sSus.y, kChunk); } if (I.fS >= 0) x.fenv.s = sFSus.y; if (I.fType >= 0 && I.fCut >= 0 && x.xfade == 0 && x.fType != (int)par(I.fType)) changeFilter(x, (int)par(I.fType)); if (timesChanged) { if (!x.own && I.r >= 0) x.amp.rates(par(I.d, .1f), par(I.r, .05f), sr); if (I.fD >= 0) x.fenv.rates(par(I.fD), par(I.fR), sr); } } timesChanged = false;
            static constexpr double F[2] = { .55, .71 }; for (int q = 0; q < 2; q++) { cm0[q] = cl[q].value(0); cl[q].advance(F[q], kChunk, sr); cm1[q] = cl[q].value(0); } control(); }
        bool any = false;
        for (size_t i = 0; i < voices.size(); i++) {
            auto& x = voices[i]; if (!x.used) continue; if (!x.done) any = true;   // died voices no longer keep the instrument awake
            if (x.stop && grid == 0) { x.stop = false; x.amp.kill(sr); }
            if (x.gateLeft >= 0 && !x.dying) {   // once faded the gate closes on the control grid, so the host's block size cannot move it
                if (grid == 0) { float r = 0; if (ownEnvelope(r) && gateFrames(r) != x.gateLen) { x.gateLeft = std::max(0, gateFrames(r) - (x.gateLen - x.gateLeft)); x.gateLen = gateFrames(r); } }   // release faded after note off
                if (faded && grid == 0 && x.gateLeft < kChunk) { x.dying = true; x.amp.kill(sr); } else if ((x.gateLeft -= n) < 0) { x.dying = true; x.amp.kill(sr); }   // untouched projects render as ever
            }
            const bool now = grid == 0 || x.fresh; const int ahead = kChunk - grid;   // pitch and cutoff are evaluated once per control chunk, so block splits cannot change them
            if (now) { x.fresh = false; x.hz = std::exp2(x.lf + (x.lfLeft > 0 ? x.lfInc * (float)std::min(ahead / 2, x.lfLeft) : 0.f) + bend / 1200.f); if (x.fType < 5) { float e = 0; for (int k = 0; k < ahead; k++) e = x.fenv.next(); x.fKeyMul = I.fKey >= 0 ? std::exp2((x.key - 60) / 12 * sKey.y) : 1; const float base = clampv(std::exp2(sCut.y) * x.fKeyMul, 16.f, kTop); x.fAmt = std::min(1200 * std::log2(kTop / base), sFEnv.y * 7200); updateFilter(x, x.fAmt * e + cutMod); } }
            if (x.lfLeft > 0) { x.lfLeft -= std::min(n, x.lfLeft); x.lf = x.lfTo - x.lfInc * (float)x.lfLeft; }   // closed form: no rounding drift
            x.amp.fill(env, n); const VoiceBlock b { n, x.hz, env, cents(bend) };
            const bool alive = renderVoice((int)i, b, vl, vr); const bool whole = endsAtStart ? grid == 0 : grid + n == kChunk;   // an end counts only where every block size sees the same
            if (!alive && whole && !x.dying) { x.dying = true; x.held = false; x.stop = true; }
            if (x.xfade > 0) {
                float ol[kChunk], orr[kChunk]; std::copy(vl, vl + n, ol); std::copy(vr, vr + n, orr);
                if (x.gType < 5) { x.g[0].process(ol, orr, n); if (x.gType == 1) x.g[1].process(ol, orr, n); }
                if (x.fType < 5) { x.f[0].process(vl, vr, n); if (x.fType == 1) x.f[1].process(vl, vr, n); }
                const float len = (float)(int)(.02 * sr);
                for (int k = 0; k < n; k++) { const float w = (float)std::max(0, x.xfade - k) / len; vl[k] += (ol[k] - vl[k]) * w; vr[k] += (orr[k] - vr[k]) * w; }
                x.xfade = std::max(0, x.xfade - n);
            } else if (x.fType < 5) { x.f[0].process(vl, vr, n); if (x.fType == 1) x.f[1].process(vl, vr, n); }
            for (int k = 0; k < n; k++) { const float g = env[k] * x.velGain; vl[k] *= g; vr[k] *= g; } panStereo(vl, vr, n, x.pan); for (int k = 0; k < n; k++) { ml[k] += vl[k]; mr[k] += vr[k]; }
            if (x.amp.finished() && !x.own && !(x.held && x.keep)) { if (faded) x.done = true; else x.used = false; } if (!x.amp.on() || (x.done && grid + n == kChunk)) x.used = x.done = false;
        }
        tailLeft = any ? tailLen : std::max<int64_t>(0, tailLeft - n);
        if (amp > 1e-5f) { const float g = 1 - amp * .5f + lfoVal * amp * .5f; for (int k = 0; k < n; k++) { ml[k] *= g; mr[k] *= g; } }
        post(ml, mr, n);
        if (sWet.t > 0 || sWet.y > 1e-5f) { float u[2 * kChunk]; float* c[2] = { ml, mr }; float pre[kChunk], wet[kChunk], dry[kChunk]; for (int k = 0; k < n; k++) { pre[k] = sPre.next(); wet[k] = sWet.next(); dry[k] = sDry.next(); } for (int q = 0; q < 2; q++) { osU[q].up(c[q], u, n); for (int k = 0; k < 2 * n; k++) u[k] = std::tanh(clampv(u[k] * pre[k / 2], -5.f, 5.f)); float o[kChunk]; osD[q].down(u, o, n); for (int k = 0; k < n; k++) c[q][k] = o[k] * wet[k] + c[q][k] * dry[k]; } }
        if (I.chorus >= 0) { static constexpr float D[2] = { .011f, .017f };
            float gl[2], gr[2]; for (int q = 0; q < 2; q++) { const float x = (q ? .9f : -.9f), a = (x <= 0 ? x + 1 : x) * kPi / 2; gl[q] = std::cos(a); gr[q] = std::sin(a); }
            bool mono = monoOut; for (const auto& x : voices) mono &= !x.used || x.pan == 0;   // a panned voice makes the sum stereo
            float hl[kChunk], hr[kChunk]; std::copy(ml, ml + n, hl); std::copy(mr, mr + n, hr); chHp.process(hl, hr, n);
            // the lines are always fed, so a fade-in of the chorus starts from real signal instead of a gap
            if (sCh.t <= 0 && sCh.y <= 1e-5f) for (int k = 0; k < n; k++) { ch[0].push(hl[k]); ch[1].push(hr[k]); }
            else for (int k = 0; k < n; k++) { ch[0].push(hl[k]); ch[1].push(hr[k]); const float w = sCh.next(), fr = (float)(grid + k) / kChunk; for (int q = 0; q < 2; q++) { const float d = (D[q] + .0026f * (cm0[q] + (cm1[q] - cm0[q]) * fr)) * (float)sr, a = ch[0].lin(d), b = ch[1].lin(d); if (mono) { ml[k] += w * a * (q ? .07846f : .99692f); mr[k] += w * a * (q ? .99692f : .07846f); } else if (q == 0) { ml[k] += w * (a + b * gl[0]); mr[k] += w * b * gr[0]; } else { ml[k] += w * a * gl[1]; mr[k] += w * (b + a * gr[1]); } } } }
        for (int k = 0; k < n; k++) { const float g = sLevel.next(); L[at + k] += ml[k] * g; R[at + k] += mr[k] * g; }
        at += n; if ((grid += n) >= kChunk) grid = 0;
    }
}
} // namespace tk
