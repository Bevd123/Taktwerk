// Convolver: cabinet impulse responses or a sample as impulse response. Port of 'conv' in js/audio/effects/space.js.
#include "tk/api.h"
#include "tk/convolver.h"
#include "json.hpp"

namespace tk {
namespace {
enum Kind { HP, LP, PK };
struct Band { Kind type; double f, q, g; };
struct Cab { double len, noise, level; std::vector<Band> bands; };
const Cab& cab(int id) {
    static const Cab c[7] = {
        { .09, .02, 0, { { HP, 85, 1, 0 }, { PK, 130, 1.4, 5 }, { PK, 420, 1, -5 }, { PK, 2600, 1.2, 8 }, { LP, 4600, 2, 0 }, { LP, 5200, 0, 0 } } },          // guitar cabinet
        { .12, .02, -7, { { HP, 45, 2, 0 }, { PK, 90, 1.2, 6 }, { PK, 700, .8, -5 }, { LP, 2800, 1, 0 }, { LP, 3600, 0, 0 } } },                                  // bass cabinet
        { .05, .05, 0, { { HP, 340, 3, 0 }, { PK, 900, 2, 8 }, { PK, 2200, 3, 6 }, { LP, 4200, 2, 0 } } },                                                        // transistor radio
        { .02, .02, 2, { { HP, 420, 3, 0 }, { HP, 380, 0, 0 }, { PK, 1500, 1.4, 7 }, { LP, 3100, 3, 0 }, { LP, 3300, 0, 0 } } },                                  // telephone
        { .35, .5, -2, { { PK, 310, 14, 20 }, { PK, 620, 14, 17 }, { PK, 935, 14, 15 }, { PK, 1560, 12, 13 }, { HP, 180, 0, 0 } } },                              // metal pipe
        { .14, .35, -5, { { PK, 190, 7, 14 }, { PK, 340, 8, 12 }, { PK, 610, 6, 8 }, { LP, 3800, 0, 0 }, { HP, 90, 0, 0 } } },                                    // wooden box
        { .05, .04, 0, { { HP, 60, 0, 0 }, { PK, 110, 1, 3 }, { PK, 3200, .8, -2 }, { LP, 9000, 0, 0 }, { LP, 10500, 0, 0 } } } };                                // tape deck
    return c[id - 1];
}

/** one WebAudio biquad over a whole buffer (bqCoef in effects/common.js) */
void filter(std::vector<float>& d, const Band& b, double sr) {
    const double w = 6.283185307179586 * clampv(b.f / sr, 1e-5, .4999), c = std::cos(w), s = std::sin(w), A = std::pow(10, b.g / 40), al = s / (2 * (b.type == PK ? std::max(1e-4, b.q) : std::pow(10, b.q / 20)));
    double b0, b1, b2, a0, a1, a2;
    if (b.type == LP) { b1 = 1 - c; b0 = b2 = b1 / 2; a0 = 1 + al; a1 = -2 * c; a2 = 1 - al; }
    else if (b.type == HP) { b1 = -(1 + c); b0 = b2 = -b1 / 2; a0 = 1 + al; a1 = -2 * c; a2 = 1 - al; }
    else { b0 = 1 + al * A; b1 = -2 * c; b2 = 1 - al * A; a0 = 1 + al / A; a1 = -2 * c; a2 = 1 - al / A; }
    double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    for (float& v : d) { const double x = v, y = (b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2) / a0; x2 = x1; x1 = x; y2 = y1; y1 = y; v = (float)y; }
}
void normalize(std::vector<float>& l, std::vector<float>& r) {
    double e = 0; for (auto* c : { &l, &r }) for (float x : *c) e += (double)x * x;
    const double g = 1 / std::sqrt(std::max(1e-9, e / 2)); for (auto* c : { &l, &r }) for (float& x : *c) x = (float)(x * g);
}

/** cabinet response: a unit impulse plus a short noise tail through the cabinet's filters */
void cabIr(int id, double sr, std::vector<float>& left, std::vector<float>& right) {
    const Cab& k = cab(id); std::vector<float>* ch[2] = { &left, &right }; std::vector<float> noise[2];
    // at other rates the noise tail is still made at 44.1 kHz and resampled; only the impulse is filtered at the target rate
    const bool split = sr != 44100; const int n = (int)std::ceil(k.len * 44100), m = (int)std::ceil(k.len * sr);
    auto shape = [&](std::vector<float>& d, double rate) {
        for (const Band& b : k.bands) filter(d, b, rate);
        const int len = (int)d.size(); for (int i = (int)std::floor(len * .8); i < len; i++) d[(size_t)i] = (float)(d[(size_t)i] * ((len - i) / (len * .2)));
    };
    for (int c = 0; c < 2; c++) {
        auto& d = *ch[c]; d.assign((size_t)n, 0.f); Rng r((uint32_t)(id * 7 + c));
        for (int i = 0; i < n; i++) d[(size_t)i] = (float)((r.next() - .5) * k.noise * std::exp(-(double)i / n * 7));
        d[0] = 1;
        if (split) { noise[c] = d; noise[c][0] = 0; shape(noise[c], 44100); }
        shape(d, 44100);
    }
    double e = 0; for (auto* c : ch) for (float x : *c) e += (double)x * x;
    const double gain = 1 / std::sqrt(std::max(1e-9, e / 2)) * std::pow(10, k.level / 20);                  // always from the 44.1 kHz response
    for (int c = 0; c < 2; c++) {
        auto& d = *ch[c];
        if (split) { d.assign((size_t)m, 0.f); d[0] = 1; shape(d, sr); resampleIr(noise[c], 44100, sr); for (size_t i = 0; i < std::min(d.size(), noise[c].size()); i++) d[i] += noise[c][i]; }
        for (float& x : d) x = (float)(x * gain);
    }
}

/** q = { impulse (0 = sample), length, reverse } */
void convIr(const IrSpec& q, const Sample* smp, double sr, std::vector<float>& left, std::vector<float>& right) {
    const int id = clampv((int)std::lround(q.p[0]), 0, 7), rev = (int)std::lround(q.p[2]); const double frac = q.p[1];
    std::vector<float>* ch[2] = { &left, &right };
    if (id == 0) {
        if (!smp || !smp->frames()) { left = right = { 1.f }; }
        else {
            const double step = smp->sampleRate / sr; const int n = (int)std::min(std::ceil(smp->frames() / step), std::floor(12 * sr));
            for (int c = 0; c < 2; c++) {
                const float* s = c ? smp->right() : smp->left(); const int len = smp->frames(); ch[c]->assign((size_t)n, 0.f);
                for (int i = 0; i < n; i++) { const double x = i * step; const int j = (int)x; const double a = j < len ? s[j] : 0, b = j + 1 < len ? s[j + 1] : 0; (*ch[c])[(size_t)i] = (float)(a + (b - a) * (x - j)); }
            }
        }
    } else {
        cabIr(id, sr, left, right);
    }
    if (left.size() <= 64) return;
    const int n = std::max(64, (int)std::floor((double)left.size() * frac)); const double fade = std::min(n * .3, sr * .1);
    for (auto* c : ch) {
        c->resize((size_t)n, 0.f);
        if (frac < 1 || id == 0) for (int i = 0; i < fade; i++) (*c)[(size_t)(n - 1 - i)] = (float)((*c)[(size_t)(n - 1 - i)] * (i / fade));
        if (rev) std::reverse(c->begin(), c->end());
    }
    if (id == 0) {
        normalize(left, right);                                             // unit energy per sample count: compensate for the rate
        if (sr != 44100) { const float g = (float)std::sqrt(44100 / sr); for (auto* c : ch) for (float& x : *c) x *= g; }
    }
}

class Conv final : public Effect {
    const int iIr = p("ir"), iLen = p("len"), iRev = p("rev"), iPre = p("pre"), iLc = p("lc"), iHc = p("hc"), iMix = p("mix"), iOut = p("out"), iFreeze = p("freeze");
    ConvSlot conv; InputHold hold; ConvFront front; DryWet mix; Glide gain; SamplePtr sample; double sr = 44100; int dataSerial = 0; bool started = false, settled = false, ready = false;
    IrSpec spec() const { return { { v[(size_t)iIr], v[(size_t)iLen], v[(size_t)iRev], (float)dataSerial } }; }
    void apply(int i, bool now) {
        const float x = v[(size_t)i];
        if (i == iPre) front.setPre(x, now); else if (i == iLc) front.setLowCut(x, now); else if (i == iHc) front.setHighCut(x, now);
        else if (i == iMix) mix.lin(x, now); else if (i == iOut) gain.set(dbGain(x), now); else if (i == iFreeze) hold.set(x, now);
    }
    void makeBuilder() {
        conv.setBuilder([s = sample, rate = sr](const IrSpec& q, std::vector<float>& l, std::vector<float>& r) { convIr(q, s.get(), rate, l, r); });
    }
public:
    using Effect::Effect;
    void prepare(double rate) override {
        sr = rate; front.prepare(sr); mix.prepare(sr); gain.time(.012, sr); for (int i = 0; i < (int)v.size(); i++) apply(i, true);
        makeBuilder(); conv.prepare(sr, 12.1); conv.setSwitches(1u << 0 | 1u << 2 | 1u << 3); hold.prepare(sr); hold.set(v[(size_t)iFreeze], true); conv.buildNow(spec()); started = settled = false; ready = true;
    }
    void setData(std::string_view json, const SampleBank& bank) override {
        const auto j = nlohmann::json::parse(json, nullptr, false);
        const bool has = j.is_object() && j.contains("sample") && j["sample"].is_string();
        SamplePtr next = has ? bank.get(j["sample"].get<std::string>()) : nullptr;
        if (next == sample) return;
        sample = std::move(next); dataSerial++;
        if (ready) { makeBuilder(); conv.buildNow(spec()); }
    }
    void setParam(int i, float x, bool now) override { v[(size_t)i] = x; apply(i, now || !started); }
    void settle() override { if (!conv.matches(spec())) conv.buildNow(spec()); settled = true; }
    void setOffline(bool b) override { conv.setOffline(b); }
    void process(float* l, float* r, int n, const float*, const float*) override {
        const NoDenormals nd; scrub(l, r, n);
        // without settle() the parameters loaded before the first block are built here
        if (!started && !settled && !conv.matches(spec())) conv.buildNow(spec()); else conv.request(spec());
        started = true;
        float wl[kMaxBlock], wr[kMaxBlock]; front.process(l, r, wl, wr, n); hold.process(wl, wr, n); conv.process(wl, wr, wl, wr, n);
        for (int i = 0; i < n; i++) { const float g = (float)gain.next(); wl[i] *= g; wr[i] *= g; }
        mix.process(l, r, wl, wr, n);
    }
    double tail() const override { return hold.held() ? 1e9 : conv.irLength() / sr + v[(size_t)iPre] + .05; }
};
}
std::unique_ptr<Effect> make_fx_conv(const ModuleDef& d) { return std::make_unique<Conv>(d); }
}
