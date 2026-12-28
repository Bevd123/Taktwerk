#include <array>
#include "PianoRollImpl.h"

namespace ui {
using tk::PNote;
namespace {
const bool kBlack[12] = { false, true, false, true, false, false, true, false, true, false, true, false };
juce::Colour mix(juce::Colour a, juce::Colour b, float t) { return a.interpolatedWith(b, t); }
// pixel-aligned fills: far cheaper in the software renderer than one anti-aliased edge table for thousands of rectangles
void blit(juce::Graphics& g, const juce::RectangleList<float>& l) { for (auto& r : l) g.fillRect(r.toNearestInt()); }
void text(juce::Graphics& g, const juce::String& t, float x, float y, float w, float h, juce::Justification j = juce::Justification::centredLeft) { g.drawText(t, juce::Rectangle<float>(x, y, w, h), j, false); }
}
juce::Colour PianoRoll::ramp(juce::Colour c, float vel) const { const int i = juce::roundToInt(juce::jlimit(0.f, 1.f, vel) * 10); return c.interpolatedWith(col::panel, (1.f - (float)i / 10.f) * .62f); }
float PianoRoll::laneNorm(const PNote& n) const { return v.prop == LaneVel ? n.vel : v.prop == LanePan ? (n.pan + 1) / 2 : (juce::jlimit(-100.f, 100.f, n.fine) + 100) / 200; }

void PianoRoll::paintCanvas(juce::Graphics& g) {
    g.fillAll(col::well); if (!ok()) { g.setColour(col::ink3); g.setFont(font(14)); g.drawText("Kein Channel im Projekt", cv->getLocalBounds(), juce::Justification::centred); return; }
    paintGrid(g); paintNotes(g); paintRuler(g); paintKeys(g); paintLane(g);
    // vertical scrollbar
    const float x = (float)rightEdge(), gb = gridBottom(), h = gb - kRuler; const double total = 128 * v.zy;
    g.setColour(col::well); g.fillRect(x, (float)kRuler, (float)kScroll, h);
    const float th = juce::jmin(h, juce::jmax(24.f, (float)(h * h / total))), ty = (float)(v.sy / std::max(1.0, total - h)) * (h - th);
    g.setColour(col::btnHi); g.fillRoundedRectangle(x + 2, kRuler + ty, (float)kScroll - 4, th, 3.5f);
}
void PianoRoll::gridLines(juce::Graphics& g, float y0, float y1) {
    const double b = bar(), a = std::max(0.0, tAt(kw)), z = tAt(rightEdge()), sn = snapTicks();
    auto px = [&](double d) { return d * v.zx; };
    auto lines = [&](double d, juce::Colour c) {
        juce::RectangleList<float> l; for (double i = std::floor(a / d); i * d <= z; i += 1) { const float x = std::round(X(i * d)); if (x >= (float)kw && x < (float)rightEdge()) l.addWithoutMerging({ x, y0, 1.f, y1 - y0 }); }
        g.setColour(c); blit(g, l);
    };
    if (sn > 0 && sn < b && sn != tk::kStep && sn != tk::kPPQ && px(sn) >= 7) lines(sn, mix(col::panel, col::line2, .1f));
    if (px(tk::kStep) >= 6 && !(sn > 0 && std::fmod(sn, 8) == 0 && std::fmod(sn, 24) != 0)) lines(tk::kStep, mix(col::panel, col::line2, .45f));
    if (px(tk::kPPQ) >= 6) lines(tk::kPPQ, mix(col::line2, col::panel, .1f));
    lines(px(b) >= 8 ? b : px(b * 4) >= 8 ? b * 4 : b * 16, mix(col::line2, col::ink3, .6f));
}
void PianoRoll::paintGrid(juce::Graphics& g) {
    juce::Graphics::ScopedSaveState save(g); const float gb = gridBottom(), left = (float)kw, right = (float)rightEdge(), zy = (float)v.zy;
    if (!g.reduceClipRegion(juce::Rectangle<int>(kw, kRuler, rightEdge() - kw, (int)std::ceil(gb) - kRuler))) return;
    const auto* st = scaleSteps(); const int k1 = kAt(kRuler), k0 = kAt(gb);
    const auto white = mix(col::panel, col::well, .2f), black = mix(col::panel, col::well, .62f), in = mix(col::panel, col::well, .08f), root = mix(mix(col::panel, col::well, .08f), col::acc, .11f), out = mix(col::well, col::desk, .4f);
    juce::RectangleList<float> rows[5], sep, oct;
    for (int k = k1; k >= k0; k--) {
        const float y = Y(k); const int pc = k % 12;
        const int c = st ? (theory::inScale(k, v.root, *st) ? (pc == v.root ? 3 : 2) : 4) : kBlack[pc] ? 1 : 0;
        rows[c].addWithoutMerging({ left, y, right - left, zy });
        if (!pc) oct.addWithoutMerging({ left, y + zy - 1, right - left, 1 }); else if (zy > 7) sep.addWithoutMerging({ left, y + zy - 1, right - left, 1 });
    }
    const juce::Colour rc[5] = { white, black, in, root, out }; for (int i = 0; i < 5; i++) if (!rows[i].isEmpty()) { g.setColour(rc[i]); blit(g, rows[i]); }
    g.setColour(col::line.withAlpha(.9f)); blit(g, sep); g.setColour(mix(col::line2, col::panel, .0f)); blit(g, oct);
    const double b = bar(); if (b * v.zx > 14) { g.setColour(juce::Colours::white.withAlpha(.028f)); for (double i = std::floor(std::max(0.0, tAt(left)) / b); i * b < tAt(right); i += 1) if (std::fmod(i, 2.0) != 0) g.fillRect(X(i * b), (float)kRuler, (float)(b * v.zx), gb - kRuler); }
    gridLines(g, (float)kRuler, gb);
    if (v.hasTime) { g.setColour(col::acc.withAlpha(.13f)); g.fillRect(X(v.ta), (float)kRuler, (float)((v.tb - v.ta) * v.zx), gb - kRuler); }
}

void PianoRoll::paintNotes(juce::Graphics& g) {
    juce::Graphics::ScopedSaveState save(g); const float gb = gridBottom(), left = (float)kw, right = (float)rightEdge(), zy = (float)v.zy;
    if (!g.reduceClipRegion(juce::Rectangle<int>(kw, kRuler, rightEdge() - kw, (int)std::ceil(gb) - kRuler))) return;
    const auto clipR = g.getClipBounds().toFloat(); const auto& p = s.p(); const int pi = s.curPattern(), ci = s.curChannel(); const auto colour = channelColour();
    const double t0 = tAt(clipR.getX()) , t1 = tAt(clipR.getRight()); const int khi = kAt(clipR.getY()), klo = kAt(clipR.getBottom());
    auto visible = [&](const PNote& n) { const int k = (int)std::lround(n.key); return n.t <= t1 && n.t + n.d + 3 / v.zx >= t0 && k <= khi && k >= klo; };
    auto box = [&](const PNote& n) { const float x = std::round(X(n.t)); return juce::Rectangle<float>(x, std::round(Y((int)std::lround(n.key))), std::max(3.f, (float)(n.d * v.zx) - 1), std::max(1.f, zy - 1)); };
    // ghost notes of the other channels
    if (v.ghost && pi >= 0) for (size_t c = 0; c < p.patterns[(size_t)pi].notes.size() && c < p.channels.size(); c++) {
        const auto& l = p.patterns[(size_t)pi].notes[c]; if ((int)c == ci || l.empty() || nt::isStepList(l)) continue;
        juce::RectangleList<float> q; for (auto& n : l) if (visible(n)) q.addWithoutMerging(box(n).reduced(0, 1));
        if (!q.isEmpty()) { g.setColour(ramp(hex(p.channels[c].color), .45f).withAlpha(.4f)); blit(g, q); }
    }
    const auto& ns = notes(); const bool labels = v.labels && zy - 1 >= 11;
    // very many or tiny notes: plain bodies only, and none that another one of the same key already covers
    int shown = 0; for (auto& n : ns) if (visible(n)) shown++;
    const bool dense = shown > 700 || (shown > 200 && v.zx * 24 < 6);
    for (int pass = 0; pass < 2; pass++) {          // selected notes on top
        std::array<float, 128> covered; covered.fill(-1e9f);
        const bool sel = pass == 1; if (sel && v.sel.empty()) break;
        for (auto& f : fills) f.clear(); shineList.clear(); shadeList.clear(); gripList.clear(); juce::RectangleList<float> muted, mutedEdge, edge, slides; std::vector<const PNote*> marks;
        for (auto& n : ns) {
            if (!v.sel.empty() && (v.sel.count(n.uid) > 0) != sel) continue; if (v.sel.empty() && sel) continue;
            if (!visible(n)) continue;
            const auto r = box(n); const float nw = r.getWidth(), hh = r.getHeight();
            if (dense && !n.mute && !n.slide) { float& c = covered[(size_t)juce::jlimit(0, 127, (int)std::lround(n.key))]; if (r.getRight() <= c + 1) continue; c = r.getRight(); }
            if (n.mute) { muted.addWithoutMerging(r); for (auto e : { r.withHeight(1), r.withTop(r.getBottom() - 1), r.withWidth(1), r.withLeft(r.getRight() - 1) }) mutedEdge.addWithoutMerging(e); }
            else {
                fills[(size_t)(sel ? 11 : juce::roundToInt(juce::jlimit(0.f, 1.f, n.vel) * 10))].addWithoutMerging(r);
                if (!dense && hh > 7) { shineList.addWithoutMerging(r.withHeight(1)); shadeList.addWithoutMerging(r.withTop(r.getBottom() - (sel ? 3 : 2))); }
                if (sel && nw > 5) gripList.addWithoutMerging(r.withWidth(3));
            }
            if (!dense && nw > 12 && hh > 8) edge.addWithoutMerging({ r.getRight() - 3, r.getY() + 3, 1, hh - 6 });
            if (n.slide || (labels && nw > 24)) marks.push_back(&n);
        }
        for (int i = 0; i < 12; i++) if (!fills[(size_t)i].isEmpty()) { g.setColour(i == 11 ? col::ink.brighter(.02f) : ramp(colour, (float)i / 10)); blit(g, fills[(size_t)i]); }
        if (!muted.isEmpty()) { g.setColour(col::btn); blit(g, muted); g.setColour(sel ? col::ink : ramp(colour, .75f)); blit(g, mutedEdge); }
        g.setColour(sel ? juce::Colours::white : juce::Colours::white.withAlpha(.22f)); blit(g, shineList);
        g.setColour(sel ? ramp(colour, .9f) : juce::Colours::black.withAlpha(.25f)); blit(g, shadeList);
        g.setColour(ramp(colour, .9f)); blit(g, gripList);
        g.setColour(juce::Colours::black.withAlpha(.27f)); blit(g, edge);
        for (auto* n : marks) {
            const auto r = box(*n); const float nw = r.getWidth(), hh = r.getHeight();
            if (n->slide) { const float q = std::min(hh - 2, 9.f); juce::Path t; t.addTriangle(r.getRight() - 4 - q, r.getCentreY() + q / 2, r.getRight() - 4, r.getCentreY() - q / 2, r.getRight() - 4, r.getCentreY() + q / 2); g.setColour(sel ? col::acc.darker(.4f) : juce::Colours::white); g.fillPath(t); }
            if (labels && nw > 24) {
                const int k = juce::jlimit(0, 127, (int)std::lround(n->key));
                auto it = keyGlyphs.find(k); if (it == keyGlyphs.end()) { it = keyGlyphs.emplace(k, juce::GlyphArrangement()).first; it->second.addLineOfText(cond(11, true), str(nt::noteName(k)), 0, 0); }
                if (it->second.getBoundingBox(0, -1, true).getWidth() + 8 > nw) continue;
                g.setColour(n->mute ? col::ink2 : sel || n->vel > .42f ? col::well : col::ink);
                it->second.draw(g, juce::AffineTransform::translation(r.getX() + 5, std::round(r.getCentreY() + 4)));
            }
        }
    }
    const float xe = X(patLen()); if (xe < right) { g.setColour(col::well.withAlpha(.55f)); g.fillRect(std::max(left, xe), (float)kRuler, right - std::max(left, xe), gb - kRuler); g.setColour(col::warn.withAlpha(.6f)); if (xe >= left) g.fillRect(std::round(xe), (float)kRuler, 1.f, gb - kRuler); }
    if (ns.empty()) { g.setFont(font(13)); g.setColour(col::ink3); g.drawFittedText(cv->getWidth() < 520 ? "Klicken setzt Noten"_u : "Klicken setzt Noten. Rechtsklick löscht, Strg+Ziehen wählt aus."_u, kw, kRuler + 10, rightEdge() - kw, 40, juce::Justification::centred, 2); }
}

void PianoRoll::paintRuler(juce::Graphics& g) {
    const float w = (float)cv->getWidth(), left = (float)kw, right = (float)rightEdge();
    g.setColour(col::panel2); g.fillRect(0.f, 0.f, w, (float)kRuler);
    juce::Graphics::ScopedSaveState save(g); if (!g.reduceClipRegion(juce::Rectangle<int>(kw, 0, rightEdge() - kw, kRuler))) return;
    if (v.hasTime) { g.setColour(col::acc.withAlpha(.33f)); g.fillRect(X(v.ta), 0.f, (float)((v.tb - v.ta) * v.zx), (float)kRuler); }
    const double b = bar(), q = tk::kPPQ * 4.0 / s.p().sigD; int every = 1; while (every < 128 && every * b * v.zx <= 34) every *= 2;
    for (double i = std::max(0.0, std::floor(tAt(left) / b)); i * b <= tAt(right); i += 1) {
        const float x = X(i * b); const bool lab = std::fmod(i, every) == 0;
        g.setColour(mix(col::line2, col::ink3, .6f)); g.fillRect(std::round(x), lab ? 4.f : (float)kRuler - 6, 1.f, (float)kRuler);
        if (!lab) continue; g.setColour(col::ink); g.setFont(cond(12, true)); text(g, juce::String((int)i + 1), x + 5, 0, 60, (float)kRuler);
        if (q * v.zx > 38) { g.setFont(cond(11)); for (int j = 1; j * q < b - .5; j++) { g.setColour(col::ink3); text(g, juce::String((int)i + 1) + "." + juce::String(j + 1), x + (float)(j * q * v.zx) + 4, 1, 40, (float)kRuler); g.setColour(col::line2); g.fillRect(std::round(x + (float)(j * q * v.zx)), (float)kRuler - 8, 1.f, 8.f); } }
    }
    // pattern length marker: a handle that can be dragged
    const float xl = std::round(X(patLen())); juce::Path m; m.addTriangle(xl, 3, xl, 17, xl - 9, 10); g.setColour(col::warn); g.fillPath(m); g.fillRect(xl, 0.f, 1.5f, (float)kRuler);
}
void PianoRoll::paintKeys(juce::Graphics& g) {
    juce::Graphics::ScopedSaveState save(g); const float gb = gridBottom(), zy = (float)v.zy, w = (float)kw;
    g.setColour(col::panel2); g.fillRect(0.f, 0.f, w, (float)kRuler);
    if (!g.reduceClipRegion(juce::Rectangle<int>(0, kRuler, kw, (int)std::ceil(gb) - kRuler))) return;
    const auto ivory = col::ink.darker(.05f), dim = col::ink2, edge = col::ink3, ebony = col::desk.brighter(.04f);
    g.setColour(ivory); g.fillRect(0.f, (float)kRuler, w, gb - kRuler);
    const auto* st = scaleSteps(); const int k1 = kAt(kRuler), k0 = kAt(gb); g.setFont(cond(11, true));
    for (int k = k1; k >= k0; k--) {
        const float y = Y(k); const int pc = k % 12; const bool in = !st || theory::inScale(k, v.root, *st);
        if (!in && !kBlack[pc]) { g.setColour(dim); g.fillRect(0.f, y, w, zy); }
        if (kBlack[pc]) { g.setColour(edge); g.fillRect(0.f, std::round(y + zy / 2), w, 1.f); g.setColour(!in ? col::btnHi : ebony); g.fillRect(0.f, y, w * .6f, zy - .5f); g.setColour(col::btnHi); g.fillRect(0.f, y, w * .6f, 1.f); }
        else if (pc == 0 || pc == 5) { g.setColour(edge); g.fillRect(0.f, std::round(y + zy) - 1, w, 1.f); }
        if (st && pc == v.root) { g.setColour(col::acc.darker(.2f)); g.fillRect(w - 4, y + 1, 4.f, zy - 2); }
        if ((pc == 0 && zy * 12 > 30) || (zy >= 19 && !kBlack[pc])) { g.setColour(pc == 0 ? col::desk : col::btnHi); text(g, str(nt::noteName(k)), 0, y + zy / 2 - 8, w - 7, 16, juce::Justification::centredRight); }
    }
    g.setColour(col::well); g.fillRect(w - 1, (float)kRuler, 1.f, gb - kRuler);
}
void PianoRoll::paintLane(juce::Graphics& g) {
    const float w = (float)cv->getWidth(), gb = gridBottom(), L = (float)laneHeight(), T0 = gb + kSplit, left = (float)kw, right = (float)rightEdge();
    g.setColour(col::panel2); g.fillRect(0.f, gb, w, (float)kSplit); g.setColour(mix(col::line2, col::ink3, .6f)); g.fillRect(w / 2 - 14, gb + 3, 28.f, 1.f);
    if (L < 12) return;
    const bool bi = v.prop != LaneVel; const float base = bi ? T0 + L / 2 : T0 + L - 1;
    g.setColour(col::panel); g.fillRect(0.f, T0, left, L);
    if (L > 60) { g.setFont(cond(11)); g.setColour(col::ink3); const char* hi = v.prop == LaneVel ? "100" : v.prop == LanePan ? "R" : "+100"; const char* lo = v.prop == LaneVel ? "0" : v.prop == LanePan ? "L" : "-100"; text(g, hi, 0, T0 + 1, left - 6, 14, juce::Justification::centredRight); text(g, lo, 0, T0 + L - 15, left - 6, 14, juce::Justification::centredRight); }
    juce::Graphics::ScopedSaveState save(g); if (!g.reduceClipRegion(juce::Rectangle<int>(kw, (int)T0, rightEdge() - kw, (int)std::ceil(L)))) return;
    g.setColour(mix(col::well, col::desk, .6f)); g.fillRect(left, T0, right - left, L); gridLines(g, T0, T0 + L);
    g.setColour(mix(col::panel2, col::desk, .3f)); for (float f : { .25f, .5f, .75f }) g.fillRect(left, std::round(T0 + L * f), right - left, 1.f);
    const auto colour = channelColour(); const auto& ns = notes(); const bool anySel = !v.sel.empty(); const auto clipR = g.getClipBounds().toFloat();
    const double t0 = tAt(clipR.getX() - 42), t1 = tAt(clipR.getRight() + 4);
    int count = 0; for (auto& n : ns) if (n.t >= t0 && n.t <= t1) count++;
    const bool round = count < 150, many = count > 500;
    // one batch per colour: 0..10 by velocity, 11 selected
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1 && !anySel) break;
        juce::RectangleList<float> solid[11], wash[11]; juce::Path dots[11]; float lastX = -1e9f;
        for (auto& n : ns) {
            if (n.t < t0 || n.t > t1) continue; const bool sel = anySel && v.sel.count(n.uid) > 0; if (anySel && sel != (pass == 1)) continue;
            const float x = std::round(X(n.t)), y = T0 + L - 1 - (L - 8) * laneNorm(n) - 1, wd = juce::jlimit(4.f, 40.f, (float)(n.d * v.zx) - 1);
            const int c = sel ? 10 : anySel ? 0 : juce::roundToInt(juce::jlimit(0.f, 1.f, n.vel) * 10);
            if (many) { if (x < lastX + 3) continue; lastX = x; solid[c].addWithoutMerging({ x, std::min(y, base), 2, std::max(1.f, std::abs(base - y)) }); solid[c].addWithoutMerging({ x - 1, y - 2, 4, 4 }); continue; }
            if (round) wash[c].addWithoutMerging({ x, std::min(y, base), wd, std::abs(base - y) });
            solid[c].addWithoutMerging({ x, std::min(y, base), 2, std::max(1.f, std::abs(base - y)) }); solid[c].addWithoutMerging({ x, y - 1, wd, 2 });
            if (round) dots[c].addEllipse(x + 1 - 3.4f, y - 3.4f, 6.8f, 6.8f); else solid[c].addWithoutMerging({ x - 2, y - 3, 6, 6 });
        }
        for (int c = 0; c < 11; c++) {
            if (solid[c].isEmpty()) continue;
            const auto cc = anySel && pass == 1 ? col::ink : anySel ? ramp(colour, .35f) : ramp(colour, .5f + .05f * (float)c);
            g.setColour(cc.withAlpha(.19f)); blit(g, wash[c]); g.setColour(cc); blit(g, solid[c]); if (round) g.fillPath(dots[c]);
        }
    }
    const float xe = X(patLen()); if (xe < right) { g.setColour(col::well.withAlpha(.55f)); g.fillRect(std::max(left, xe), T0, right - std::max(left, xe), L); }
}

void PianoRoll::paintMini(juce::Graphics& g) {
    const float w = (float)mini->getWidth(), h = (float)mini->getHeight(); g.fillAll(col::well); if (!ok()) return;
    const double M = maxT(), sc = w / M, b = bar(); const auto& ns = notes(); const auto e = nt::extent(ns);
    g.setColour(col::panel); g.fillRect(0.f, 0.f, (float)(patLen() * sc), h);
    g.setColour(col::btn); if (b * sc > 5) for (double t = 0; t < M; t += b) g.fillRect((float)std::round(t * sc), 0.f, 1.f, h);
    const double range = std::max(6, e.hi - e.lo); juce::RectangleList<float> l;
    std::array<float, 128> covered; covered.fill(-1e9f);
    for (auto& n : ns) { const float x = (float)(n.t * sc), nw = std::max(1.f, (float)(n.d * sc)); float& c = covered[(size_t)juce::jlimit(0, 127, (int)std::lround(n.key))]; if (x + nw <= c + 1) continue; c = x + nw; l.addWithoutMerging({ x, (float)(3 + (h - 8) * (1 - (n.key - (e.lo + e.hi) / 2.0 + range / 2) / range)), nw, 2.f }); }
    g.setColour(channelColour()); blit(g, l);
    const float a = (float)(v.sx / v.zx * sc), z = (float)((v.sx + rightEdge() - kw) / v.zx * sc), zz = std::min(w, z);
    g.setColour(juce::Colours::white.withAlpha(.085f)); g.fillRect(a, 0.f, zz - a, h); g.setColour(col::ink3); g.drawRect(a, 0.f, zz - a, h, 1.f); g.setColour(col::ink2); g.fillRect(a, 0.f, 3.f, h); g.fillRect(zz - 3, 0.f, 3.f, h);
}

void PianoRoll::paintOverlay(juce::Graphics& g) {
    if (!ok()) return; const float gb = gridBottom(), zy = (float)v.zy, w = (float)kw;
    { juce::Graphics::ScopedSaveState save(g); if (g.reduceClipRegion(juce::Rectangle<int>(0, kRuler, rightEdge(), (int)std::ceil(gb) - kRuler))) {
        if (lit.any()) { g.setColour(col::acc.withAlpha(.72f)); for (int k = 0; k < 128; k++) if (lit[(size_t)k]) g.fillRect(0.f, Y(k), kBlack[k % 12] ? w * .6f : w - 1, zy - 1); }
        if (hoverKey >= 0) { g.setColour(juce::Colours::white.withAlpha(.05f)); g.fillRect(w, Y(hoverKey), (float)rightEdge() - w, zy); g.setColour(col::acc.withAlpha(.25f)); g.fillRect(0.f, Y(hoverKey), w - 1, zy);
            if (zy >= 9) { g.setFont(cond(11, true)); g.setColour(col::desk); g.drawText(str(nt::noteName(hoverKey)), juce::Rectangle<float>(0, Y(hoverKey) + zy / 2 - 8, w - 7, 16), juce::Justification::centredRight); } }
    } }
    if (mark) { g.setColour(col::cool.withAlpha(.12f)); g.fillRect(*mark); g.setColour(col::cool); g.drawRect(*mark, 1.f); }
    if (line) { g.setColour(col::ink); if (dashed) { const float d[2] = { 4, 3 }; g.drawDashedLine(*line, d, 2, 1.5f); } else g.drawLine(*line, 1.5f); }
}
} // namespace ui
