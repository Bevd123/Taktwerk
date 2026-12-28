#include "Transition.h"
#include "SampleEditor.h"
#include <cmath>
#include <tuple>
#include <map>
#include "tk/cliptime.h"
namespace ui {
using tk::mix::Spec;
namespace {
constexpr int kEdge = 8;
bool& knowsDragging() { static bool b = false; return b; }   // somebody has moved something: the hint in the window is no longer needed
const juce::Colour colA = col::cool, colB = col::warn;
std::map<std::pair<int64_t, int64_t>, Spec>& memory() { static std::map<std::pair<int64_t, int64_t>, Spec> m; return m; }   // the last choice per pair, so that reopening shows it
double wrap(double v, double m) { const double r = std::fmod(v, m); return r < 0 ? r + m : r; }
float levelAt(const tk::PClip& c, double x) {   // linear gain of a clip at `x` ticks after its start: clip gain, curve and fades
    float g = c.gain * juce::Decibels::decibelsToGain(tk::envReal(c, "gain", x), -59.9f);
    auto shape = [&](double p) { p = juce::jlimit(0.0, 1.0, p); return (float)(c.fadeShape == 1 ? std::sin(p * juce::MathConstants<double>::halfPi) : p); };
    if (c.fadeIn > 0 && x < c.fadeIn) g *= shape(x / c.fadeIn);
    if (c.fadeOut > 0 && x > c.d - c.fadeOut) g *= shape((c.d - x) / c.fadeOut);
    return g;
}
juce::String camelotOf(const tk::PSong& s) { return str(tk::st::camelot({ s.root, s.minor, 1 })); }
juce::String keyOf(const tk::PSong& s) { return str(tk::st::keyName({ s.root, s.minor, 1 })); }
bool keyKnown(const tk::PSong& s) { return s.root >= 0 && s.keySure >= ui::song::kMaybeKey; }
juce::String num(double v, int places = 1) { auto t = juce::String(v, places); if (t.containsChar('.')) t = t.trimCharactersAtEnd("0").trimCharactersAtEnd("."); return t.replaceCharacter('.', ','); }
}

// ---------------------------------------------------------------- time mapping
double TransitionView::Map::sec(double x) const {
    if (pts.size() < 2) return 0; size_t i = 0, hi = pts.size() - 2; while (i < hi) { const size_t m = (i + hi + 1) / 2; if (pts[m].first <= x) i = m; else hi = m - 1; }
    const auto &a = pts[i], &b = pts[i + 1]; return a.second + (x - a.first) * (b.second - a.second) / std::max(1e-9, b.first - a.first);
}
double TransitionView::Map::tick(double y) const {
    if (pts.size() < 2) return 0; size_t i = 0; while (i + 2 < pts.size() && pts[i + 1].second <= y) i++;
    // a standing or backwards part (brake, backspin) has no inverse: take the nearest moving one
    while (i > 0 && pts[i + 1].second - pts[i].second <= 1e-9) i--;
    const auto &a = pts[i], &b = pts[i + 1]; return b.second - a.second <= 1e-9 ? a.first : a.first + (y - a.second) * (b.first - a.first) / (b.second - a.second);
}
TransitionView::Map TransitionView::mapOf(const tk::ProjectPtr& p, const tk::PClip& c, tk::Sequencer& q) const {
    Map m; m.uid = c.uid; const auto* grid = songFor(*p, c); const bool warp = c.warp && grid != nullptr, curve = tk::clipEnv(c, "speed") != nullptr;
    const double spt = 60 / (tk::kPPQ * std::max(1.0, warp ? p->tempo : 60 / (std::max(1e-9, q.seconds(c.t, c.t + 1)) * tk::kPPQ))), step = curve ? 24.0 : std::max((double)tk::kPPQ, c.d / 800);
    const auto* speed = curve ? tk::clipParam("speed") : nullptr; const auto* env = curve ? tk::clipEnv(c, "speed") : nullptr; double prog = 0, x = 0;
    for (;;) {
        const double source = warp ? tk::secAt(*grid, tk::beatAt(*grid, 0) + (c.off + prog * c.rate) / tk::kPPQ) : (c.off * spt + q.seconds(c.t, c.t + prog)) * c.rate;
        m.pts.push_back({ c.t + x, source }); if (x >= c.d) break; const double nx = std::min(c.d, x + step);
        if (curve) prog += (nx - x) * speed->denorm(tk::envValue(*env, (x + nx) * .5)); else prog = nx; x = nx;
    }
    return m;
}
const TransitionView::Map* TransitionView::mapFor(int64_t uid) const { for (auto& m : maps) if (m.uid == uid) return &m; return nullptr; }
const tk::PClip* TransitionView::find(const tk::Project& p, int64_t uid) const { for (auto& c : p.clips) if (c.uid == uid) return &c; return nullptr; }
const tk::PSong* TransitionView::songOf(const tk::Project& p, int64_t uid) const { const auto* c = find(p, uid); if (!c) return nullptr; return songFor(p, *c); }
double TransitionView::tickOfBeat(bool b, double beat) const { const auto* m = lane(b); const auto* g = songOf(*shown, b ? ub : ua); return m && g ? m->tick(tk::secAt(*g, beat)) : 0; }
double TransitionView::beatOfTick(bool b, double x) const { const auto* m = lane(b); const auto* g = songOf(*shown, b ? ub : ua); return m && g ? tk::beatAt(*g, m->sec(x)) : 0; }

// ---------------------------------------------------------------- the canvas
struct TransitionView::Strip : juce::Component {};
struct TransitionView::Canvas : juce::Component {
    TransitionView& v; juce::Image cache; float cacheScale = 0;
    struct Head : juce::Component { void paint(juce::Graphics& g) override { g.fillAll(col::acc); } } head;
    enum Drag { None, MoveB, Start, EndA, Pan, Ruler }; Drag drag = None; float downX = 0; double start = 0, startBeat = 0, downV0 = 0, downV1 = 0; bool moved = false;
    explicit Canvas(TransitionView& x) : v(x) { addChildComponent(head); head.setInterceptsMouseClicks(false, false); }
    void stale() { cacheScale = 0; repaint(); }
    void resized() override { stale(); }
    bool compact() const { return getHeight() < 270; } int rulerH() const { return compact() ? 20 : 26; } int headH() const { return compact() ? 20 : 22; } int stripH() const { return compact() ? 12 : 16; } int legendH() const { return compact() ? 0 : 18; }
    float xOf(double t) const { return (float)((t - v.v0) / std::max(1.0, v.v1 - v.v0) * getWidth()); }
    double tickAt(float x) const { return v.v0 + x / (double)std::max(1, getWidth()) * (v.v1 - v.v0); }
    juce::Rectangle<int> block(bool b) const { const int gap = compact() ? 4 : 6, h = (getHeight() - rulerH() - legendH() - gap) / 2; return { 0, rulerH() + (b ? h + gap : 0), getWidth(), h }; }
    juce::Rectangle<int> wave(bool b) const { return block(b).withTrimmedTop(headH() + stripH()); }

    void paint(juce::Graphics& g) override {
        const float sc = juce::jlimit(1.f, 3.f, g.getInternalContext().getPhysicalPixelScaleFactor());
        if (cacheScale != sc || !cache.isValid()) { cache = juce::Image(juce::Image::RGB, std::max(1, (int)((float)getWidth() * sc)), std::max(1, (int)((float)getHeight() * sc)), false); juce::Graphics c(cache); c.addTransform(juce::AffineTransform::scale(sc)); draw(c); cacheScale = sc; }
        g.drawImageTransformed(cache, juce::AffineTransform::scale(1 / cacheScale));
    }
    void draw(juce::Graphics& g) {
        g.fillAll(col::well); if (!v.ok) return; const auto& p = *v.shown; const float W = (float)getWidth();
        const double ov0 = v.overlapStart(), ov1 = v.overlapEnd(), bar = p.barTicks(); const float x0 = xOf(ov0), x1 = xOf(ov1);
        // ruler: project bars, overlap length and tempo
        g.setColour(col::panel2); g.fillRect(0, 0, getWidth(), rulerH());
        const double px = bar / (v.v1 - v.v0) * W; int every = 1; while (px * every < 30) every *= 2;
        g.setFont(cond(11)); for (int n = std::max(0, (int)std::floor(v.v0 / bar)); n * bar <= v.v1; n++) { if (n % every) continue; const float x = xOf(n * bar); g.setColour(col::line2); g.fillRect(x, (float)rulerH() - 10, 1.f, 10.f); g.setColour(col::ink3); if (x > 74) g.drawText(juce::String(n + 1), juce::Rectangle<float>(x + 3, (float)rulerH() - 13, 40, 13), juce::Justification::centredLeft, false); }
        g.setColour(col::ink2); g.drawText("Takt im Projekt", 5, rulerH() - 13, 70, 13, juce::Justification::centredLeft, false);
        if (x1 > x0 && !(v.sp.kind == Spec::Cut)) { g.setColour(col::acc.withAlpha(.25f)); g.fillRect(x0, 0.f, x1 - x0, (float)rulerH()); g.setColour(col::acc); g.fillRect(x0, 0.f, x1 - x0, 2.f); const double n = (ov1 - ov0) / bar; g.setColour(col::ink); g.setFont(cond(12, true)); g.drawText(lengthText(ov1 - ov0), juce::Rectangle<float>(std::max(0.f, (x0 + x1) / 2 - 40), 2, 80, 12), juce::Justification::centred, false); }
        else if (v.sp.kind == Spec::Cut) { g.setColour(col::ink); g.setFont(cond(12, true)); g.drawText("Schnitt", juce::Rectangle<float>(x0 - 40, 2, 80, 12), juce::Justification::centred, false); }
        { const double t0 = v.tempo0, t1 = v.tempo1; const bool same = std::abs(t1 - t0) < .05;
          juce::String t = same ? num(t1) + " BPM" : num(t0) + juce::String::fromUTF8(" \xe2\x86\x92 ") + num(t1) + " BPM"; g.setFont(cond(12)); const float tw = juce::GlyphArrangement::getStringWidth(cond(12), t) + 12; g.setColour(col::panel); g.fillRoundedRectangle(W - tw - 4, 2, tw, 15, 3); g.setColour(same ? col::ink2 : col::ink); g.drawText(t, juce::Rectangle<float>(W - tw - 4, 2, tw, 15), juce::Justification::centred, false); }
        for (int l = 0; l < 2; l++) lane(g, l == 1);
        // overlap across both lanes, with its edges
        if (x1 > x0) for (int l = 0; l < 2; l++) { const auto r = block(l == 1).toFloat().withTrimmedTop(headH()); g.setColour(col::acc.withAlpha(.07f)); g.fillRect(x0, r.getY(), x1 - x0, r.getHeight()); }
        for (float x : { x0, x1 }) {
            const auto top = (float)block(false).getY() + headH(), bottom = (float)block(true).getBottom(), mid = (float)wave(false).getCentreY(); g.setColour(col::acc); g.fillRect(x - 1, top, 2.f, bottom - top);
            if (v.overlapping()) { g.fillRoundedRectangle(x - 6, mid - 14, 12, 28, 4); g.setColour(col::accInk); g.fillRect(x - 2.5f, mid - 8, 1.5f, 16.f); g.fillRect(x + 1.f, mid - 8, 1.5f, 16.f); }
        }
        grips(g); if (!compact()) legend(g);
    }
    /** what can be taken hold of: b itself, and a sentence about it until somebody has done it */
    void grips(juce::Graphics& g) {
        const auto* b = v.find(*v.shown, ub()); if (!b) return; const auto w = wave(true).toFloat();
        if (!v.songOf(*v.shown, ua())) {
            if (!v.needGrid) return; g.setFont(font(12, true)); const juce::String why = "Erst Tempo eintippen, dann lässt sich der Übergang ziehen"_u; const float tw = std::min((float)getWidth() - 12, juce::GlyphArrangement::getStringWidth(font(12, true), why) + 20);
            const auto r = juce::Rectangle<float>(((float)getWidth() - tw) / 2, w.getCentreY() - 17, tw, 34); g.setColour(col::acc); g.fillRoundedRectangle(r, 5); g.setColour(col::accInk); g.drawFittedText(why, r.reduced(6, 1).toNearestInt(), juce::Justification::centred, 2, .9f); return;
        }
        const float x = juce::jlimit(4.f, std::max(4.f, (float)getWidth() - 40), xOf(b->t) + 10), y = w.getCentreY();
        const auto pill = juce::Rectangle<float>(x, y - 9, 34, 18); g.setColour(juce::Colour(0xe0141215)); g.fillRoundedRectangle(pill, 9); g.setColour(colB); g.drawRoundedRectangle(pill, 9, 1.2f);
        juce::Path t; t.addTriangle(x + 6, y, x + 13, y - 4.5f, x + 13, y + 4.5f); t.addTriangle(x + 28, y, x + 21, y - 4.5f, x + 21, y + 4.5f); g.fillPath(t); g.fillRect(x + 13, y - .75f, 8.f, 1.5f);
        if (knowsDragging()) return;
        const juce::String text = !v.overlapping() ? "Song B ziehen: wo gewechselt wird"_u : getWidth() >= 620 ? "Song B mit der Maus verschieben  ·  rote Griffe ziehen: Länge"_u : "B ziehen  ·  rote Griffe: Länge"_u;
        g.setFont(font(12, true)); const float tw = std::min((float)getWidth() - 8, juce::GlyphArrangement::getStringWidth(font(12, true), text) + 16); const auto r = juce::Rectangle<float>(((float)getWidth() - tw) / 2, w.getBottom() - 30, tw, 19);
        g.setColour(col::ink); g.fillRoundedRectangle(r, 4); g.setColour(juce::Colour(0xff201c20)); g.drawText(text, r, juce::Justification::centred, true);
    }
    void lane(juce::Graphics& g, bool b) {
        const auto& p = *v.shown; const auto colour = b ? colB : colA; const auto* main = v.find(p, b ? ub() : ua()); if (!main) return;
        const auto blk = block(b); const auto w = wave(b).toFloat(); const auto sample = p.sample(main->sample); const auto peaks = v.s.peaks(main->sample); const auto* song = v.songOf(p, main->uid);
        g.setColour(col::panel); g.fillRect(blk.withHeight(headH()));
        // header: letter, name, where the tempo goes, key; the buttons for tempo and grid sit at the right
        const auto group = v.stems(p, *main);
        auto h = blk.withHeight(headH()).reduced(4, 0); const auto badge = h.removeFromLeft(16).withSizeKeepingCentre(16, 16).toFloat(); g.setColour(colour); g.fillRoundedRectangle(badge, 3); g.setColour(juce::Colour(0xff141215)); g.setFont(font(12, true)); g.drawText(b ? "B" : "A", badge, juce::Justification::centred, false);
        h.removeFromLeft(6); h.removeFromRight(std::max(0, getWidth() + getX() - (b ? v.tempoB : v.tempoA).getX() + 2));
        juce::String facts; if (song) { const double to = b ? v.tempo1 : v.tempo0; const auto* m = v.lane(b); if (main->warp && m && std::abs(to - song->bpm * main->rate) > .05) facts << juce::String::fromUTF8("\xe2\x86\x92 ") << num(to) << " BPM"; if (song->root >= 0) facts << (facts.isEmpty() ? "" : "  \xc2\xb7  "_u) << ui::song::keyText(song->root, song->minor, song->keySure); }
        juce::String name = sample ? str(sample->name) : str(main->sample); if (group.size() > 1) name << " \xc2\xb7 "_u << (int)group.size() << " Stems";
        const float fw = facts.isEmpty() ? 0 : juce::GlyphArrangement::getStringWidth(font(12), facts) + 8; const int nw = (int)juce::GlyphArrangement::getStringWidth(font(13, true), name) + 6;
        g.setColour(col::ink); g.setFont(font(13, true)); g.drawText(name, h.removeFromLeft(std::min(nw, std::max(60, h.getWidth() - (int)fw))), juce::Justification::centredLeft, true);
        h.removeFromLeft(6); g.setColour(col::ink2); g.setFont(font(12)); if (h.getWidth() > 30) g.drawText(facts, h, juce::Justification::centredLeft, true);
        g.setColour(col::desk); g.fillRect(blk.withTrimmedTop(headH()).withHeight(stripH()));
        // the clips of this song: the chosen one and whatever the transition split off it
        std::vector<const tk::PClip*> clips; for (auto& c : p.clips) if (v.member(c, b)) clips.push_back(&c);
        const float mid = w.getCentreY(), half = w.getHeight() / 2 - 2;
        std::vector<std::shared_ptr<const Peaks>> parts; for (const auto* c : group) if (c->uid != main->uid) if (auto pk = v.s.peaks(c->sample)) parts.push_back(pk);
        auto range = [&](int from, int to) { auto r = peaks->range(from, to); for (auto& q : parts) { const auto x = q->range(from, to); r.first += x.first; r.second += x.second; } return r; };
        if (const auto* m = v.lane(b); m && peaks && sample) {   // the rest of the song, faintly: where else it could come in or leave
            juce::RectangleList<float> ghost; for (int x = 0; x < getWidth(); x++) { const double t = tickAt((float)x); if (t >= main->t && t < main->t + main->d) continue; const double f0 = m->sec(t) * sample->sampleRate, f1 = m->sec(tickAt((float)x + 1)) * sample->sampleRate; if (f1 <= 0 || f0 >= peaks->frames) continue; auto [lo, hi] = range((int)std::max(0.0, f0), (int)std::max(f0 + 1, f1)); ghost.addWithoutMerging({ (float)x, mid - std::min(1.f, hi) * half, 1.f, std::max(1.f, (std::min(1.f, hi) - std::max(-1.f, lo)) * half) }); }
            g.setColour(colour.withAlpha(.11f)); g.fillRectList(ghost);
        }
        for (const auto* c : clips) {
            const auto* m = v.mapFor(c->uid); if (!m) continue; const float cx0 = xOf(c->t), cx1 = xOf(c->t + c->d);
            const auto box = juce::Rectangle<float>(cx0, w.getY() + 1, cx1 - cx0, w.getHeight() - 2); g.setColour(colour.withAlpha(.09f)); g.fillRoundedRectangle(box, 3); g.setColour(colour.withAlpha(.35f)); g.drawRoundedRectangle(box, 3, 1);
            if (peaks && sample) {
                juce::RectangleList<float> dim, lit; const int from = (int)std::floor(std::max(0.f, cx0)), to = (int)std::ceil(std::min((float)getWidth(), cx1));
                for (int x = from; x < to; x++) {
                    const double t = tickAt((float)x), t2 = tickAt((float)x + 1); double f0 = m->sec(t) * sample->sampleRate, f1 = m->sec(t2) * sample->sampleRate; if (f1 < f0) std::swap(f0, f1); if (f1 < 0 || f0 >= peaks->frames) continue;
                    if (c->reverse) { const double a = peaks->frames - f1; f1 = peaks->frames - f0; f0 = a; }
                    auto [lo, hi] = range((int)std::max(0.0, f0), (int)std::max(f0 + 1, f1)); const float g1 = std::min(1.2f, levelAt(*c, t - c->t));
                    dim.addWithoutMerging({ (float)x, mid - juce::jlimit(0.f, 1.f, hi) * half, 1.f, std::max(1.f, (juce::jlimit(0.f, 1.f, hi) - juce::jlimit(-1.f, 0.f, lo)) * half) });
                    const float a = juce::jlimit(0.f, 1.f, hi * g1), z = juce::jlimit(-1.f, 0.f, lo * g1); lit.addWithoutMerging({ (float)x, mid - a * half, 1.f, std::max(1.f, (a - z) * half) });
                }
                g.setColour(colour.withAlpha(.2f)); g.fillRectList(dim); g.setColour(colour.withAlpha(.75f)); g.fillRectList(lit);
            }
        }
        if (song) { g.setColour(juce::Colour(0xc8141215)); g.fillRect(w.withHeight(14)); }   // a calm band for the numbers
        // beat grid, bar numbers and sections of the song
        if (song && v.lane(b)) {
            const int bpb = std::max(1, song->beatsPerBar); const double b0 = v.beatOfTick(b, std::max(v.v0, main->t)), b1 = v.beatOfTick(b, std::min(v.v1, main->t + main->d));
            const double pxBeat = std::abs(xOf(v.tickOfBeat(b, b0 + 1)) - xOf(v.tickOfBeat(b, b0))); int every = 1; while (pxBeat * bpb * every < 26) every *= 2;
            for (size_t i = 0; i < song->sections.size(); i++) {
                const auto& sec = song->sections[i]; const float sx = xOf(v.tickOfBeat(b, sec.beat)), ex = i + 1 < song->sections.size() ? xOf(v.tickOfBeat(b, song->sections[i + 1].beat)) : xOf(main->t + main->d);
                const float lx = std::max({ sx, xOf(main->t), 0.f }), rx = std::min({ ex, xOf(main->t + main->d), (float)getWidth() }); if (rx - lx < 2) continue;
                int hash = 0; for (char ch : sec.name) hash += (unsigned char)ch; const auto sc = hex(tk::ops::kPalette[hash % 10]); g.setColour(sc.withAlpha(.35f)); g.fillRect(lx, w.getY() - stripH(), rx - lx - 1, (float)stripH()); g.setColour(sc); g.fillRect(lx, w.getY() - stripH(), 2.f, (float)stripH());
                if (rx - lx > 24) { g.setColour(col::ink); g.setFont(cond(11, true)); g.drawText(str(sec.name), juce::Rectangle<float>(lx + 6, w.getY() - stripH(), rx - lx - 8, (float)stripH()), juce::Justification::centredLeft, true); }
            }
            if (pxBeat > 1.5) for (int beat = (int)std::ceil(b0 - 1e-6); beat <= (int)std::floor(b1 + 1e-6); beat++) {
                const bool one = wrap(beat, bpb) < .5; if (!one && pxBeat < 6) continue; const float x = xOf(v.tickOfBeat(b, beat)); g.setColour(col::ink.withAlpha(one ? .28f : .09f)); g.fillRect(x, w.getY(), 1.f, w.getHeight());
                const int n = (int)std::floor((double)beat / bpb); if (one && n >= 0 && n % every == 0 && x > 76) { g.setColour(col::ink2); g.setFont(cond(11)); g.drawText(juce::String(n + 1), juce::Rectangle<float>(x + 3, w.getY() + 1, 22, 12), juce::Justification::centredLeft, false); }
            }
        }
        // the curves this transition draws
        for (const auto* c : clips) {
            const float cx0 = std::max(0.f, xOf(c->t)), cx1 = std::min((float)getWidth(), xOf(c->t + c->d)); if (cx1 - cx0 < 2) continue;
            auto line = [&](juce::Colour cc, float thick, bool dashed, auto&& y) {
                juce::Path path; path.startNewSubPath(cx0, y(std::max(0.0, tickAt(cx0) - c->t))); for (float x = cx0 + 2; x < cx1; x += 2) path.lineTo(x, y(tickAt(x) - c->t)); path.lineTo(cx1, y(std::min(c->d, tickAt(cx1) - c->t)));
                const juce::PathStrokeType st(thick, juce::PathStrokeType::curved); if (dashed) { juce::Path d; const float len[] = { 5, 4 }; st.createDashedStroke(d, path, len, 2); g.setColour(cc); g.fillPath(d); } else { g.setColour(juce::Colours::black.withAlpha(.45f)); g.strokePath(path, juce::PathStrokeType(thick + 1.6f)); g.setColour(cc); g.strokePath(path, st); }
            };
            const float lo = curveLow(w), hi = curveHigh(w);
            auto amp = [&](float linear) { return lo - juce::jlimit(0.f, 1.02f, linear) * (lo - hi); };
            line(col::ink, 1.8f, false, [&](double x) { return amp(levelAt(*c, x)); });
            if (tk::clipEnv(*c, "eqL")) line(col::green, 2.2f, false, [&](double x) { return amp(juce::Decibels::decibelsToGain(tk::envReal(*c, "eqL", x), -39.9f)) + 2; });
            if (tk::clipEnv(*c, "eqM")) line(col::ink2, 1.2f, true, [&](double x) { return amp(juce::Decibels::decibelsToGain(tk::envReal(*c, "eqM", x), -39.9f)); });
            if (tk::clipEnv(*c, "eqH")) line(col::ink3, 1.2f, true, [&](double x) { return amp(juce::Decibels::decibelsToGain(tk::envReal(*c, "eqH", x), -39.9f)) - 2; });
            if (tk::clipEnv(*c, "filter")) line(col::acc, 2.f, false, [&](double x) { return (lo + hi) / 2 - tk::envReal(*c, "filter", x) * (lo - hi) / 2; });
            if (tk::clipEnv(*c, "speed")) line(violet(), 2.f, false, [&](double x) { return amp(tk::envReal(*c, "speed", x) * .5f); });
            if (tk::clipEnv(*c, "pitch")) line(violet(), 1.4f, true, [&](double x) { return (lo + hi) / 2 - tk::envReal(*c, "pitch", x) / 12 * (lo - hi) / 2; });
            if (tk::clipEnv(*c, "pan")) line(col::ink2, 1.f, true, [&](double x) { return (lo + hi) / 2 - tk::envReal(*c, "pan", x) * (lo - hi) / 2; });
        }
        // automation clips the transition added for this song's insert
        const auto& was = v.base(); int labels = 0;
        for (auto& c : p.clips) {
            if (c.type != tk::PClip::Auto || c.mute || c.ref < 0 || v.find(was, c.uid)) continue; const auto& a = p.autos[(size_t)c.ref]; const auto k = a.addr.kind;
            const bool mine = (k == tk::ParamAddr::InsVol || k == tk::ParamAddr::InsPan || k == tk::ParamAddr::InsWidth || k == tk::ParamAddr::InsEqL || k == tk::ParamAddr::InsEqM || k == tk::ParamAddr::InsEqH || k == tk::ParamAddr::Send || k == tk::ParamAddr::FxMix || k == tk::ParamAddr::FxParam || k == tk::ParamAddr::InsOn || k == tk::ParamAddr::FxOn) && a.addr.a == main->insert;
            if (!mine) continue; const float cx0 = std::max(0.f, xOf(c.t)), cx1 = std::min((float)getWidth(), xOf(c.t + c.d)); if (cx1 - cx0 < 2) continue;
            auto at = [&](float x) { return curveLow(w) - a.value(tickAt(x) - c.t + c.off) * (curveLow(w) - curveHigh(w)); }; juce::Path path; path.startNewSubPath(cx0, at(cx0)); for (float x = cx0 + 2; x <= cx1; x += 2) path.lineTo(x, at(x));
            juce::Path d; const float len[] = { 6, 3 }; juce::PathStrokeType(1.5f).createDashedStroke(d, path, len, 2); g.setColour(violet()); g.fillPath(d);
            g.setFont(cond(11)); g.drawText(str(tk::ops::displayName(p, a.addr)), juce::Rectangle<float>(cx0 + 3, curveHigh(w) + 12 * (float)labels++, 150, 12), juce::Justification::centredLeft, true);
        }
        if (song) { const auto r = juce::Rectangle<float>(2, w.getY() + 1, 72, 13); g.setColour(juce::Colour(0xd0141215)); g.fillRoundedRectangle(r, 3); g.setColour(colour); g.setFont(cond(11)); g.drawText("Takt im Song", r, juce::Justification::centred, false); }
        // suggested places to leave (a) or to come in (b)
        const auto marks = v.marks(b);
        for (size_t i = 0; i < marks.size(); i++) { const float x = xOf(marks[i]); if (x < -6 || x > (float)getWidth() + 6) continue; juce::Path t; const float y = w.getBottom(); t.addTriangle(x - 6, y, x + 6, y, x, y - 9); g.setColour(juce::Colours::black.withAlpha(.5f)); g.strokePath(t, juce::PathStrokeType(2)); g.setColour(i == 0 ? col::ink : col::ink.withAlpha(.55f)); g.fillPath(t); }
        if (!song) { g.setColour(col::ink); g.setFont(font(13)); g.drawFittedText(v.analysing() ? "Takt und Tonart werden erkannt …"_u : "Kein Takt erkannt: oben auf „Tempo eingeben“ klicken"_u, w.reduced(8, 2).toNearestInt(), juce::Justification::centredTop, 2, .85f); }
    }
    // curves stay between these: the top of a lane belongs to the bar numbers
    static float curveHigh(juce::Rectangle<float> w) { return w.getY() + std::max(17.f, w.getHeight() * .12f); }
    static float curveLow(juce::Rectangle<float> w) { return w.getBottom() - std::max(3.f, w.getHeight() * .08f); }
    static juce::Colour violet() { return juce::Colour(0xffc4a7ff); }
    juce::String lengthText(double ticks) const {
        const double n = std::round(ticks / v.shown->barTicks() * 4) / 4; if (n < 1) { const int beats = std::max(1, (int)std::lround(ticks / tk::kPPQ)); return juce::String(beats) + (beats == 1 ? " Schlag" : " Schläge"_u); }
        return num(n, 2) + (n == 1 ? " Takt" : " Takte");
    }
    void legend(juce::Graphics& g) {
        const auto& p = *v.shown; bool bass = false, filter = false, speed = false, other = false, autos = false, dots = false;
        for (auto& c : p.clips) if (c.uid == ua() || c.uid == ub()) { bass |= tk::clipEnv(c, "eqL") != nullptr; filter |= tk::clipEnv(c, "filter") != nullptr; speed |= tk::clipEnv(c, "speed") != nullptr; other |= tk::clipEnv(c, "eqM") || tk::clipEnv(c, "eqH"); } else if (c.type == tk::PClip::Auto && c.ref >= 0 && p.autos[(size_t)c.ref].addr.kind != tk::ParamAddr::Tempo && !v.find(v.base(), c.uid)) autos = true;
        dots = !v.marks(false).empty() || !v.marks(true).empty();
        auto r = juce::Rectangle<int>(8, getHeight() - legendH(), getWidth() - 16, legendH()); g.setFont(cond(11));
        auto item = [&](const char* text, juce::Colour c, bool triangle = false) { const auto t = juce::String::fromUTF8(text); const int w = (int)juce::GlyphArrangement::getStringWidth(cond(11), t) + 30; if (r.getWidth() < w) return; auto q = r.removeFromLeft(w); g.setColour(c); const auto m = q.removeFromLeft(14).toFloat(); if (triangle) { juce::Path tp; tp.addTriangle(m.getX() + 2, m.getCentreY() + 4, m.getX() + 12, m.getCentreY() + 4, m.getX() + 7, m.getCentreY() - 4); g.fillPath(tp); } else g.fillRect(m.getX(), m.getCentreY() - 1, 12.f, 2.f); g.setColour(col::ink2); g.drawText(t, q.withTrimmedLeft(4), juce::Justification::centredLeft, false); };
        item("Lautst\xc3\xa4rke", col::ink); if (bass) item("Bass", col::green); if (filter) item("Filter", col::acc); if (speed) item("Tempo", violet()); if (other) item("Mitten / H\xc3\xb6hen", col::ink3); if (autos) item("Effekte", violet()); if (dots) item("guter Ein-/Ausstieg", col::ink, true);
    }
    int64_t ua() const { return v.ua; } int64_t ub() const { return v.ub; }

    float markerHit(bool b, juce::Point<float> p, double& tick) const { if (p.y < (float)wave(b).getBottom() - 12 || p.y > (float)wave(b).getBottom() + 1) return -1; for (double t : v.marks(b)) if (std::abs(xOf(t) - p.x) < 7) { tick = t; return xOf(t); } return -1; }
    Drag zone(juce::Point<float> p) const {
        if (p.y < rulerH()) return Ruler; const bool b = p.y >= (float)block(true).getY(); if (std::abs(p.x - xOf(v.overlapEnd())) < kEdge && v.overlapping()) return EndA; if (std::abs(p.x - xOf(v.overlapStart())) < kEdge) return v.overlapping() ? Start : MoveB; return b ? MoveB : Pan;
    }
    void mouseMove(const juce::MouseEvent& e) override {
        if (!v.ok) return; double t; const bool b = e.position.y >= (float)block(true).getY(); const auto z = zone(e.position); const bool one = (b ? v.oneB : v.oneA) && e.y >= rulerH();
        setMouseCursor(one ? juce::MouseCursor::CrosshairCursor : markerHit(b, e.position, t) >= 0 ? juce::MouseCursor::PointingHandCursor : z == EndA || z == Start ? juce::MouseCursor::LeftRightResizeCursor : z == MoveB ? juce::MouseCursor::DraggingHandCursor : juce::MouseCursor::NormalCursor);
        v.s.hint(one ? "Auf den Schlag klicken, der die Eins ist"_u : z == MoveB ? "B ziehen: taktweise, mit Umschalt Schlag für Schlag, mit Alt frei"_u : z == EndA ? "Ende ziehen: Länge des Übergangs"_u : z == Start ? "Anfang ziehen: Länge des Übergangs, die Songs bleiben liegen"_u : z == Ruler ? "Klick: ab hier anhören  ·  Ziehen: verschieben  ·  Strg+Mausrad: Zoom"_u : "Ziehen: Ansicht verschieben  ·  Strg+Mausrad: Zoom"_u);
    }
    void mouseDown(const juce::MouseEvent& e) override {
        v.grabKeyboardFocus(); drag = None; moved = false; if (!v.ok || e.mods.isPopupMenu()) { if (v.ok && e.mods.isPopupMenu()) menu(e.position); return; }
        const bool b = e.position.y >= (float)block(true).getY();
        if (e.y >= rulerH()) {
            if ((b ? v.oneB : v.oneA) && v.songOf(*v.shown, b ? ub() : ua())) { v.setOne(b, std::round(v.beatOfTick(b, tickAt(e.position.x)))); (b ? v.oneB : v.oneA) = false; v.refreshControls(); return; }
            double t; if (markerHit(b, e.position, t) >= 0) { if (b) v.placeEntry(std::round(v.beatOfTick(true, t))); else v.placeExit(std::round(v.beatOfTick(false, t))); v.keepVisible(); return; }
        }
        drag = zone(e.position); downX = e.position.x; downV0 = v.v0; downV1 = v.v1; start = drag == EndA ? v.overlapEnd() : v.overlapStart(); startBeat = v.sp.exit > -1e8 ? v.sp.exit : v.exitBeat();
    }
    void mouseDrag(const juce::MouseEvent& e) override {
        if (drag == None) return; const float dx = e.position.x - downX; if (!moved && std::abs(dx) < 3) return; moved = true; const double dt = dx / (double)std::max(1, getWidth()) * (downV1 - downV0);
        if (drag == Pan || drag == Ruler) { v.v0 = downV0 - dt; v.v1 = downV1 - dt; stale(); return; }
        const bool beats = e.mods.isShiftDown(), freeDrag = e.mods.isAltDown(); const auto* ga = v.songOf(*v.shown, ua()); if (!ga) { if (!v.needGrid) { v.needGrid = true; v.refreshControls(); stale(); } return; }   // nothing to place against: say why
        const double unit = beats ? 1 : std::max(1, ga->beatsPerBar);
        if (drag == MoveB) {   // b slides along a: whole bars of a, or a suggested place nearby
            const double perBeat = std::max(1e-3, v.tickOfBeat(false, startBeat + 1) - v.tickOfBeat(false, startBeat)); double beat = startBeat + dt / perBeat;
            if (!freeDrag) { beat = std::round(beat / unit) * unit; for (double m : v.marks(false)) if (std::abs(xOf(m) - xOf(start + dt)) < 8) beat = std::round(v.beatOfTick(false, m)); }
            v.placeExit(beat);
        } else {
            double t = start + dt; if (!freeDrag) t = v.tickOfBeat(false, std::round(v.beatOfTick(false, t) / unit) * unit);
            if (drag == EndA) v.endAt(t); else v.startAt(t);
        }
        v.s.hint("Übergang: "_u + lengthText(v.overlapEnd() - v.overlapStart()));
    }
    void mouseUp(const juce::MouseEvent& e) override {
        const auto d = drag; drag = None; if (d == Ruler && !moved) { const double t = std::max(0.0, tickAt(e.position.x)); if (v.listening || v.s.playing()) v.s.seek(t); }
        if ((d == MoveB || d == Start || d == EndA) && moved) { v.keepVisible(); v.rebuild(); }
    }
    void mouseDoubleClick(const juce::MouseEvent& e) override { if (e.y < rulerH()) { v.fit(); stale(); } }
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override {
        if (!v.ok) return; const double span = v.v1 - v.v0;
        if (e.mods.isCommandDown()) { const double at = tickAt(e.position.x), n = juce::jlimit(v.shown->barTicks() * 2, v.shown->barTicks() * 400, span * (w.deltaY > 0 ? .8 : 1.25)), f = e.position.x / (double)std::max(1, getWidth()); v.v0 = at - n * f; v.v1 = v.v0 + n; }
        else { const double d = -(std::abs(w.deltaX) > std::abs(w.deltaY) ? w.deltaX : w.deltaY) * span * .25; v.v0 += d; v.v1 += d; }
        stale();
    }
    void menu(juce::Point<float> pos) {
        const bool b = pos.y >= (float)block(true).getY(); if (pos.y < rulerH()) return; const auto* song = v.songOf(*v.shown, b ? ub() : ua()); juce::Component::SafePointer<TransitionView> self(&v); const double beat = song ? std::round(v.beatOfTick(b, tickAt(pos.x))) : 0;
        Menu m; m.head(b ? "Song B" : "Song A");
        m.item("Dieser Schlag ist die Eins", [self, b, beat] { if (self) self->setOne(b, beat); }, song != nullptr);
        m.item("Halbes Tempo", [self, b] { if (self) self->halveTempo(b); }, song != nullptr).item("Doppeltes Tempo", [self, b] { if (self) self->doubleTempo(b); }, song != nullptr);
        m.item("Tempo eingeben …"_u, [self, b] { if (self) self->askTempo(b); });
        m.sep().item("Ansicht einpassen", [self] { if (self) { self->fit(); self->canvas->stale(); } }); m.show();
    }
};

// ---------------------------------------------------------------- kind tiles: a small picture of what the two songs do
struct TransitionView::Tile : juce::Button {
    Spec::Kind kind; TransitionView& v;
    Tile(TransitionView& x, Spec::Kind k) : juce::Button(str(tk::mix::kindName(k))), kind(k), v(x) { setWantsKeyboardFocus(false); setTitle(getButtonText()); setTooltip(str(tk::mix::kindHint(k))); onClick = [this] { v.setKind(kind); }; }
    void mouseEnter(const juce::MouseEvent& e) override { juce::Button::mouseEnter(e); const auto h = str(tk::mix::kindHint(kind)); if (h.isNotEmpty()) v.s.hint(h); }
    void paintButton(juce::Graphics& g, bool over, bool) override {
        const bool on = getToggleState(); auto r = getLocalBounds().toFloat().reduced(1);
        g.setColour(on ? col::panel2 : over ? col::panel2.withAlpha(.6f) : col::desk); g.fillRoundedRectangle(r, 5); if (on) { g.setColour(col::acc); g.drawRoundedRectangle(r.reduced(.5f), 5, 2); }
        auto label = r.removeFromBottom(getHeight() < 56 ? 14 : 18); g.setColour(on ? col::ink : col::ink2); g.setFont(cond(getHeight() < 56 ? 11.f : 12.5f, on)); g.drawFittedText(getButtonText(), label.toNearestInt().translated(0, -1), juce::Justification::centred, 1, .75f);
        const auto q = r.reduced(8, getHeight() < 56 ? 3.f : 6.f); g.setColour(col::well); g.fillRoundedRectangle(q.expanded(3, 2), 3); picture(g, q.reduced(1, 2));
    }
    void picture(juce::Graphics& g, juce::Rectangle<float> q) const {
        auto at = [&](float x, float y) { return juce::Point<float>(q.getX() + x * q.getWidth(), q.getBottom() - y * q.getHeight()); };
        auto curve = [&](juce::Colour c, float x0, float x1, auto&& f, bool dashed = false, float thick = 1.8f) { juce::Path p; for (int i = 0; i <= 24; i++) { const float x = x0 + (x1 - x0) * (float)i / 24; const auto pt = at(x, f(x)); if (i) p.lineTo(pt); else p.startNewSubPath(pt); } if (dashed) { juce::Path d; const float len[] = { 3, 2.5f }; juce::PathStrokeType(1.5f).createDashedStroke(d, p, len, 2); g.setColour(c); g.fillPath(d); } else { g.setColour(c); g.strokePath(p, juce::PathStrokeType(thick, juce::PathStrokeType::curved, juce::PathStrokeType::rounded)); } };
        auto fill = [&](juce::Colour c, float x0, float x1, auto&& f) { juce::Path p; p.startNewSubPath(at(x0, 0)); for (int i = 0; i <= 24; i++) { const float x = x0 + (x1 - x0) * (float)i / 24; p.lineTo(at(x, f(x))); } p.lineTo(at(x1, 0)); p.closeSubPath(); g.setColour(c.withAlpha(.18f)); g.fillPath(p); };
        const float pi = juce::MathConstants<float>::pi;
        auto full = [](float) { return .92f; };
        switch (kind) {
        case Spec::Blend: { auto a = [&](float x) { return .92f * std::cos(x * pi / 2); }; auto b = [&](float x) { return .92f * std::sin(x * pi / 2); }; fill(colA, 0, 1, a); fill(colB, 0, 1, b); curve(colA, 0, 1, a); curve(colB, 0, 1, b); break; }
        case Spec::BassSwap: { auto a = [](float x) { return x < .7f ? .92f : .92f * (1 - x) / .3f; }; auto b = [](float x) { return x > .3f ? .92f : .92f * x / .3f; }; curve(colA, 0, 1, a); curve(colB, 0, 1, b);
            auto ba = [](float x) { return x < .46f ? .55f : x > .54f ? .06f : .55f - (x - .46f) / .08f * .49f; }; auto bb = [](float x) { return x < .46f ? .06f : x > .54f ? .55f : .06f + (x - .46f) / .08f * .49f; }; fill(colA, 0, .5f, ba); fill(colB, .5f, 1, bb); curve(colA, 0, 1, ba, true); curve(colB, 0, 1, bb, true); break; }
        case Spec::Filter: { auto a = [](float x) { return x < .3f ? .92f : .92f * (1 - std::pow((x - .3f) / .7f, 2.f)); }; auto b = [](float x) { return x > .7f ? .92f : .92f * (1 - std::pow((.7f - x) / .7f, 2.f)); }; fill(colA, 0, 1, a); fill(colB, 0, 1, b); curve(colA, 0, 1, a); curve(colB, 0, 1, b);
            g.setColour(col::acc); juce::Path p; p.startNewSubPath(at(.08f, .18f)); p.lineTo(at(.38f, .18f)); p.quadraticTo(at(.55f, .62f), at(.62f, .45f)); p.quadraticTo(at(.72f, .1f), at(.82f, .04f)); g.strokePath(p, juce::PathStrokeType(2)); break; }
        case Spec::EchoOut: { curve(colA, 0, .42f, full); for (int i = 0; i < 5; i++) { const float x = .48f + (float)i * .1f, h = .8f * std::pow(.66f, (float)i); g.setColour(colA.withAlpha(1.f - (float)i * .16f)); g.drawLine({ at(x, 0), at(x, h) }, 2.5f); } auto b = [](float x) { return x < .7f ? (x - .42f) / .28f * .92f : .92f; }; curve(colB, .42f, 1, b); break; }
        case Spec::Brake: { auto a = [](float x) { return x < .3f ? .75f : .75f * std::max(0.f, 1 - std::pow((x - .3f) / .42f, 2.f)); }; fill(colA, 0, .72f, a); curve(colA, 0, .72f, a); curve(colB, .72f, 1, full); g.setColour(colB); g.drawLine({ at(.72f, 0), at(.72f, .92f) }, 1.8f); break; }
        case Spec::BackSpin: { curve(colA, 0, .36f, [](float) { return .7f; }); const auto c = at(.53f, .5f); const float R = std::min(q.getHeight() * .36f, q.getWidth() * .16f); juce::Path p; p.addCentredArc(c.x, c.y, R, R, 0, pi * .5f, -pi * 1.05f, true); g.setColour(colA); g.strokePath(p, juce::PathStrokeType(2)); const float ex = c.x + R * std::sin(-pi * 1.05f), ey = c.y - R * std::cos(-pi * 1.05f); juce::Path t; t.addTriangle(ex - 5, ey - 1, ex + 2, ey - 5, ex + 2, ey + 4); g.fillPath(t); curve(colB, .72f, 1, full); g.setColour(colB); g.drawLine({ at(.72f, 0), at(.72f, .92f) }, 1.8f); break; }
        case Spec::LoopRoll: { float x = 0; for (float w : { .2f, .2f, .1f, .1f, .05f, .05f, .05f }) { g.setColour(colA.withAlpha(.3f)); const auto a = at(x, .75f), b = at(x + w, 0); g.fillRect(juce::Rectangle<float>(a, b).withTrimmedRight(1.5f)); g.setColour(colA); g.fillRect(a.x, a.y, std::max(1.f, b.x - a.x - 1.5f), 2.f); x += w; } curve(colB, .76f, 1, full); g.setColour(colB); g.drawLine({ at(.76f, 0), at(.76f, .92f) }, 1.8f); break; }
        case Spec::Cut: { fill(colA, 0, .5f, full); fill(colB, .5f, 1, full); curve(colA, 0, .49f, full); curve(colB, .51f, 1, full); g.setColour(colA); g.drawLine({ at(.49f, 0), at(.49f, .92f) }, 1.8f); g.setColour(colB); g.drawLine({ at(.51f, 0), at(.51f, .92f) }, 1.8f); break; }
        default: break;
        }
    }
};

struct TransitionView::Amount : juce::Component, juce::SettableTooltipClient {
    TransitionView& v; explicit Amount(TransitionView& x) : v(x) { setMouseCursor(juce::MouseCursor::LeftRightResizeCursor); setTitle("Stärke"_u); setTooltip("Wie drastisch der Übergang ist"_u); }
    void paint(juce::Graphics& g) override {
        g.setOpacity(isEnabled() ? 1.f : .35f); auto r = getLocalBounds().toFloat(); g.setColour(col::ink2.withMultipliedAlpha(isEnabled() ? 1.f : .4f)); g.setFont(font(12)); g.drawText("Stärke"_u, r.removeFromLeft(44), juce::Justification::centredLeft, false);
        const auto t = r.removeFromRight(38); g.drawText(juce::String((int)std::lround(v.sp.amount * 100)) + " %", t, juce::Justification::centredRight, false);
        const auto bar = r.reduced(4, 0).withSizeKeepingCentre(r.getWidth() - 8, 6); g.setColour(col::well); g.fillRoundedRectangle(bar, 3); g.setColour(col::cool.withMultipliedAlpha(isEnabled() ? 1.f : .4f)); g.fillRoundedRectangle(bar.withWidth(std::max(6.f, bar.getWidth() * v.sp.amount)), 3); g.setColour(col::ink.withMultipliedAlpha(isEnabled() ? 1.f : .4f)); g.fillEllipse(juce::Rectangle<float>(12, 12).withCentre({ bar.getX() + bar.getWidth() * v.sp.amount, bar.getCentreY() }));
    }
    void set(const juce::MouseEvent& e) { if (isEnabled()) v.setAmount(juce::jlimit(0.f, 1.f, (e.position.x - 48) / std::max(1.f, (float)getWidth() - 90))); }
    void mouseDown(const juce::MouseEvent& e) override { set(e); } void mouseDrag(const juce::MouseEvent& e) override { set(e); }
    void mouseDoubleClick(const juce::MouseEvent&) override { if (isEnabled()) v.setAmount(.5f); }
};

// ---------------------------------------------------------------- view
TransitionView::TransitionView(Session& x, int64_t a, int64_t b)
    : View(x), ua(a), ub(b),
      bars4(nullptr, "4", "4 Takte Übergang"_u, [this] { setBars(4); }), bars8(nullptr, "8", "8 Takte Übergang"_u, [this] { setBars(8); }), bars16(nullptr, "16", "16 Takte Übergang"_u, [this] { setBars(16); }), bars32(nullptr, "32", "32 Takte Übergang"_u, [this] { setBars(32); }),
      listen("play", "Anhören"_u, "Die Stelle in Schleife anhören (H)"_u, [this] { audition(!listening); }),
      syncBtn(nullptr, "Beat-Sync", "Beide Songs laufen im Takt des Projekts"_u, [this] { setSync(!sp.sync); }),
      rampBtn(nullptr, "Tempo-Rampe", "Das Projekttempo gleitet von A nach B"_u, [this] { setRamp(!sp.ramp); }),
      keyBtn(nullptr, "Tonart anpassen", "B passend zu A transponieren und zurückgleiten"_u, [this] { setMatchKey(!sp.matchKey); }),
      cancelBtn(nullptr, "Abbrechen", "Alles lassen wie es war (Esc)", [this] { reject(); }),
      okBtn(nullptr, "Übernehmen"_u, "Übergang ins Projekt schreiben (Eingabe)"_u, [this] { accept(); }),
      removeBtn(nullptr, "Entfernen", "Den Übergang zwischen diesen beiden Songs ganz zurücknehmen"_u, [this] { remove(); }),
      checkA(nullptr, "Raster prüfen"_u, "Das Taktraster von Song A ist unsicher: nachsehen"_u, [this] { checkGrid(false); }), checkB(nullptr, "Raster prüfen"_u, "Das Taktraster von Song B ist unsicher: nachsehen"_u, [this] { checkGrid(true); }),
      tempoA(nullptr, "", "Tempo von Song A eintippen"_u, [this] { askTempo(false); }), fixA(nullptr, "Takt korrigieren", "Song A: Wenn Taktstriche oder Tempo nicht stimmen"_u, [this] { correct(false, &fixA); }),
      tempoB(nullptr, "", "Tempo von Song B eintippen"_u, [this] { askTempo(true); }), fixB(nullptr, "Takt korrigieren", "Song B: Wenn Taktstriche oder Tempo nicht stimmen"_u, [this] { correct(true, &fixB); }) {
    setName("Übergang"_u); setTitle(getName());
    canvas = std::make_unique<Canvas>(*this); addAndMakeVisible(*canvas); amount = std::make_unique<Amount>(*this); addAndMakeVisible(*amount);
    strip = std::make_unique<Strip>(); for (int k = 0; k < (int)Spec::count; k++) { tiles.push_back(std::make_unique<Tile>(*this, (Spec::Kind)k)); strip->addAndMakeVisible(*tiles.back()); }
    tileView.setViewedComponent(strip.get(), false); tileView.setScrollBarsShown(false, true); tileView.setScrollBarThickness(6); addAndMakeVisible(tileView);
    for (auto* q : { &bars4, &bars8, &bars16, &bars32, &listen, &syncBtn, &rampBtn, &keyBtn, &cancelBtn, &okBtn, &removeBtn, &checkA, &checkB, &tempoA, &fixA, &tempoB, &fixB }) addAndMakeVisible(q);
    const auto *ca = s.clip(ua), *cb = s.clip(ub); if (ca && cb && cb->t < ca->t) { std::swap(ua, ub); std::swap(ca, cb); }
    ok = ca && cb && ca != cb && ca->type == tk::PClip::Audio && cb->type == tk::PClip::Audio && s.p().sample(ca->sample) && s.p().sample(cb->sample);
    if (const auto m = memory().find({ ua, ub }); m != memory().end()) sp = m->second;
    shown = s.project();
    if (!ok) message = "Für einen Übergang braucht es zwei Audio-Clips."_u;
    rebuild();
    fit(); setSize(880, 560); refreshControls(); if (ok) analyse();
}
TransitionView::~TransitionView() {
    quiet = true; for (auto& j : jobs) { j->stop = true; if (j->thread.joinable()) j->thread.join(); }
    if (listening) stopListening(true); if (pending()) gest->cancel(); tileView.setViewedComponent(nullptr, false);
}
std::unique_ptr<View> makeTransition(Session& s, int64_t a, int64_t b) { return std::make_unique<TransitionView>(s, a, b); }

bool TransitionView::overlapping() const { return sp.kind == Spec::Blend || sp.kind == Spec::BassSwap || sp.kind == Spec::Filter; }
/** clips that play song a (b = false) or b: the chosen one and whatever the transition cut off it */
bool TransitionView::member(const tk::PClip& c, bool b) const {
    const auto* main = find(*shown, b ? ub : ua); if (!main || c.type != tk::PClip::Audio || c.sample != main->sample) return false; if (c.uid == main->uid) return true; if (c.uid == ua || c.uid == ub) return false;
    const bool cutOff = std::any_of(c.env.begin(), c.env.end(), [](const tk::PEnv& e) { return e.param.rfind("tx:", 0) == 0; }) || !find(base(), c.uid); const auto* a = find(*shown, ua);
    return b ? !cutOff && c.track == main->track && a && a->sample != c.sample : cutOff || c.track == main->track;
}
/** the choice, written into a project */
void TransitionView::apply(tk::Project& q) {
    Spec spec = sp; if (!overlapping()) spec.length = 0;   // for the effect kinds the length is the effect's: amount decides it
    made = tk::mix::transition(q, ua, ub, spec);
}
/** listening loops in the engine only: the project never knows about it */
void TransitionView::previewRange() { if (!listening || !s.engine()) return; const double bar = shown->barTicks(); s.engine()->setPreviewRange(std::max(0.0, std::floor(overlapStart() / bar + .01) - 2) * bar, (std::ceil(overlapEnd() / bar - .01) + 2) * bar); }
/** the chosen clip first, then whatever belongs to its group at the same time (stems) */
std::vector<const tk::PClip*> TransitionView::stems(const tk::Project& q, const tk::PClip& main) const {
    std::vector<const tk::PClip*> out { &main }; if (!main.group.empty()) for (auto& c : q.clips) if (c.uid != main.uid && c.type == tk::PClip::Audio && c.group == main.group && c.t < main.t + main.d && c.t + c.d > main.t) out.push_back(&c); return out;
}
const tk::PSong* TransitionView::songFor(const tk::Project& q, const tk::PClip& main) const {
    for (const auto* c : stems(q, main)) if (const auto i = q.songs.find(c->sample); i != q.songs.end() && i->second.bpm > 0) return &i->second; return nullptr;
}
double TransitionView::overlapStart() const { const auto* a = find(*shown, ua); const auto* b = find(*shown, ub); return a && b ? std::min(b->t, a->t + a->d) : 0; }
double TransitionView::overlapEnd() const {
    const auto* a = find(*shown, ua); const auto* b = find(*shown, ub); if (!a || !b) return 0; double end = std::max(b->t, a->t + a->d);
    for (auto& c : shown->clips) if (c.uid != ua && c.uid != ub && member(c, false)) end = std::max(end, c.t + c.d);
    return end;
}
double TransitionView::exitBeat() const { return std::round(beatOfTick(false, overlapping() ? overlapStart() : (find(*shown, ub) ? find(*shown, ub)->t : 0))); }
double TransitionView::entryBeat() const { const auto* b = find(*shown, ub); return b ? std::round(beatOfTick(true, b->t)) : 0; }

/** the user changed something: put it into the gesture, so that it is heard at once */
void TransitionView::choose() {
    if (!ok) return; applied = false; message.clear(); quiet = true;
    if (!pending()) gest = s.gesture("Übergang"_u);
    gest->fromStart(Playlist | Autos | Mixer, [this](tk::Project& q) { apply(q); });
    quiet = false; memory()[{ ua, ub }] = sp; rebuild();
}
void TransitionView::rebuild() {
    if (!ok) { canvas->stale(); return; }
    if (!find(s.p(), ua) || !find(s.p(), ub)) { ok = false; message = "Einer der beiden Clips ist nicht mehr da."_u; shown = s.project(); maps.clear(); canvas->head.setVisible(false); canvas->stale(); resized(); repaint(); refreshControls(); return; }
    if (pending() || applied) shown = s.project(); else { auto q = std::make_shared<tk::Project>(s.p()); apply(*q); shown = q; }
    maps.clear(); auto q = std::make_unique<tk::Sequencer>(); q->prepare(44100); q->setProject(shown); q->setMode(tk::Sequencer::Song, 0);
    const auto *a = find(*shown, ua), *b = find(*shown, ub); if (a && b) for (auto& c : shown->clips) if (c.type == tk::PClip::Audio && ((c.sample == a->sample && c.track == a->track) || (c.sample == b->sample && c.track == b->track) || c.uid == ua || c.uid == ub)) maps.push_back(mapOf(shown, c, *q));
    if (ok && !applied && message.isEmpty()) {
        if (made.empty()) message = "Für diese beiden Clips entsteht kein Übergang."_u;
        else if (sp.exit > -1e8 && songOf(*shown, ua) && std::abs(exitBeat() - sp.exit) > 1.5) message = "So weit geht es nicht: genommen ist der nächstmögliche Platz."_u;
    }
    { const double s0 = std::max(0.0, overlapStart()), s1 = std::max(s0, overlapEnd()); auto bpm = [&](double t) { const double sec = q->seconds(t, t + 1); return sec > 0 ? 60 / (sec * tk::kPPQ) : shown->tempo; }; tempo0 = bpm(std::max(0.0, s0 - 1)); tempo1 = bpm(s1 + 1); }
    // things the user should know before taking it over: a tempo that goes far away, and a transition after b that stays where it was
    if (ok && message.isEmpty() && !made.empty()) {
        const double t0 = tempo0, t1 = tempo1;
        const auto *ga = songOf(*shown, ua), *gb = songOf(*shown, ub); const double stretch = sp.sync && ga && gb ? ui::song::match(*ga, *gb).stretch : 0;
        if (std::abs(stretch) > .2) message = "Achtung: B muss " + juce::String((int)std::lround(std::abs(stretch) * 100)) + (stretch > 0 ? " % schneller laufen."_u : " % langsamer laufen."_u);
        else if (t1 > t0 * 1.2 || t1 < t0 / 1.2) message = "Achtung: das Projekttempo geht von " + num(t0) + " auf " + num(t1) + " BPM.";
        // songs further down the chain that have to move along
        int moved = 0; double by = 0; for (auto& c : base().clips) if (c.type == tk::PClip::Audio && c.uid != ua && c.uid != ub) if (const auto* now = find(*shown, c.uid)) if (const auto* was = find(base(), ub); was && c.t > was->t && std::abs(now->t - c.t) > 1 && now->sample != a->sample && now->sample != b->sample) { moved++; by = now->t - c.t; }
        if (message.isEmpty() && moved) message = (moved == 1 ? juce::String("Der Song danach") : juce::String(moved) + " Clips danach") + (moved == 1 ? " rückt "_u : " rücken "_u) + num(std::abs(by) / shown->barTicks()) + " Takte " + (by < 0 ? "nach vorn mit." : "nach hinten mit."_u);
    }
    { tk::Project probe = base(); const bool had = tk::mix::untransition(probe, ua, ub); if (had != removeBtn.isVisible()) { removeBtn.setVisible(had); resized(); } }
    previewRange(); refreshControls(); canvas->stale(); repaint();
}

void TransitionView::setKind(Spec::Kind k) { sp.kind = k; choose(); }
void TransitionView::setSync(bool b) { sp.sync = b; choose(); }
void TransitionView::setRamp(bool b) { sp.ramp = b; choose(); }
void TransitionView::setMatchKey(bool b) { sp.matchKey = b; choose(); }
void TransitionView::setAmount(float a) { if (std::abs(a - sp.amount) < 1e-4f) return; sp.amount = a; choose(); }
/** the first change of a place takes over both places from what is shown, so that nothing else moves */
void TransitionView::pin() {
    if (sp.exit < -1e8 && songOf(*shown, ua)) sp.exit = exitBeat(); if (sp.entry < -1e8 && songOf(*shown, ub)) sp.entry = entryBeat();
    if (sp.length <= 0 && overlapping()) sp.length = std::max(1.0, std::round((overlapEnd() - overlapStart()) / shown->barTicks())) * shown->barTicks();
}
void TransitionView::placeExit(double beat) { if (!ok || !songOf(*shown, ua)) return; pin(); beat = std::max(0.0, beat); if (std::abs(beat - sp.exit) < 1e-6 && pending()) return; sp.exit = beat; knowsDragging() = true; choose(); }
void TransitionView::placeEntry(double beat) { if (!ok || !songOf(*shown, ub)) return; pin(); beat = std::max(0.0, beat); if (std::abs(beat - sp.entry) < 1e-6 && pending()) return; sp.entry = beat; knowsDragging() = true; choose(); }
void TransitionView::endAt(double t) {
    if (!ok || !overlapping()) return; pin(); const double bar = shown->barTicks(), len = std::clamp(std::round((t - overlapStart()) / tk::kPPQ) * tk::kPPQ, bar, 64 * bar); if (std::abs(len - sp.length) < .5 && pending()) return; sp.length = len; knowsDragging() = true; choose();
}
void TransitionView::startAt(double t) {
    if (!ok || !overlapping() || !songOf(*shown, ua) || !songOf(*shown, ub)) return; pin(); const double bar = shown->barTicks(), end = overlapEnd();
    t = std::clamp(t, std::max(0.0, end - 64 * bar), end - bar); if (std::abs(t - overlapStart()) < .5) return;
    const double da = std::round(beatOfTick(false, t)) - std::round(beatOfTick(false, overlapStart())), db = std::round(beatOfTick(true, t)) - std::round(beatOfTick(true, overlapStart()));
    sp.length = std::round((end - t) / tk::kPPQ) * tk::kPPQ; sp.exit = std::max(0.0, sp.exit + da); sp.entry = std::max(0.0, sp.entry + db); knowsDragging() = true; choose();
}
void TransitionView::setBars(int n) {
    if (!ok || !overlapping()) return; sp.length = n * shown->barTicks(); bool earlier = false;
    // a place chosen by hand stays, unless a ends before the wished length: then the overlap begins earlier
    if (const auto* a = find(base(), ua); sp.exit > -1e8 && a) if (const auto* g = songFor(base(), *a)) {
        const auto* now = find(*shown, ua); const double rate = now && now->warp ? now->rate : 1, end = tk::beatAt(*g, tk::clipSource(base(), *a, a->d)), need = sp.length / tk::kPPQ * rate; const int bpb = std::max(1, g->beatsPerBar);
        if (sp.exit + need > end + .5) { sp.exit = std::max(0.0, std::floor((end - need) / bpb + .02) * bpb); earlier = true; }
    }
    choose(); const double got = (overlapEnd() - overlapStart()) / shown->barTicks();
    if (std::abs(got - n) > .25) message = "Nur " + num(got, 1) + " Takte möglich: mehr geben die Songs hier nicht her."_u; else if (earlier) message = "Für "_u + juce::String(n) + " Takte beginnt der Übergang jetzt früher."_u;
    keepVisible(); repaint();
}
void TransitionView::checkGrid(bool b) { const auto* c = find(s.p(), b ? ub : ua); if (!c) return; if (listening) stopListening(true); ui::song::checkGrid(s, c->sample); }
void TransitionView::pickOne(bool b) { oneA = !b && !oneA; oneB = b && !oneB; refreshControls(); }
void TransitionView::askTempo(bool b) {
    const auto* g = songOf(s.p(), b ? ub : ua); juce::Component::SafePointer<TransitionView> self(this);
    ask(b ? "Tempo von Song B (BPM)" : "Tempo von Song A (BPM)", g ? num(g->bpm, 3) : juce::String(), [self, b](juce::String t) { const double x = t.replaceCharacter(',', '.').getDoubleValue(); if (self && x >= 20 && x <= 400) self->setTempoByHand(b, x); });
}
void TransitionView::correct(bool b, juce::Component* at) {
    juce::Component::SafePointer<TransitionView> self(this); Menu m; m.head(b ? "Takt von Song B korrigieren" : "Takt von Song A korrigieren");
    m.item("Die Eins anklicken (erster Schlag eines Takts)", [self, b] { if (self) self->pickOne(b); });
    m.item("Halbes Tempo (erkannt wurde doppelt so schnell)", [self, b] { if (self) self->halveTempo(b); }).item("Doppeltes Tempo (erkannt wurde halb so schnell)", [self, b] { if (self) self->doubleTempo(b); });
    m.item("Tempo eintippen …"_u, [self, b] { if (self) self->askTempo(b); }); m.show(at);
}

std::vector<double> TransitionView::marks(bool b) const {
    std::vector<double> out; const auto* g = songOf(*shown, b ? ub : ua); const auto* c = find(*shown, b ? ub : ua); if (!ok || !g || !c || !lane(b)) return out;
    const double len = overlapping() ? std::max(1.0, (overlapEnd() - overlapStart()) / tk::kPPQ) : 4;
    for (double beat : b ? tk::mix::inPoints(*g, len) : tk::mix::outPoints(*g, len)) { const double t = tickOfBeat(b, beat); if (t >= c->t - 1 && t <= v1) out.push_back(t); if (out.size() >= 4) break; }
    return out;
}

void TransitionView::fit() {
    if (!ok) { v0 = 0; v1 = 1536; return; } const double bar = shown->barTicks(), s0 = overlapStart(), s1 = overlapEnd(), len = std::max(s1 - s0, 4 * bar), pad = std::max(3 * bar, len * .5);
    v0 = std::max(0.0, s0 - pad); v1 = s1 + pad;
}
void TransitionView::keepVisible() { const double s0 = overlapStart(), s1 = overlapEnd(), span = v1 - v0; if (s0 < v0 + span * .03 || s1 > v1 - span * .03 || (s1 - s0) < span * .2) { fit(); canvas->stale(); } }

// ---------------------------------------------------------------- listening
void TransitionView::later(std::function<void(TransitionView&)> f) { juce::MessageManager::callAsync([p = juce::Component::SafePointer<TransitionView>(this), f = std::move(f)] { if (p) f(*p); }); }
void TransitionView::audition(bool on) {
    if (on == listening || !ok) return; if (!on) { stopListening(true); return; }
    if (!s.engine()) { s.toast("Kein Audiogerät gefunden."_u); return; }
    wasPlaying = s.playing(); wasSong = s.ui.song; wasTick = s.tick(); quiet = true; if (s.playing()) s.stop(); s.setSong(true); quiet = false;
    if (!applied) choose();   // the choice has to be in the project to be heard
    listening = true; quiet = true; s.flush(); previewRange(); const double bar = shown->barTicks(); s.seek(std::max(0.0, std::floor(overlapStart() / bar + .01) - 2) * bar); s.play(); quiet = false; refreshControls();
}
/** transport back to where it was */
void TransitionView::stopListening(bool restore) {
    if (!listening) return; listening = false; const bool before = quiet; quiet = true; s.stop(); if (s.engine()) s.engine()->setPreviewRange(0, 0);
    if (restore) { s.setSong(wasSong); s.seek(wasTick); if (wasPlaying) s.play(); } quiet = before; refreshControls();
}

// ---------------------------------------------------------------- accept, reject, edits from elsewhere
void TransitionView::forget() { sp.exit = sp.entry = -1e9; sp.length = 0; }
void TransitionView::finish() { if (requestClose) juce::MessageManager::callAsync([f = requestClose] { f(); }); }
void TransitionView::accept() {
    if (!ok) return; if (listening) stopListening(true); if (!pending()) choose(); quiet = true; gest.reset(); quiet = false; applied = true; message = "Übernommen."_u; rebuild(); finish();
}
/** takes back a transition that is already in the project: one step of its own */
void TransitionView::remove() {
    if (!ok) return; if (listening) stopListening(true); quiet = true; if (pending()) gest->cancel(); gest.reset(); s.edit("Übergang entfernen"_u, Playlist | Autos | Mixer, [this](tk::Project& q) { tk::mix::untransition(q, ua, ub); }); quiet = false;
    forget(); memory().erase({ ua, ub }); applied = false; message = "Übergang entfernt."_u; rebuild(); finish();
}
void TransitionView::reject() {
    if (listening) stopListening(true); quiet = true; if (pending()) gest->cancel(); gest.reset(); quiet = false; forget(); message.clear(); memory().erase({ ua, ub }); if (ok) rebuild(); finish();
}
void TransitionView::changed(uint32_t what) {
    if (quiet || !canvas) return;
    if (what == Transport) { if (listening && !s.playing()) later([](TransitionView& v) { if (v.listening && !v.s.playing()) { v.wasPlaying = false; v.stopListening(true); } }); refreshControls(); return; }
    if (ok && (!find(s.p(), ua) || !find(s.p(), ub))) { lost(); return; }
    if (gest && gest->done()) {   // somebody else edited or undid: the Session has already committed or dropped our preview
        const bool undone = s.project().get() == &gest->start();
        applied = !undone; message = undone ? "Rückgängig gemacht."_u : "Übernommen, weil anderswo bearbeitet wurde. Strg+Z nimmt es zurück."_u;
        retired = std::move(gest); sticky = !undone;   // the edit that committed us notifies once more
        if (undone && listening) later([](TransitionView& v) { v.stopListening(true); });
        if (ok) rebuild(); return;
    }
    if (!(what & (Playlist | Whole | Samples | Autos | Mixer | Params | Channels))) return;
    if (!pending()) { if (!listening) applied = false; if (!sticky) message.clear(); sticky = false; }   // the project moved under us: show the choice on top of what is there now
    if (ok) rebuild(); else if (find(s.p(), ua) && find(s.p(), ub)) canvas->stale();
}

/** one of the two clips was taken away: the preview goes with it, and the window closes */
void TransitionView::lost() {
    ok = false; const bool committed = sticky /* the Session has just committed us */ || (gest && gest->done() && s.project().get() != &gest->start()); retired = std::move(gest); message = "Einer der beiden Clips ist nicht mehr da."_u; shown = s.project(); maps.clear(); canvas->head.setVisible(false); canvas->stale();
    later([committed](TransitionView& v) {
        v.quiet = true; v.stopListening(true);
        if (committed) {   // the Session kept the preview when the other edit came: keep that edit's removal and nothing of ours
            const auto after = v.s.project(); const auto label = v.s.undoLabel(); v.s.undo(); const auto preview = v.s.project();
            auto has = [](const tk::Project& q, int64_t uid) { return std::any_of(q.clips.begin(), q.clips.end(), [uid](const tk::PClip& c) { return c.uid == uid; }); };
            if (after->clips.size() < preview->clips.size() && std::all_of(after->clips.begin(), after->clips.end(), [&](const tk::PClip& c) { return has(*preview, c.uid); })) {
                v.s.undo(); v.s.edit(label, Playlist, [&](tk::Project& q) { std::erase_if(q.clips, [&](const tk::PClip& c) { return has(*preview, c.uid) && !has(*after, c.uid); }); });
            } else v.s.redo();
        }
        v.quiet = false; v.shown = v.s.project(); v.resized(); v.refreshControls(); v.repaint(); v.s.toast("Übergang geschlossen: einer der Clips wurde entfernt."_u); v.finish();
    });
    refreshControls(); repaint();
}

// ---------------------------------------------------------------- song grids
bool TransitionView::analysing() const { return !jobs.empty(); }
void TransitionView::analyse() {
    for (int64_t uid : { ua, ub }) {
        const auto* c = find(s.p(), uid); if (!c || songFor(s.p(), *c) || s.p().songs.count(c->sample)) continue; if (std::any_of(jobs.begin(), jobs.end(), [&](auto& j) { return j->sample == c->sample; })) continue;
        auto j = std::make_unique<Job>(); j->sample = c->sample; auto* q = j.get(); q->thread = std::thread([q, smp = s.p().sample(c->sample)] { try { q->result = tk::st::analyseSong(*smp, [q](double p) { q->progress = (float)p; return !q->stop.load(); }); } catch (const std::exception&) { q->result = {}; } q->done = true; }); jobs.push_back(std::move(j));
    }
    if (!jobs.empty()) { startTimerHz(15); canvas->stale(); repaint(); }
}
void TransitionView::timerCallback() {
    repaint(infoArea);
    for (size_t i = 0; i < jobs.size(); i++) if (jobs[i]->done) {
        auto j = std::move(jobs[i]); jobs.erase(jobs.begin() + (long)i); j->thread.join();
        // not an edit of the user's: no undo step, and redo stays
        quiet = true; s.amend(Samples, [&](tk::Project& q) { if (q.sample(j->sample)) q.songs.emplace(j->sample, j->result); }); quiet = false; if (pending()) choose(); else rebuild();
        if (jobs.empty()) { stopTimer(); fit(); canvas->stale(); }
        refreshControls(); repaint(); return;
    }
    if (jobs.empty()) stopTimer();
}
/** an edit that is not part of the transition: take the preview out, edit, put it back */
void TransitionView::outsideOfPreview(const std::function<void()>& f) {
    const bool had = pending(); quiet = true; if (had) gest->cancel(); f(); quiet = false; applied = false; if (had) choose(); else rebuild();
}
void TransitionView::editSong(bool b, const juce::String& label, const std::function<void(tk::Project&, const std::string&)>& f) {
    const auto* c = find(s.p(), b ? ub : ua); if (!c) return; std::vector<std::string> ids; for (const auto* x : stems(s.p(), *c)) ids.push_back(x->sample);
    if (b) sp.entry = -1e9; else sp.exit = -1e9;   // beat numbers change with the grid
    outsideOfPreview([&] { s.edit(label, Samples | Playlist, [&](tk::Project& q) {
        if (const auto* m = find(q, b ? ub : ua)) if (const auto* g = songFor(q, *m)) { const tk::PSong shared = *g; for (auto& id : ids) q.songs[id] = shared; }   // stems share one grid
        for (auto& id : ids) { f(q, id); if (auto it = q.songs.find(id); it != q.songs.end()) it->second.gridSure = 1; } }); });
}
static void scaleTempo(tk::Project& q, const std::string& id, double f) {
    auto it = q.songs.find(id); if (it == q.songs.end() || it->second.bpm <= 0) return; auto& g = it->second; const double bpm = g.bpm * f; if (bpm < 20 || bpm > 400) return;
    if (g.marks.size() < 2) g = tk::st::regrid(g, bpm, g.first); else { g.bpm = bpm; for (auto& m : g.marks) m.beat *= f; }
    for (auto& sec : g.sections) sec.beat *= f; for (auto& c : q.clips) if (c.warp && c.sample == id) c.off *= f;   // warped clips keep the same audio
}
void TransitionView::halveTempo(bool b) { editSong(b, "Halbes Tempo", [](tk::Project& q, const std::string& id) { scaleTempo(q, id, .5); }); }
void TransitionView::doubleTempo(bool b) { editSong(b, "Doppeltes Tempo", [](tk::Project& q, const std::string& id) { scaleTempo(q, id, 2); }); }
void TransitionView::setOne(bool b, double beat) {
    const auto* g = songOf(s.p(), b ? ub : ua); if (!g) return; const int n = (int)wrap(std::round(beat), std::max(1, g->beatsPerBar)); if (!n) return;
    editSong(b, "Die Eins setzen", [n](tk::Project& q, const std::string& id) { auto it = q.songs.find(id); if (it != q.songs.end()) it->second = tk::st::shiftBeats(it->second, n); });
}
void TransitionView::setTempoByHand(bool b, double bpm) {
    editSong(b, "Tempo des Songs setzen", [bpm](tk::Project& q, const std::string& id) { auto& g = q.songs[id]; const double f = g.bpm > 0 ? bpm / g.bpm : 1; if (g.bpm > 0) for (auto& c : q.clips) if (c.warp && c.sample == id) c.off *= f; g = tk::st::regrid(g, bpm, g.first); });
}

// ---------------------------------------------------------------- window
void TransitionView::refreshControls() {
    if (!canvas || !amount) return;
    for (auto& t : tiles) { t->setToggleState(t->kind == sp.kind, juce::dontSendNotification); t->setEnabled(ok); t->repaint(); }
    if (const auto& t = tiles[(size_t)sp.kind]; t->getRight() > tileView.getViewPositionX() + tileView.getWidth() || t->getX() < tileView.getViewPositionX()) tileView.setViewPosition(std::max(0, t->getRight() - tileView.getWidth()), 0);
    syncBtn.setToggleState(sp.sync, juce::dontSendNotification); rampBtn.setToggleState(sp.ramp && sp.sync, juce::dontSendNotification);
    const auto *ga = ok ? songOf(*shown, ua) : nullptr, *gb = ok ? songOf(*shown, ub) : nullptr;
    int semis = 0; bool told = false; if (ga && gb) { const auto m = ui::song::match(*ga, *gb); semis = m.semitones; told = !m.text.empty(); }
    const bool keys = ga && gb && keyKnown(*ga) && keyKnown(*gb); if (!keys) { semis = 0; told = false; }
    keyBtn.setButtonText(keys && told && semis == 0 ? juce::String("Tonart passt") : semis != 0 ? "Tonart " + juce::String(semis > 0 ? "+" : "") + juce::String(semis) : juce::String("Tonart anpassen"));
    const bool glide = overlapping() || sp.kind == Spec::EchoOut; keyBtn.setEnabled(ok && keys && glide && sp.sync && !(told && semis == 0)); keyBtn.setToggleState(sp.matchKey && keyBtn.isEnabled(), juce::dontSendNotification);
    syncBtn.setEnabled(ok && ga && gb); rampBtn.setEnabled(ok && ga && gb && sp.sync);
    amount->setEnabled(ok && sp.kind != Spec::Cut && sp.kind != Spec::Blend && sp.kind != Spec::BassSwap); amount->repaint();
    const double n = ok ? (overlapEnd() - overlapStart()) / shown->barTicks() : 0;
    for (auto [btn, k] : { std::pair { &bars4, 4 }, { &bars8, 8 }, { &bars16, 16 }, { &bars32, 32 } }) { btn->setToggleState(std::abs(n - k) < .13, juce::dontSendNotification); btn->setEnabled(ok && overlapping()); }
    listen.setIcon(listening ? "stop" : "play"); listen.setButtonText(listening ? "Stopp" : "Anhören"_u); listen.setToggleState(listening, juce::dontSendNotification); listen.setEnabled(ok);
    okBtn.setToggleState(ok && !applied, juce::dontSendNotification); okBtn.setEnabled(ok && !applied); cancelBtn.setEnabled(true);
    for (auto [tempo, fix, g, one] : { std::tuple { &tempoA, &fixA, ga, oneA }, { &tempoB, &fixB, gb, oneB } }) {
        tempo->setVisible(ok); tempo->setButtonText(g ? num(g->bpm) + " BPM" : juce::String("Tempo eingeben")); fix->setVisible(ok && g != nullptr); fix->setToggleState(one, juce::dontSendNotification); tempo->setToggleState(tempo == &tempoA && needGrid && !g, juce::dontSendNotification);
        if (const int right = fix->getRight(); fix->getWidth() > 0) { const int tw = !g ? 136 : getWidth() >= 640 ? 100 : 92; tempo->setBounds((g ? fix->getX() - 3 : right) - tw, fix->getY(), tw, fix->getHeight()); }   // without a grid it has the room to itself
        fix->setButtonText(one ? juce::String("Eins anklicken") : getWidth() >= 640 ? juce::String("Takt korrigieren") : juce::String("Korrigieren"));
    }
    for (auto [chk, g, l] : { std::tuple { &checkA, ga, 0 }, { &checkB, gb, 1 } }) {
        chk->setVisible(ok && g && g->gridSure < ui::song::kSureGrid && openSampleEditorHook != nullptr); chk->setToggleState(true, juce::dontSendNotification);
        const auto w = canvas->wave(l == 1).translated(canvas->getX(), canvas->getY()); chk->setBounds(w.getX() + 4, w.getBottom() - 25, 104, 22); chk->toFront(false);
    }
    repaint(infoArea); repaint(hintArea);
}
/** any size from 420 x 360: the buttons stay, the tiles get smaller and then scroll, the lanes keep their height */
void TransitionView::resized() {
    if (!canvas) return; auto r = getLocalBounds(); const int w = r.getWidth(), ht = r.getHeight(); const bool wide = w >= 700, tall = ht >= 560, two = !wide && tall;
    auto top = r.removeFromTop(two ? 62 : tall ? 40 : 34).reduced(8, 0); auto controls = two ? top.removeFromBottom(30).withHeight(28) : top.withSizeKeepingCentre(top.getWidth(), 28);
    listen.setBounds(controls.removeFromRight(listen.idealWidth() + 6)); controls.removeFromRight(8);
    if (two) { for (auto* b : { &bars4, &bars8, &bars16, &bars32 }) { b->setBounds(controls.removeFromLeft(34)); controls.removeFromLeft(2); } infoArea = top; }
    else { for (auto* b : { &bars32, &bars16, &bars8, &bars4 }) { b->setBounds(controls.removeFromRight(wide ? 34 : 30)); controls.removeFromRight(2); } infoArea = controls.withTrimmedRight(6); }
    const bool oneRow = w >= 780, ownHint = ht >= 460;
    auto bottom = r.removeFromBottom(oneRow ? 42 : ownHint ? 72 : 60).reduced(8, 0);
    auto sw = oneRow ? bottom.withSizeKeepingCentre(bottom.getWidth(), 28) : bottom.removeFromTop(bottom.getHeight() / 2).withSizeKeepingCentre(w - 16, 28);
    auto act = oneRow ? sw : bottom.withSizeKeepingCentre(bottom.getWidth(), 28);
    okBtn.setBounds(act.removeFromRight(okBtn.idealWidth() + 14)); act.removeFromRight(6); cancelBtn.setBounds(act.removeFromRight(cancelBtn.idealWidth() + 8)); act.removeFromRight(8);
    if (removeBtn.isVisible()) { removeBtn.setButtonText(w >= 640 ? "Übergang entfernen"_u : juce::String("Entfernen")); removeBtn.setBounds(act.removeFromRight(removeBtn.idealWidth() + 8)); act.removeFromRight(8); } if (oneRow) sw = act;
    for (auto* b : { &syncBtn, &rampBtn, &keyBtn }) { b->setBounds(sw.removeFromLeft(std::min(b->idealWidth() + (w < 440 ? 0 : 8), 130))); sw.removeFromLeft(4); }
    amount->setBounds(sw.withTrimmedLeft(4).withWidth(std::min(std::max(0, sw.getWidth() - 4), 230)));
    const bool oneStrip = w >= 640 || !tall; const int th = oneStrip ? (tall ? 80 : 50) : 62, rows = oneStrip ? 1 : 2, cols = 8 / rows, cw = std::max(oneStrip ? 76 : 0, (w - 12) / cols);
    tileView.setBounds(r.removeFromBottom(rows * th + 4).reduced(6, 2)); strip->setSize(cw * cols, rows * th);
    for (int k = 0; k < (int)tiles.size(); k++) tiles[(size_t)k]->setBounds((k % cols) * cw, (k / cols) * th, cw - 3, th - (cw * cols > tileView.getWidth() ? 8 : 2));
    hintArea = oneRow || ownHint ? r.removeFromBottom(18).reduced(8, 0) : act;
    canvas->setBounds(r.reduced(1, 0));
    for (int l = 0; l < 2; l++) { auto h = canvas->block(l == 1).withHeight(canvas->headH()).translated(canvas->getX(), canvas->getY()).reduced(3, 0); (l ? fixB : fixA).setBounds(h.removeFromRight(w >= 640 ? 112 : 84)); h.removeFromRight(3); (l ? tempoB : tempoA).setBounds(h.removeFromRight(w >= 640 ? 100 : 92)); }
    for (auto* q : { &tempoA, &fixA, &tempoB, &fixB }) q->toFront(false);
    refreshControls();
}
void TransitionView::paint(juce::Graphics& g) {
    g.fillAll(col::panel);
    auto r = infoArea; if (ok) {
        const auto *ga = songOf(*shown, ua), *gb = songOf(*shown, ub);
        if (analysing()) {
            float p = 1; for (auto& j : jobs) p = std::min(p, j->progress.load()); auto a = r.withSizeKeepingCentre(r.getWidth(), 28); g.setColour(col::ink2); g.setFont(font(13)); g.drawText("Songs werden analysiert … "_u + juce::String((int)(p * 100)) + " %", a.removeFromTop(20), juce::Justification::centredLeft, true); const auto bar = a.removeFromTop(4).withWidth(std::min(220, r.getWidth())).toFloat(); g.setColour(col::well); g.fillRoundedRectangle(bar, 2); g.setColour(col::cool); g.fillRoundedRectangle(bar.withWidth(std::max(4.f, bar.getWidth() * p)), 2);
        } else if (ga && gb) {
            const auto m = ui::song::match(*ga, *gb);
            if (!m.text.empty()) {
                const auto c = m.score > .66f ? col::green : m.score > .33f ? col::warn : col::acc; const auto meter = r.removeFromLeft(48).withSizeKeepingCentre(40, 6).toFloat(); g.setColour(col::well); g.fillRoundedRectangle(meter, 3); g.setColour(c); g.fillRoundedRectangle(meter.withWidth(std::max(6.f, meter.getWidth() * juce::jlimit(0.f, 1.f, m.score))), 3);
                g.setColour(col::ink); g.setFont(font(13)); const juce::String verdict = m.score > .66f ? "Passt gut" : m.score > .33f ? "Passt teilweise" : "Passt schlecht"; g.setColour(c); g.setFont(font(13, true)); const int vw = (int)juce::GlyphArrangement::getStringWidth(font(13, true), verdict) + 8; g.drawText(verdict, r.removeFromLeft(vw), juce::Justification::centredLeft, false); g.setColour(col::ink2); g.setFont(font(12)); if (r.getWidth() > 90) g.drawFittedText(str(m.text), r.withTrimmedLeft(4), juce::Justification::centredLeft, 2, .85f);
            } else {
                juce::String t = "A  " + num(ga->bpm) + " BPM" + juce::String::fromUTF8("   \xe2\x86\x92   B  ") + num(gb->bpm) + " BPM";
                g.setColour(col::ink); g.setFont(font(13, true)); g.drawText(t, r, juce::Justification::centredLeft, true);
            }
        } else { g.setColour(col::warn); g.setFont(font(13)); g.drawFittedText("Kein Takt erkannt: „Tempo eingeben“ anklicken."_u, r, juce::Justification::centredLeft, 2, .85f); }
    }
    const auto line = message.isNotEmpty() ? message : str(tk::mix::kindHint(sp.kind));
    g.setColour(message.isNotEmpty() ? col::warn : col::ink3); g.setFont(font(12)); if (hintArea.getWidth() > 90) g.drawFittedText(line, hintArea, juce::Justification::centredLeft, 2, .85f);
}
void TransitionView::frame(double tick, bool playing) {
    if (!canvas) return; const float x = canvas->xOf(tick); const bool show = ok && playing && s.ui.song && x >= 0 && x < (float)canvas->getWidth();
    canvas->head.setVisible(show); if (show) canvas->head.setBounds((int)x, canvas->rulerH(), 2, canvas->getHeight() - canvas->rulerH() - canvas->legendH());
}
bool TransitionView::key(const juce::KeyPress& k) {
    const int c = k.getKeyCode(); const bool shift = k.getModifiers().isShiftDown(); if (k.getModifiers().isCommandDown()) return false;
    if (c == juce::KeyPress::returnKey) return accept(), true; if (c == juce::KeyPress::escapeKey) return reject(), true;
    if (!ok) return false;
    if (c == 'H') return audition(!listening), true;
    if (c >= '1' && c <= '8') return setKind((Spec::Kind)(c - '1')), true;
    if (c == juce::KeyPress::leftKey || c == juce::KeyPress::rightKey) { if (!songOf(*shown, ua)) { needGrid = true; refreshControls(); canvas->stale(); } if (const auto* g = songOf(*shown, ua)) { const double u = shift ? 1 : std::max(1, g->beatsPerBar); placeExit((sp.exit > -1e8 ? sp.exit : exitBeat()) + (c == juce::KeyPress::leftKey ? -u : u)); keepVisible(); } return true; }
    if (c == juce::KeyPress::upKey || c == juce::KeyPress::downKey) { const int n = std::max(1, (int)std::lround((overlapEnd() - overlapStart()) / shown->barTicks())); setBars(c == juce::KeyPress::upKey ? std::min(64, n * 2) : std::max(1, n / 2)); return true; }
    return false;
}
juce::Rectangle<int> TransitionView::canvasArea() const { return canvas->getBounds(); }
juce::Rectangle<int> TransitionView::laneArea(bool b) const { return canvas->wave(b).translated(canvas->getX(), canvas->getY()); }
float TransitionView::xOfTick(double t) const { return canvas->xOf(t) + (float)canvas->getX(); }
double TransitionView::tickOfX(float x) const { return canvas->tickAt(x - (float)canvas->getX()); }
} // namespace ui
