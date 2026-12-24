#include "Live.h"

namespace ui::plug {
namespace {
constexpr int kTap = 8192;
int slotOf(const Ctx& c) {
    if (c.isCh || !c.fx()) return -1; const auto& f = c.s.p().inserts[(size_t)c.ref.insert].fx; for (size_t i = 0; i < f.size(); i++) if (f[i].id == c.ref.fx) return (int)i; return -1;
}
// used as soon as the engine can tell its rate
template <class E> double rateOf(const E& e) { if constexpr (requires { e.sampleRate(); }) return e.sampleRate(); else return 48000; }
float toDb(float g) { return g > 1e-6f ? 20 * std::log10(g) : -120.f; }
float lufs(double meanEnergy) { return meanEnergy > 1e-9 ? (float)(-.691 + 10 * std::log10(meanEnergy)) : -120.f; }
juce::String dbText(float v) { return v < -90 ? juce::String("-∞"_u) : (v > 0 ? "+" : "") + juce::String(v, 1); }
}
double engineRate(const Ctx& c) { return c.s.engine() ? rateOf(*c.s.engine()) : 48000; }
int readTap(Ctx& c, std::vector<float>& l, std::vector<float>& r) {
    auto* e = c.s.engine(); const int slot = slotOf(c); if (!e || slot < 0 || l.empty()) return 0;
    return e->readScope(c.ref.insert, slot, l.data(), r.data(), (int)std::min(l.size(), r.size()));
}
float gainReduction(Ctx& c) { auto* e = c.s.engine(); const int slot = slotOf(c); const float v = e && slot >= 0 ? e->gainReduction(c.ref.insert, slot) : 0.f; return std::isfinite(v) ? v : 0; }

// ------------------------------------------------------------ spectrum
Spectrum::Spectrum() : buffer(kSize), window(kSize), mag(kSize / 2, 0.f) {
    for (int i = 0; i < kSize; i++) window[(size_t)i] = .42f - .5f * std::cos(6.2831853f * (float)i / kSize) + .08f * std::cos(12.566371f * (float)i / kSize);
    path.preallocateSpace(4096);
}
bool Spectrum::update(const float* l, const float* r, int n, float smooth, float dt) {
    const float keep = std::pow(juce::jlimit(.05f, .95f, smooth), dt * 60); float top = 0;
    if (n > 0) {
        const int use = std::min(n, kSize);
        for (int i = 0; i < kSize; i++) { const int k = i - (kSize - use); float x = k >= 0 ? (l[n - use + k] + r[n - use + k]) * .5f * window[(size_t)i] : 0.f; buffer[(size_t)i] = { std::isfinite(x) ? x : 0.f, 0.f }; }
        fft.forward(buffer.data());
    }
    // rises at once, falls smoothly
    for (int i = 0; i < kSize / 2; i++) { const float x = n > 0 ? std::abs(buffer[(size_t)i]) / kSize : 0.f; auto& m = mag[(size_t)i]; m = x > m ? x : x + (m - x) * keep; if (!(m > 1e-7f) || !std::isfinite(m)) m = 0; top = std::max(top, m); }
    const bool was = shown; shown = top > 2e-6f; return shown || was;
}
float Spectrum::level(float f1, float f2, double rate, float tilt) const {
    const float i0 = (float)(f1 / rate * kSize), i1 = (float)(f2 / rate * kSize); float m = 0;
    auto bin = [this](int i) { return mag[(size_t)juce::jlimit(0, kSize / 2 - 1, i)]; };
    if (i1 - i0 < 1.5f) { const float x = (i0 + i1) / 2; const int i = (int)x; m = bin(i) + (bin(i + 1) - bin(i)) * (x - (float)i); } else for (int i = (int)i0; i <= (int)i1; i++) m = std::max(m, bin(i));
    return toDb(m) + tilt * std::log2(std::sqrt(f1 * f2) / 1000);
}
float Spectrum::peakFrequency(double rate) const {
    int best = 1; for (int i = 2; i < kSize / 2 - 1; i++) if (mag[(size_t)i] > mag[(size_t)best]) best = i; if (mag[(size_t)best] <= 0) return 0;
    const float a = toDb(mag[(size_t)best - 1]), b = toDb(mag[(size_t)best]), d = toDb(mag[(size_t)best + 1]), den = a - 2 * b + d; return (float)(((double)best + (den < 0 ? .5f * (a - d) / den : 0.f)) * rate / kSize);
}
void Spectrum::draw(juce::Graphics& g, float w, float h, double rate, float lo, float hi, juce::Colour colour, float tilt) {
    if (!shown) return; path.clear(); path.startNewSubPath(0, h + 4);
    for (float x = 0; x <= w; x += 3) path.lineTo(x, juce::jlimit(0.f, h + 4, dy(level(xf(x - 1.5f, w), xf(x + 1.5f, w), rate, tilt), h, lo, hi)));
    path.lineTo(w, h + 4); path.closeSubPath(); g.setColour(colour.withAlpha(.16f)); g.fillPath(path); g.setColour(colour.withAlpha(.35f)); g.strokePath(path, juce::PathStrokeType(1));
}

// ------------------------------------------------------------ reduction history
void History::push(float red, float level, float dt) {
    gr[(size_t)at] = red; out[(size_t)at] = level; at = (at + 1) % kLength; now = red; holdAge += dt;
    if (std::abs(red) >= std::abs(hold) || holdAge > 2.5f) { hold = red; holdAge = 0; }
}
bool History::quiet() const { for (int i = 0; i < kLength; i++) if (std::abs(gr[(size_t)i]) > .05f || out[(size_t)i] > -90) return false; return true; }
std::unique_ptr<Cell> historyCell(Ctx& c, juce::String title, float range, bool bothWays) {
    auto* gr = new Graph(c, 72, title); gr->setMouseCursor(juce::MouseCursor::NormalCursor);
    struct State { History h; std::vector<float> l = std::vector<float>(1024), r = std::vector<float>(1024); juce::Path area, line; bool was = false; };
    auto st = std::make_shared<State>(); st->area.preallocateSpace(2048); st->line.preallocateSpace(2048); gr->history = std::shared_ptr<History>(st, &st->h);
    gr->live = [&c, st](float dt) {
        const int n = readTap(c, st->l, st->r); float peak = 0; for (int i = 0; i < n; i++) peak = std::max({ peak, std::abs(st->l[(size_t)i]), std::abs(st->r[(size_t)i]) });
        st->h.push(gainReduction(c), toDb(peak), dt); const bool busy = !st->h.quiet(), redraw = busy || st->was; st->was = busy; return redraw;
    };
    gr->draw = [st, range, bothWays](juce::Graphics& g, float w, float h) {
        const auto& x = st->h; const float ww = w - 46, zero = bothWays ? h / 2 : 1.f, span = bothWays ? h / 2 : h - 2;
        g.setColour(juce::Colour(0xff2a262d)); for (int i = 1; i < 4; i++) g.fillRect(0.f, std::floor(h * (float)i / 4), ww, 1.f);
        st->area.clear(); st->line.clear(); st->area.startNewSubPath(0, h);
        for (int i = 0; i < History::kLength; i++) {
            const size_t k = (size_t)((x.at + i) % History::kLength); const float px = (float)i / (History::kLength - 1) * ww, y = juce::jlimit(1.f, h - 1, zero - x.gr[k] / range * span);
            st->area.lineTo(px, juce::jlimit(0.f, h, h - (x.out[k] + 48) / 48 * h)); if (i) st->line.lineTo(px, y); else st->line.startNewSubPath(px, y);
        }
        st->area.lineTo(ww, h); st->area.closeSubPath(); g.setColour(col::cool.withAlpha(.18f)); g.fillPath(st->area);
        g.setColour(col::acc); g.strokePath(st->line, juce::PathStrokeType(1.5f));
        const juce::Rectangle<float> bar(ww + 8, 4, 10, h - 8); g.setColour(juce::Colour(0xff26222a)); g.fillRect(bar);
        const float v = juce::jlimit(-1.f, 1.f, x.now / range), bz = bothWays ? bar.getCentreY() : bar.getY(), len = std::abs(v) * (bothWays ? bar.getHeight() / 2 : bar.getHeight());
        g.setColour(v < 0 ? col::acc : col::cool); g.fillRect(bar.getX(), bothWays && v > 0 ? bz - len : bz, bar.getWidth(), len);
        label(g, dbText(x.hold), w - 2, h - 5, col::ink2, juce::Justification::right);
    };
    return std::make_unique<Cell>(title, gr, 72);
}

// ------------------------------------------------------------ analyzer
Scope::Scope(Ctx& x) : c(x), l(kTap), r(kTap), sl(kTap), sr(kTap), tail(32, 0.f), blocks(36000, 0.f) { path.preallocateSpace(8192); hold.reserve(2048); }
void Scope::reset() { hold.assign(hold.size(), -200.f); blockCount = 0; blockFill = 0; blockEnergy = 0; momentary = shortTerm = integrated = peakDb = rmsDb = -120; maxPeak = 0; }
/** loudness with the K weighting of BS.1770 for the given rate, peak and RMS */
void Scope::levels(double rate, float dt) {
    if (rate != kRate) {
        kRate = rate;
        for (auto& ch : k) {
            { const double f = 1681.974450955533, G = 3.999843853973347, Q = .7071752369554196, K = std::tan(3.141592653589793 * f / rate), Vh = std::pow(10.0, G / 20), Vb = std::pow(Vh, .4996667741545416), a0 = 1 + K / Q + K * K; ch[0] = { (Vh + Vb * K / Q + K * K) / a0, 2 * (K * K - Vh) / a0, (Vh - Vb * K / Q + K * K) / a0, 2 * (K * K - 1) / a0, (1 - K / Q + K * K) / a0 }; }
            { const double f = 38.13547087602444, Q = .5003270373238773, K = std::tan(3.141592653589793 * f / rate), a0 = 1 + K / Q + K * K; ch[1] = { 1, -2, 1, 2 * (K * K - 1) / a0, (1 - K / Q + K * K) / a0 }; }
        }
    }
    // only what is new since the last refresh: found by the end of the previous read, else estimated from the time
    int fresh = std::min(frames, (int)std::lround(dt * rate));
    for (int end = frames; end >= (int)tail.size(); end--) if (std::equal(tail.begin(), tail.end(), l.begin() + (end - (int)tail.size())) && std::any_of(tail.begin(), tail.end(), [](float v) { return v != 0; })) { fresh = frames - end; break; }
    if (frames >= (int)tail.size()) std::copy(l.begin() + (frames - (int)tail.size()), l.begin() + frames, tail.begin());
    double sumL = 0, sumR = 0; float pl = 0, pr = 0; const int blockSize = (int)(rate / 10);
    for (int i = frames - fresh; i < frames; i++) {
        const float a = l[(size_t)i], b = r[(size_t)i]; sumL += a * a; sumR += b * b; pl = std::max(pl, std::abs(a)); pr = std::max(pr, std::abs(b));
        const double x = k[0][1].run(k[0][0].run(a)), y = k[1][1].run(k[1][0].run(b)); blockEnergy += x * x + y * y;
        if (++blockFill >= blockSize) {
            if (blockCount == (int)blocks.size()) { std::copy(blocks.begin() + 1, blocks.end(), blocks.begin()); blockCount--; }
            blocks[(size_t)blockCount++] = (float)(blockEnergy / blockFill); blockEnergy = 0; blockFill = 0;
            auto mean = [this](int count) { const int m = std::min(count, blockCount); double s = 0; for (int j = blockCount - m; j < blockCount; j++) s += blocks[(size_t)j]; return m ? s / m : 0.0; };
            momentary = lufs(mean(4)); shortTerm = lufs(mean(30));
            // integrated: 400 ms windows above -70 LUFS and above the relative gate 10 LU below their mean
            double sum = 0; int count = 0; float gate = -70;
            for (int pass = 0; pass < 2; pass++) { sum = 0; count = 0; for (int j = 3; j < blockCount; j++) { const double e = ((double)blocks[(size_t)j] + blocks[(size_t)j - 1] + blocks[(size_t)j - 2] + blocks[(size_t)j - 3]) / 4; if (lufs(e) > gate) { sum += e; count++; } } if (!count) break; gate = std::max(-70.f, lufs(sum / count) - 10); }
            integrated = count ? lufs(sum / count) : -120.f;
        }
    }
    const float fall = std::pow(.05f, dt), ease = std::min(1.f, dt / .15f);
    shownL = std::max(pl, shownL * fall); shownR = std::max(pr, shownR * fall); peakL = std::max(peakL * std::pow(.7f, dt), pl); peakR = std::max(peakR * std::pow(.7f, dt), pr);
    if (fresh > 0) { rmsL += ((float)(sumL / fresh) - rmsL) * ease; rmsR += ((float)(sumR / fresh) - rmsR) * ease; }
    maxPeak = std::max({ maxPeak, pl, pr }); peakDb = toDb(maxPeak); rmsDb = toDb(std::sqrt((rmsL + rmsR) / 2));
}
bool Scope::update(float dt) {
    const int mode = c.index("mode"); const double rate = engineRate(c);
    frames = readTap(c, l, r); for (int i = 0; i < frames; i++) if (!std::isfinite(l[(size_t)i]) || !std::isfinite(r[(size_t)i])) l[(size_t)i] = r[(size_t)i] = 0;
    levels(rate, dt);       // loudness runs in every view, like a meter
    const bool changed = mode != lastMode; lastMode = mode; if (changed) image = {};
    if (frozen) return changed;
    spectrum.update(l.data(), r.data(), frames, c.get("smooth"), dt);
    std::copy(l.begin(), l.begin() + frames, sl.begin()); std::copy(r.begin(), r.begin() + frames, sr.begin());
    double lr = 0, ll = 0, rr = 0; for (int i = std::max(0, frames - 2048); i < frames; i++) { lr += (double)sl[(size_t)i] * sr[(size_t)i]; ll += (double)sl[(size_t)i] * sl[(size_t)i]; rr += (double)sr[(size_t)i] * sr[(size_t)i]; }
    const float corr = ll * rr > 1e-12 ? (float)(lr / std::sqrt(ll * rr)) : 1.f; correlation += (corr - correlation) * std::min(1.f, dt * 8);
    for (auto& v : hold) v -= dt * 6;
    if (mode == 1) column(rate);
    return true;
}
void Scope::column(double rate) {
    if (image.isNull()) return; const int w = image.getWidth(), h = image.getHeight(); image.moveImageSection(0, 0, 1, 0, w - 1, h);
    juce::Image::BitmapData px(image, juce::Image::BitmapData::readWrite); const float boost = c.get("boost"), tilt = c.get("tilt");
    for (int y = 0; y < h; y++) {
        const float a = 1 - (float)(y + 1) / (float)h, b = 1 - (float)y / (float)h, v = juce::jlimit(0.f, 1.f, (spectrum.level(20 * std::pow(1000.f, a), 20 * std::pow(1000.f, b), rate, tilt) + boost + 90) / 84);
        px.setPixelColour(w - 1, y, v < .5f ? col::well.interpolatedWith(col::cool.darker(.6f), v * 2) : col::cool.darker(.6f).interpolatedWith(col::warn.brighter(v > .85f ? .6f : 0), (v - .5f) * 2));
    }
}
void Scope::draw(juce::Graphics& g, float w, float h) {
    const int mode = c.index("mode"); const double rate = engineRate(c); const float boost = c.get("boost"), gain = std::pow(10.f, boost / 20);
    if (mode == 0) {
        freqGrid(g, w, h); dbGrid(g, w, h, -90, 0, 12); const float tilt = c.get("tilt"); spectrum.draw(g, w, h, rate, -90 - boost, -boost, col::cool, tilt);
        const size_t n = (size_t)std::max(1.f, w / 2); if (hold.size() != n) hold.assign(n, -200.f);
        path.clear(); for (size_t i = 0; i < n; i++) { const float x = (float)i * 2, v = spectrum.level(xf(x - 1.5f, w), xf(x + 1.5f, w), rate, tilt); hold[i] = std::max(hold[i], v); const float y = juce::jlimit(0.f, h + 4, dy(hold[i] + boost, h, -90, 0)); if (i) path.lineTo(x, y); else path.startNewSubPath(x, y); }
        g.setColour(col::acc.withAlpha(.8f)); g.strokePath(path, juce::PathStrokeType(1));
        if (hoverX >= 0) { const float f = xf(hoverX, w), key = 69 + 12 * std::log2(f / 440); static const char* names[] { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "H" }; const int n2 = (int)std::lround(key); g.setColour(col::ink3); g.fillRect(hoverX, 0.f, 1.f, h); label(g, (f >= 1000 ? juce::String(f / 1000, 2) + " kHz" : juce::String((int)f) + " Hz") + "  " + names[((n2 % 12) + 12) % 12] + juce::String(n2 / 12) + "  " + dbText(spectrum.level(f * .99f, f * 1.01f, rate, 0)) + " dB", 8, 16, col::ink); }
    } else if (mode == 1) {
        const int iw = std::max(2, (int)w), ih = std::max(2, (int)h); if (image.getWidth() != iw || image.getHeight() != ih) { image = juce::Image(juce::Image::RGB, iw, ih, true); juce::Graphics(image).fillAll(col::well); }
        g.drawImageAt(image, 0, 0); for (float f : { 100.f, 1000.f, 10000.f }) label(g, f >= 1000 ? juce::String((int)f / 1000) + "k" : juce::String((int)f), 4, h - fx(f, h), col::ink2);
    } else if (mode == 2) {
        grid(g, w, h, 8, 4); const int want = (int)(c.get("zoom") * rate), n = std::max(0, std::min(frames - 1024, want)); int start = std::max(0, frames - n - 1024); for (int i = 0; i < 1024 && start < frames - n - 1; i++, start++) if (sl[(size_t)start] <= 0 && sl[(size_t)start + 1] > 0) break;
        for (int ch = 1; ch >= 0 && n > 1; ch--) { const auto& v = ch ? sr : sl; path.clear(); const int step = std::max(1, n / std::max(1, (int)w * 2)); for (int i = 0; i < n; i += step) { const float x = (float)i / (float)(n - 1) * w, y = h / 2 - juce::jlimit(-1.f, 1.f, v[(size_t)(start + i)] * gain) * (h / 2 - 6); if (i) path.lineTo(x, y); else path.startNewSubPath(x, y); } g.setColour(ch ? col::warn.withAlpha(.7f) : col::cool); g.strokePath(path, juce::PathStrokeType(1.4f)); }
        label(g, "L", 6, 14, col::cool); label(g, "R", 18, 14, col::warn); label(g, juce::String((int)std::lround(c.get("zoom") * 1000)) + " ms", w - 6, h - 5, col::ink3, juce::Justification::right);
    } else if (mode == 3) {
        const float R = h / 2 - 16, cx = w / 2, cy = h / 2 - 6; g.setColour(juce::Colour(0xff2a262d)); g.drawLine(cx - R, cy, cx + R, cy); g.drawLine(cx, cy - R, cx, cy + R); g.drawLine(cx - R * .7f, cy - R * .7f, cx + R * .7f, cy + R * .7f); g.drawLine(cx - R * .7f, cy + R * .7f, cx + R * .7f, cy - R * .7f);
        g.setColour(col::cool.withAlpha(.55f)); for (int i = std::max(0, frames - 1600); i < frames; i++) { const float a = sl[(size_t)i] * gain, b = sr[(size_t)i] * gain; g.fillRect(cx + juce::jlimit(-1.f, 1.f, (b - a) * .7071f) * R, cy - juce::jlimit(-1.f, 1.f, (a + b) * .7071f) * R, 1.5f, 1.5f); }
        label(g, "L", cx - R * .75f, cy - R * .75f, col::ink2); label(g, "R", cx + R * .72f, cy - R * .75f, col::ink2);
        const float bw = std::min(220.f, w - 80), bx = cx - bw / 2, by = h - 14; g.setColour(juce::Colour(0xff26222a)); g.fillRect(bx, by, bw, 6.f); g.setColour(correlation < 0 ? col::acc : col::green); const float m = bx + bw / 2, e = m + juce::jlimit(-1.f, 1.f, correlation) * bw / 2; g.fillRect(std::min(m, e), by, std::abs(e - m), 6.f);
        label(g, "-1", bx - 4, by + 7, col::ink3, juce::Justification::right); label(g, "+1", bx + bw + 4, by + 7, col::ink3); label(g, "Korrelation " + juce::String(correlation, 2), cx, by - 3, col::ink2, juce::Justification::horizontallyCentred);
    } else {
        const float top = 12, H = h - 34; auto Y = [&](float d) { return top + (6 - juce::jlimit(-60.f, 6.f, d)) / 66 * H; };
        for (int d : { 6, 0, -6, -12, -18, -24, -36, -48, -60 }) { g.setColour(d ? juce::Colour(0xff2a262d) : col::line2); g.fillRect(34.f, Y((float)d), 66.f, 1.f); label(g, (d > 0 ? "+" : "") + juce::String(d), 28, Y((float)d) + 4, col::ink3, juce::Justification::right); }
        const float pk[] { shownL, shownR }, held[] { peakL, peakR }, ms[] { rmsL, rmsR };
        for (int i = 0; i < 2; i++) { const float x = 40 + (float)i * 30, y = Y(toDb(pk[i])), q = Y(toDb(std::sqrt(ms[i]))), bottom = Y(-60); g.setColour(col::cool.withAlpha(.35f)); g.fillRect(x, y, 22.f, bottom - y); g.setColour(col::cool); g.fillRect(x, q, 22.f, bottom - q); g.setColour(toDb(held[i]) > 0 ? col::acc : col::ink); g.fillRect(x, Y(toDb(held[i])), 22.f, 2.f); label(g, i ? "R" : "L", x + 11, h - 7, col::ink2, juce::Justification::horizontallyCentred); }
        const std::pair<const char*, float> rows[] { { "Integriert LUFS", integrated }, { "Kurzzeit 3 s LUFS", shortTerm }, { "Moment 0,4 s LUFS", momentary }, { "Spitze dBFS", peakDb }, { "RMS dBFS", rmsDb } };
        float y = 18; for (auto& [name, v] : rows) { g.setColour(col::ink2); g.setFont(cond(12)); g.drawText(name, juce::Rectangle<float>(124, y, w - 130, 16), juce::Justification::centredLeft, true); g.setColour(v > -.1f && juce::String(name).contains("Spitze") ? col::acc : col::ink); g.setFont(font(20, true)); g.drawText(dbText(v), juce::Rectangle<float>(124, y + 15, w - 130, 26), juce::Justification::centredLeft, true); y += (h - 24) / 5; }
    }
}
namespace {
struct Analyzer final : Graph {
    using Graph::Graph;
    void mouseMove(const juce::MouseEvent& e) override { if (scope) { scope->hoverX = e.position.x; repaint(); } }
    void mouseExit(const juce::MouseEvent&) override { if (scope) { scope->hoverX = -1; repaint(); } }
};
}
void analyzerView(Ctx& c, Layout& l) {
    l.width = 640; l.covered.push_back("mode"); l.row(std::make_unique<Chips>(c, "mode"));
    auto* g = new Analyzer(c, 260, "Analyse"); g->setMouseCursor(juce::MouseCursor::CrosshairCursor); auto sc = std::make_shared<Scope>(c); g->scope = sc;
    g->draw = [sc](juce::Graphics& q, float w, float h) { sc->draw(q, w, h); }; g->live = [sc](float dt) { return sc->update(dt); };
    l.row(std::make_unique<Cell>("", g, 260));
    auto tools = std::make_unique<Strip>(c);
    auto freeze = std::make_unique<Btn>(nullptr, "Einfrieren", "Anzeige anhalten", nullptr); auto* f = freeze.get(); f->onClick = [f, sc] { sc->frozen = !sc->frozen; f->setToggleState(sc->frozen, juce::dontSendNotification); };
    tools->add(std::move(freeze), 100, 24); tools->add(std::make_unique<Btn>(nullptr, "Zurücksetzen"_u, "Messwerte und Spitzen zurücksetzen"_u, [sc, g] { sc->reset(); g->repaint(); }), 120, 24);
    l.row(std::move(tools));
}
} // namespace ui::plug
