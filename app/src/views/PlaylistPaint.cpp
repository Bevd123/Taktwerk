// Playlist drawing. Note previews, waveforms and labels are cached as images keyed by content and colour.
#include "../Recorder.h"
#include "views/PlaylistParts.h"
#include "views/BrowserSongs.h"
#include "views/SampleEditor.h"
#include <cmath>

namespace ui {
using tk::PClip;
using juce::Colour;
namespace {
const juce::Colour kLight { 0xffefe9e4 }, kDark { 0xff171418 };
float physical(juce::Graphics& g) { return std::max(.5f, g.getInternalContext().getPhysicalPixelScaleFactor()); }
float snapPx(float v, float scale) { return std::round(v * scale) / scale; }
void blit(juce::Graphics& g, const juce::Image& im, float x, float y, float scale) {                       // copies a cached image 1:1 onto device pixels
    g.setOpacity(1); if (scale == 1) g.drawImageAt(im, juce::roundToInt(x), juce::roundToInt(y)); else g.drawImageTransformed(im, juce::AffineTransform::scale(1 / scale).translated(snapPx(x, scale), snapPx(y, scale)));
}
uint64_t mixHash(uint64_t h, double v) { uint64_t b; std::memcpy(&b, &v, sizeof b); return (h ^ b) * 1099511628211ULL; }
/** the fade as it is heard: from (x0, floor) silent to (x1, top) full, or back when out */
void fadeCurve(juce::Path& path, int shape, float x0, float x1, float floor, float top, bool out, bool start) {
    const int n = shape == 1 ? juce::jlimit(2, 32, (int)std::abs(x1 - x0) / 4) : 1;
    for (int i = 0; i <= n; i++) { const float u = (float)i / (float)n, y = floor + (top - floor) * (float)ct::fadeGain(shape, out ? 1 - u : u); if (i == 0 && start) path.startNewSubPath(x0, y); else path.lineTo(x0 + (x1 - x0) * u, y); }
}

}

juce::Image& PlaylistView::cached(const juce::String& key, int w, int h, const std::function<void(juce::Graphics&)>& draw) {
    if (auto i = images.find(key); i != images.end()) return i->second;
    if (imagePixels > 10u << 20 || images.size() > 4000) { images.clear(); imagePixels = 0; }
    juce::Image im(juce::Image::ARGB, std::max(1, w), std::max(1, h), true, juce::SoftwareImageType()); { juce::Graphics g(im); draw(g); }
    imagePixels += (size_t)(im.getWidth() * im.getHeight()); return images.emplace(key, std::move(im)).first->second;
}
void PlaylistView::text(juce::Graphics& g, const juce::String& t, float x, float cy, float maxW, float size, Colour c, float scale, bool bold) {
    if (maxW < 9 || t.isEmpty()) return; const int w = (int)std::min(maxW, 260.f), h = (int)size + 6;
    juce::String key; key.preallocateBytes(64); key << "t" << (int)size << (bold ? "b" : "") << "|" << w << "|" << juce::roundToInt(scale * 100) << "|" << juce::String::toHexString((int)c.getARGB()) << t;
    auto& im = cached(key, (int)std::ceil((float)w * scale), (int)std::ceil((float)h * scale), [&](juce::Graphics& q) { q.addTransform(juce::AffineTransform::scale(scale)); q.setColour(c); q.setFont(cond(size, bold)); q.drawText(t, 0, 0, w, h, juce::Justification::centredLeft, true); });
    blit(g, im, x, cy - (float)h / 2, scale);
}

Colour PlaylistView::colourOf(const PClip& c) const {
    const auto& p = s.p(); const Colour grey(0xff8d8489); if (!c.color.empty()) return hex(c.color, grey); if (c.type == PClip::Audio) return hex(kAudioColour);
    if (c.type == PClip::Pattern) return c.ref >= 0 && c.ref < (int)p.patterns.size() ? hex(p.patterns[(size_t)c.ref].color, grey) : grey;
    return c.ref >= 0 && c.ref < (int)p.autos.size() ? hex(p.autos[(size_t)c.ref].color, grey) : grey;
}
juce::String PlaylistView::nameOf(PClip::Type type, int ref, const std::string& sample) const {
    const auto& p = s.p();
    if (type == PClip::Audio) { const auto q = p.sample(sample); return q ? str(q->name) : "Sample fehlt"; }
    if (type == PClip::Pattern) return ref >= 0 && ref < (int)p.patterns.size() ? str(p.patterns[(size_t)ref].name) : "?";
    return ref >= 0 && ref < (int)p.autos.size() ? str(p.autos[(size_t)ref].name) : "?";
}
juce::String PlaylistView::lengthText(double d) const {
    const double b = s.p().barTicks(); if (std::fmod(d, b) == 0 && d > 0) return juce::String((int)(d / b)) + (d == b ? " Takt" : " Takte");
    return juce::String(d / tk::kPPQ, 2).replaceCharacter('.', ',') + " Beats";
}
juce::String PlaylistView::autoText(int i, double v) const {
    if (i < 0 || i >= (int)s.p().autos.size()) return {}; const auto& a = s.p().autos[(size_t)i];
    if (a.addr.kind == tk::ParamAddr::None) return juce::String(juce::roundToInt(v * 100)) + " %";
    return str(tk::ops::format(a.addr.def, a.addr.def.denorm((float)v)));
}

const PlaylistView::PatInfo& PlaylistView::patInfo(int index) {
    const auto& p = s.p(); const auto& q = p.patterns[(size_t)index]; auto& info = infos[q.id]; if (info.gen == gen) return info; info.gen = gen;
    const double len = p.patLen(q); uint64_t h = mixHash(1469598103934665603ULL, len);
    for (size_t ch = 0; ch < q.notes.size(); ch++) { h = mixHash(h, (double)ch + .5); for (const auto& n : q.notes[ch]) h = mixHash(mixHash(mixHash(h, n.t), n.d), n.key + (n.mute ? 1000.0 : 0.0)); }
    if (h == info.hash && info.len == len) return info; info.hash = h; info.len = len; info.notes.clear();
    std::vector<const tk::PNote*> mel; std::vector<const std::vector<tk::PNote>*> drum; float lo = 999, hi = -999;
    for (const auto& list : q.notes) { if (list.empty()) continue; if (std::all_of(list.begin(), list.end(), [&](const tk::PNote& n) { return n.key == list[0].key; })) drum.push_back(&list); else for (const auto& n : list) { mel.push_back(&n); lo = std::min(lo, n.key); hi = std::max(hi, n.key); } }
    const float split = mel.empty() ? 0.f : drum.empty() ? 1.f : .62f, span = std::max(7.f, hi - lo + 1), rowsN = (float)std::max<size_t>(drum.size(), 4);
    for (const auto* n : mel) if (n->t < len) info.notes.push_back({ n->t, n->d, (hi - n->key + (span - (hi - lo + 1)) / 2) / span * split, split / span, n->mute });
    for (size_t r = 0; r < drum.size(); r++) for (const auto& n : *drum[r]) if (n.t < len) info.notes.push_back({ n.t, std::max(6.0, n.d * .8), split + ((float)r + (rowsN - (float)drum.size()) / 2) / rowsN * (1 - split), (1 - split) / rowsN * .72f, n.mute });
    return info;
}

void PlaylistView::paintPattern(juce::Graphics& g, const PClip& c, juce::Rectangle<float> b, Colour line, float scale) {
    if (c.ref < 0 || c.ref >= (int)s.p().patterns.size()) return; const auto& info = patInfo(c.ref);
    const float LW = (float)(info.len * px), nh = std::floor(b.getHeight() - 4); if (LW < 3 || nh < 3) return;
    const auto vis = g.getClipBounds().toFloat(); const float x0 = std::max(b.getX(), vis.getX()), x1 = std::min(b.getRight(), vis.getRight()), first = b.getX() - (float)(c.off * px), y = b.getY() + 2;
    if (x1 <= x0) return;
    int k = (int)std::floor((x0 - first) / LW); const bool img = LW * scale <= 2048; juce::Image* im = nullptr;
    auto note = [&](const PatInfo::N& n, float x, float top, float sx, float sy, juce::RectangleList<float>& r) { const float h = juce::jlimit(1.4f, 5.f, n.h * nh); r.addWithoutMerging({ x + (float)(n.t * px) * sx, top + n.y * (nh - h) * sy, std::max(1.f, (float)(n.d * px) * sx - .6f), h * sy }); };
    if (img) {
        juce::String key; key.preallocateBytes(64); key << "p" << c.ref << "|" << juce::String::toHexString((juce::int64)info.hash) << "|" << juce::roundToInt(LW * scale * 4) << "|" << juce::roundToInt(nh * scale) << "|" << juce::String::toHexString((int)line.getARGB());
        im = &cached(key, (int)std::ceil(LW * scale), (int)std::ceil(nh * scale), [&](juce::Graphics& q) {
            juce::RectangleList<float> on, muted; for (const auto& n : info.notes) note(n, 0, 0, scale, scale, n.mute ? muted : on);
            q.setColour(line); q.fillRectList(on); q.setColour(line.withMultipliedAlpha(.3f)); q.fillRectList(muted); });
    }
    for (; first + (float)k * LW < x1; k++) {
        const float x = first + (float)k * LW; g.setColour(line);
        if (im) blit(g, *im, x, y, scale);
        else { juce::RectangleList<float> on, muted; for (const auto& n : info.notes) { const float nx = x + (float)(n.t * px); if (nx > x1 || nx + (float)(n.d * px) < x0) continue; note(n, x, y, 1, 1, n.mute ? muted : on); } g.fillRectList(on); g.setColour(line.withMultipliedAlpha(.3f)); g.fillRectList(muted); }
        if (k > 0 && x > b.getX() + 1) { g.setColour(line.withMultipliedAlpha(.45f)); g.fillRect(std::round(x), b.getY(), 1.f, b.getHeight()); }
    }
}

float PlaylistView::gainY(const PClip& c, juce::Rectangle<float> b) const { return b.getBottom() - juce::jlimit(0.f, 1.f, std::sqrt(c.gain / 4)) * b.getHeight(); }
bool PlaylistView::fadeHandles(const PClip& c, juce::Rectangle<float> r) const { return r.getWidth() > 30 && r.getHeight() - kHead > 16 && (selection.count(c.uid) || hot.clip == c.uid || c.fadeIn > 0 || c.fadeOut > 0); }

juce::String PlaylistView::shownParam(const PClip& c) const { if (c.type != PClip::Audio) return {}; const auto i = shownCurve.find(c.uid); return i == shownCurve.end() ? juce::String() : str(i->second); }
juce::Rectangle<float> PlaylistView::chooserBox(const PClip& c) const {
    if (c.type != PClip::Audio) return {}; const auto r = rectOf(c); if (r.getHeight() < 26 || r.getWidth() < 100) return {};
    const auto param = shownParam(c).toStdString(); const auto* d = param.empty() ? nullptr : tk::clipParam(param);
    const float w = std::min(90.f, juce::GlyphArrangement::getStringWidth(cond(11), d ? str(d->name) : juce::String("Kurve")) + 22);
    const float right = std::min(r.getRight() - 1, (float)(canvas->getWidth() - kScroll)); if (right - w - 3 < std::max(r.getX(), (float)headW) + 30) return {};
    return { right - w - 2, r.getY() + 2, w, kHead - 3 };
}
juce::Rectangle<float> PlaylistView::chooserRect(int64_t u) const {
    const auto* c = ct::find(s.p(), u); const auto box = c ? chooserBox(*c) : juce::Rectangle<float>(); return box.isEmpty() ? box : box.translated((float)canvas->getX(), (float)canvas->getY());
}

/** a clip that stayed unwarped because its beat grid is doubtful says so, left of the curve chooser */
juce::Rectangle<float> PlaylistView::checkBox(const PClip& c) const {
    if (!openSampleEditorHook || !song::needsGridCheck(s.p(), c)) return {}; const auto r = rectOf(c); if (r.getHeight() < 26) return {};
    const auto chooser = chooserBox(c); const float w = juce::GlyphArrangement::getStringWidth(cond(11), "Raster prüfen"_u) + 10, right = chooser.isEmpty() ? std::min(r.getRight() - 1, (float)(canvas->getWidth() - kScroll)) : chooser.getX() - 1;
    if (right - w - 3 < std::max(r.getX(), (float)headW) + 20) return {};
    return { right - w - 2, r.getY() + 2, w, kHead - 3 };
}
juce::Rectangle<float> PlaylistView::checkRect(int64_t u) const {
    const auto* c = ct::find(s.p(), u); const auto box = c ? checkBox(*c) : juce::Rectangle<float>(); return box.isEmpty() ? box : box.translated((float)canvas->getX(), (float)canvas->getY());
}

/** the wave as it is heard: read through warping, tempo changes and speed curve, scaled by gain, gain curve and fades */
void PlaylistView::paintAudio(juce::Graphics& g, const PClip& c, juce::Rectangle<float> b, Colour line, float alpha, float scale) {
    const auto sample = s.p().sample(c.sample);
    if (!sample || !sample->frames()) { text(g, "Audiodaten fehlen", b.getX() + 5, b.getCentreY(), b.getWidth() - 8, 11, kLight, scale); return; }
    const auto vis = g.getClipBounds().toFloat(); const float x0 = std::max(b.getX(), vis.getX()), x1 = std::min(b.getRight(), vis.getRight()), nh = std::floor(b.getHeight() - 4), top = b.getY() + 2;
    if (nh >= 4 && x1 > x0) if (const auto peaks = s.peaks(c.sample)) {
        const tk::ClipTime src(s.p(), c, *tempoMap); const double sr = sample->sampleRate, frames = peaks->frames, step = 1.0 / (px * scale);   // ticks per device pixel
        const int from = std::max(0, (int)std::floor((x0 - b.getX()) * scale)), to = std::min((int)std::ceil((float)(c.d * px) * scale), (int)std::ceil((x1 - b.getX()) * scale));
        const bool shaped = c.fadeIn > 0 || c.fadeOut > 0 || tk::clipEnv(c, "gain"); const auto* song = c.reverse ? nullptr : ct::songOf(s.p(), c);
        const float mid = top + nh / 2, half = nh / 2; juce::RectangleList<float> wave, bars, beats; double at = src.source(from * step);
        const double bpb = song ? std::max(1, song->beatsPerBar) : 4; const bool fine = px * tk::kPPQ >= 14; double beat = song ? tk::beatAt(*song, at) : 0;
        for (int i = from; i < to; i++) {
            const double next = src.source((i + 1) * step); const float x = b.getX() + (float)i / scale, w = 1 / scale;
            double f0 = at * sr, f1 = next * sr; if (f1 < f0) std::swap(f0, f1); f1 = std::max(f1, f0 + 1); if (c.reverse) { const double q = f0; f0 = frames - f1; f1 = frames - q; }
            if (f1 > 0 && f0 < frames) {
                const auto [lo, hi] = peaks->range((int)std::max(0.0, f0), (int)std::min(frames, std::ceil(f1))); const float k = half * .96f * c.gain * (shaped ? (float)ct::envelopeAt(c, (i + .5) * step) : 1.f);
                const float y0 = mid - std::min(half, hi * k) - .4f, y1 = mid - std::max(-half, lo * k) + .4f; wave.addWithoutMerging({ x, y0, w, y1 - y0 });
            }
            if (song) {
                const double after = tk::beatAt(*song, next), n = std::ceil(beat - 1e-4);
                if (n < after - 1e-4) { if (std::fmod(std::fmod(n, bpb) + bpb, bpb) < .5) bars.addWithoutMerging({ x, b.getY(), w, b.getHeight() }); else if (fine) beats.addWithoutMerging({ x, b.getBottom() - 6, w, 6.f }); }
                beat = after;
            }
            at = next;
        }
        g.setColour(line); g.fillRectList(wave);
        if (song) { g.setColour(kLight.withAlpha(.34f * alpha)); g.fillRectList(bars); g.setColour(kLight.withAlpha(.5f * alpha)); g.fillRectList(beats); }
    }
    // the envelope of fades and gain, drawn over the wave
    const float fi = (float)(c.fadeIn * px), fo = (float)(c.fadeOut * px), by = b.getY(), yb = b.getBottom(), R = b.getRight(), gy = gainY(c, b);
    const bool emph = selection.count(c.uid) || hot.clip == c.uid;
    if (b.getHeight() > 8 && (emph || fi > 1 || fo > 1 || std::abs(c.gain - 1) > .001f)) {
        g.setColour(kLight.withAlpha((emph ? .95f : .7f) * alpha));
        const float a = b.getX() + fi, z = R - fo;
        juce::Path env; if (fi > .5f) fadeCurve(env, c.fadeShape, b.getX(), a, yb, gy, false, true); if (fo > .5f) fadeCurve(env, c.fadeShape, z, R, yb, gy, true, true);
        g.strokePath(env, juce::PathStrokeType(1.3f));
        if (shownParam(c).isEmpty()) g.fillRect(a, gy - .6f, std::max(0.f, z - a), 1.2f);
    }
    if (fadeHandles(c, rectOf(c))) {
        g.setColour(kLight.withAlpha(alpha));
        for (const float hx : { b.getX() + fi, R - fo - 1 }) g.fillRect(juce::jlimit(b.getX(), std::max(b.getX(), R - 7), hx - 3), by + 1, 7.f, 7.f);
    }
}

void PlaylistView::paintCurve(juce::Graphics& g, const ct::Points& pts, double off, const PClip& c, juce::Rectangle<float> r, const Colour* fill, Colour line, Colour body, float alpha, bool points) {
    const auto [y0, y1] = autoY(r); if (y1 - y0 < 6 || pts.empty()) return;
    const auto vis = g.getClipBounds().toFloat(); const double ta = off + (std::max(r.getX(), vis.getX() - 2) - r.getX()) / px, tb = std::min(off + c.d, off + (std::min(r.getRight(), vis.getRight() + 2) - r.getX()) / px);
    if (tb <= ta) return;
    auto X_ = [&](double t) { return r.getX() + (float)((t - off) * px); }; auto Y_ = [&, lo = y1, hi = y0](double v) { return lo - (float)v * (lo - hi); };
    juce::Path path; path.startNewSubPath(X_(ta), Y_(ct::curveValue(pts, ta)));
    auto it = std::upper_bound(pts.begin(), pts.end(), ta, [](double t, const tk::PAutoPoint& p) { return t < p.t; }); size_t i = it == pts.begin() ? 0 : (size_t)(it - pts.begin()) - 1;
    for (; i + 1 < pts.size() && pts[i].t < tb; i++) {
        const auto &p = pts[i], &q = pts[i + 1]; if (q.t < ta) continue;
        if (p.hold) { path.lineTo(X_(std::min(tb, q.t)), Y_(p.v)); if (q.t <= tb) path.lineTo(X_(q.t), Y_(q.v)); continue; }
        if (p.c == 0 && !p.smooth) { const double t = std::min(tb, q.t); path.lineTo(X_(t), Y_(ct::curveValue(pts, t))); if (q.t <= tb) path.lineTo(X_(q.t), Y_(q.v)); continue; }
        const double t0 = std::max(ta, p.t), t1 = std::min(tb, q.t); const int n = juce::jlimit(2, 400, (int)std::ceil((t1 - t0) * px / 3));
        for (int k = 1; k <= n; k++) { const double t = t0 + (t1 - t0) * k / n; path.lineTo(X_(t), Y_(ct::segValue(p, q, (t - p.t) / (q.t - p.t)))); }
    }
    path.lineTo(X_(tb), Y_(ct::curveValue(pts, tb)));
    if (fill) { juce::Path area = path; area.lineTo(X_(tb), r.getBottom()); area.lineTo(X_(ta), r.getBottom()); area.closeSubPath(); g.setColour(fill->withAlpha(.55f * alpha)); g.fillPath(area); }
    g.setColour(line.withMultipliedAlpha(alpha)); g.strokePath(path, juce::PathStrokeType(1.6f));
    if (!points || r.getHeight() < 30 || !((double)pts.size() * 9 < r.getWidth() || hot.clip == c.uid)) return;
    for (size_t k = 0; k < pts.size(); k++) {
        const auto& q = pts[k]; if (q.t < off || q.t > off + c.d) continue; const float x = X_(q.t); if (x < vis.getX() - 7 || x > vis.getRight() + 7) continue;
        const bool here = hot.clip == c.uid && hot.index == (int)k;
        if (k + 1 < pts.size()) { const auto& n = pts[k + 1]; const double mt = (q.t + n.t) / 2; if (!q.hold && (n.t - q.t) * px > 26 && std::abs(n.v - q.v) > .02f && mt < off + c.d) { const juce::Rectangle<float> m(X_(mt) - 3, Y_(ct::segValue(q, n, .5)) - 3, 6, 6); g.setColour((here && hot.part == Hit::Mid ? kLight : body).withMultipliedAlpha(alpha)); g.fillEllipse(m); g.setColour(line.withMultipliedAlpha(alpha)); g.drawEllipse(m, 1.2f); } }
        const float R = here && hot.part == Hit::Point ? 5.f : 3.6f; g.setColour((here && hot.part == Hit::Point ? juce::Colours::white : line).withMultipliedAlpha(alpha)); g.fillEllipse(x - R, Y_(q.v) - R, 2 * R, 2 * R);
    }
}

void PlaylistView::paintAuto(juce::Graphics& g, const PClip& c, juce::Rectangle<float> r, Colour fill, Colour line, Colour body, float alpha) {
    if (c.ref >= 0 && c.ref < (int)s.p().autos.size()) paintCurve(g, s.p().autos[(size_t)c.ref].pts, c.off, c, r, &fill, line, body, alpha, true);
}

/** clips that lie fully inside the canvas are composed once and then copied; identical clips share the picture */
void PlaylistView::paintClip(juce::Graphics& g, const PClip& c, bool quiet, float scale) {
    const auto r = rectOf(c); const float w = std::max(2.f, r.getWidth() - 1);
    if (r.getX() < (float)headW || r.getRight() > (float)canvas->getWidth() || r.getWidth() * r.getHeight() * scale * scale > 120000) return drawClip(g, c, quiet, scale);
    uint64_t h = 1469598103934665603ULL; auto add = [&](double v) { h = mixHash(h, v); };
    add((int)c.type); add(c.ref); add(w * scale); add(r.getHeight() * scale); add(c.off * px); add(px); add(scale); add(c.mute); add(quiet); add(selection.count(c.uid) > 0); add(colourOf(c).getARGB()); add((double)nameOf(c).hashCode64());
    if (hot.clip == c.uid) { add((int)hot.part + 1); add(hot.index); }
    add((double)juce::String(c.group).hashCode64());
    auto points = [&](const ct::Points& l) { for (const auto& q : l) { add(q.t); add(q.v); add(q.c); add(q.hold); add(q.smooth); } };
    if (c.type == PClip::Audio) {
        add((double)shownParam(c).hashCode64()); add(c.warp); add(!checkBox(c).isEmpty()); for (const auto& e : c.env) { add((double)juce::String(e.param).hashCode64()); points(e.pts); }
        if (const auto* q = ct::songOf(s.p(), c)) { add(q->bpm); add(q->first); add(q->beatsPerBar); for (const auto& m : q->marks) { add(m.sec); add(m.beat); } }
        if (!tempoMap->constant() && !c.warp) for (const double k : { 0.0, c.d / 3, c.d * 2 / 3, c.d }) add(tempoMap->seconds(c.t + k));
    }
    if (c.type == PClip::Pattern) { if (c.ref >= 0 && c.ref < (int)s.p().patterns.size()) add((double)patInfo(c.ref).hash); }
    else if (c.type == PClip::Audio) { const auto peaks = s.peaks(c.sample); add((double)(juce::pointer_sized_int)peaks.get()); add(s.p().tempo); add(c.gain); add(c.fadeIn); add(c.fadeOut); add(c.pitch); add(c.rate); add(c.stretch); add(c.reverse); add(c.fadeShape); }
    else if (c.ref >= 0 && c.ref < (int)s.p().autos.size()) points(s.p().autos[(size_t)c.ref].pts);
    auto it = composed.find(h);
    if (it == composed.end()) {
        if (composedPixels > 6u << 20 || composed.size() > 4000) { composed.clear(); composedPixels = 0; }
        juce::Image im(juce::Image::RGB, std::max(1, juce::roundToInt(w * scale)), std::max(1, juce::roundToInt(r.getHeight() * scale)), false, juce::SoftwareImageType());
        { juce::Graphics q(im); q.fillAll(juce::Colour(0xff242126)); q.addTransform(juce::AffineTransform::translation(-r.getX(), -r.getY()).scaled(scale)); drawClip(q, c, quiet, scale); }
        composedPixels += (size_t)(im.getWidth() * im.getHeight()); it = composed.emplace(h, std::move(im)).first;
    }
    blit(g, it->second, r.getX(), r.getY(), scale);
}

void PlaylistView::drawClip(juce::Graphics& g, const PClip& c, bool quiet, float scale) {
    auto r = rectOf(c); const float W = (float)canvas->getWidth(); const float alpha = quiet || c.mute ? .42f : 1.f; const bool on = selection.count(c.uid) > 0;
    const float w = std::max(2.f, r.getWidth() - 1), hh = r.getHeight() < 26 ? 0.f : (float)kHead;
    const Colour col = colourOf(c), headC = mix(col, .12f, 0xff1c1a1d), bodyC = mix(col, .68f, 0xff1c1a1d), line = mix(col, .38f, 0xffffffff), edge = mix(col, .8f, 0xff0e0c0f);
    const Colour ink = col.getPerceivedBrightness() > .42f ? kDark : juce::Colour(0xfff4efea);
    const juce::Rectangle<float> all(r.getX(), r.getY(), w, r.getHeight()), body(r.getX(), r.getY() + hh, r.getWidth(), r.getHeight() - hh);
    g.setColour(bodyC.withAlpha(alpha)); g.fillRect(all);
    if (r.getWidth() >= 5) {
        if (c.type == PClip::Pattern) paintPattern(g, c, body, line.withAlpha(alpha), scale);
        else if (c.type == PClip::Audio) {
            paintAudio(g, c, body, line.withAlpha(alpha), alpha, scale);
            const auto shown = shownParam(c).toStdString();
            for (const auto& e : c.env) if (e.param != shown && !tk::isRecord(e)) paintCurve(g, e.pts, 0, c, r, nullptr, curveColour(e.param).withAlpha(.45f), bodyC, alpha, false);
            if (!shown.empty()) if (const auto* e = tk::clipEnv(c, shown)) paintCurve(g, e->pts, 0, c, r, nullptr, curveColour(shown), bodyC, alpha, true);
        }
        else paintAuto(g, c, r, mix(col, .42f, 0xff1c1a1d), line, bodyC, alpha);
    }
    if (hh > 0) {
        g.setColour((on ? kLight : headC).withAlpha(alpha)); g.fillRect(r.getX(), r.getY(), w, hh);
        const Colour tc = (on ? juce::Colour(0xff1c181c) : ink).withAlpha(alpha);
        float lx = std::max(r.getX(), (float)headW) + 4;
        if (r.getWidth() > 46) { juce::Path t; t.addTriangle(lx, r.getY() + 5.5f, lx + 7, r.getY() + 5.5f, lx + 3.5f, r.getY() + 10); g.setColour(tc); g.fillPath(t); lx += 11; }
        auto name = nameOf(c);
        if (c.type == PClip::Audio) { if (c.reverse) name << " \xe2\x97\x82"_u; if (c.stretch) name << " \xe2\x86\x94 "_u << juce::String(c.rate * 100, 1).replaceCharacter('.', ',') << " %"; if (c.pitch != 0) name << " " << (c.pitch > 0 ? "+" : "") << juce::String(c.pitch, 2).trimCharactersAtEnd("0").trimCharactersAtEnd(".") << " HT"; }
        const auto box = chooserBox(c);
        const auto note = checkBox(c);
        text(g, name, lx, r.getY() + 7.5f, (!note.isEmpty() ? note.getX() : box.isEmpty() ? r.getX() + w : box.getX()) - lx - 3, 11.5f, tc, scale);
        if (!note.isEmpty()) { g.setColour(col::warn.withAlpha(alpha)); g.fillRoundedRectangle(note, 3); text(g, "Raster prüfen"_u, note.getX() + 5, note.getCentreY(), note.getWidth() - 6, 11, juce::Colour(0xff2b2210).withAlpha(alpha), scale); }
        if (!box.isEmpty()) {
            const CurveRef ref { {}, c.uid, shownParam(c).toStdString() }; g.setColour(juce::Colour(0xff1c1a1d).withAlpha(.8f * alpha)); g.fillRoundedRectangle(box, 3);
            text(g, ref.param.empty() ? juce::String("Kurve") : curveName(ref), box.getX() + 5, box.getCentreY(), box.getWidth() - 14, 11, (ref.param.empty() ? juce::Colour(0xffb9b0b4) : curveColour(ref.param)).withAlpha(alpha), scale);
            juce::Path down; const float tx = box.getRight() - 10, ty = box.getCentreY() - 2; down.addTriangle(tx, ty, tx + 6, ty, tx + 3, ty + 4); g.setColour(juce::Colour(0xffb9b0b4).withAlpha(alpha)); g.fillPath(down);
        }
    }
    if (!c.group.empty()) { g.setColour(groupColour(c.group).withAlpha(alpha)); g.fillRect(r.getX(), r.getBottom() - 4, w, 3.f); }
    if (c.mute) {
        juce::Graphics::ScopedSaveState save(g); g.reduceClipRegion(all.getSmallestIntegerContainer()); g.setColour(juce::Colour(0x800e0c0f));
        const float from = std::max((float)headW, r.getX()) - r.getHeight(); for (float x = from - std::fmod(from - r.getX(), 9.f); x < std::min(W, r.getX() + w); x += 9) g.drawLine(x, r.getBottom(), x + r.getHeight(), r.getY(), 1.5f);
    }
    g.setColour(on ? kLight : edge.withAlpha(alpha)); const float t = on ? 1.5f : 1.f;
    g.fillRect(r.getX() + 1, r.getY(), w - 2, t); g.fillRect(r.getX() + 1, r.getBottom() - t, w - 2, t); g.fillRect(r.getX(), r.getY() + 1, t, r.getHeight() - 2); g.fillRect(r.getX() + w - t, r.getY() + 1, t, r.getHeight() - 2);
}

/** overlapping audio clips: the lower one's fade stays visible, and a button offers matching fades */
void PlaylistView::paintOverlaps(juce::Graphics& g) {
    const auto vis = g.getClipBounds().toFloat();
    for (const auto& o : ct::overlapsOf(s.p())) {
        const auto* a = ct::find(s.p(), o.a); const auto r = rectOf(*a); const float x0 = X(o.from), x1 = X(o.to); if (x1 < vis.getX() || x0 > vis.getRight() || r.getBottom() < vis.getY() || r.getY() > vis.getBottom()) continue;
        const float hh = r.getHeight() < 26 ? 0.f : (float)kHead; const juce::Rectangle<float> body(r.getX(), r.getY() + hh, r.getWidth(), r.getHeight() - hh);
        if (a->fadeOut > 0) { g.setColour(kLight.withAlpha(.85f)); juce::Path env; fadeCurve(env, a->fadeShape, X(o.to - a->fadeOut), x1, body.getBottom(), gainY(*a, body), true, true); g.strokePath(env, juce::PathStrokeType(1.3f)); }
        if (o.matched) continue;
        g.setColour(juce::Colour(0x30f0c065)); g.fillRect(x0, body.getY(), x1 - x0, body.getHeight());
        if (x1 - x0 >= 18 && body.getHeight() >= 18) { const juce::Point<float> m((x0 + x1) / 2, body.getCentreY()); g.setColour(col::warn); g.fillEllipse(m.x - 8, m.y - 8, 16, 16); g.setColour(kDark); g.drawLine(m.x - 4, m.y - 4, m.x + 4, m.y + 4, 1.6f); g.drawLine(m.x - 4, m.y + 4, m.x + 4, m.y - 4, 1.6f); }
    }
}

void PlaylistView::paintHeads(juce::Graphics& g, int i0, int i1, float scale) {
    const auto& p = s.p(); const float H = (float)canvas->getHeight();
    std::vector<char> used(rows.size(), 0); for (const auto& c : p.clips) if (c.track >= 0 && c.track < (int)used.size()) used[(size_t)c.track] = 1;
    const bool solo = std::any_of(p.tracks.begin(), p.tracks.end(), [](const tk::PTrack& t) { return t.solo; });
    juce::Graphics::ScopedSaveState save(g); g.reduceClipRegion(0, kTop, headW, (int)H - kTop); g.setColour(juce::Colour(0xff2b282d)); g.fillRect(0, kTop, headW, (int)H - kTop);
    for (int i = i0; i <= i1 && i < (int)p.tracks.size(); i++) {
        const auto& t = p.tracks[(size_t)i]; const float y = Y(i), hh = (float)rowH(i); const bool audible = !t.mute && (!solo || t.solo), custom = t.color != "#6d666b" && !t.color.empty();
        g.setColour(juce::Colour(i == curTrack ? 0xff403b43 : 0xff312d33)); g.fillRect(0.f, y, (float)headW - 1, hh - 1);
        g.setColour(hex(t.color)); g.fillRect(0.f, y, custom ? 5.f : 3.f, hh - 1);
        const float cy = y + std::min(hh / 2, 22.f);
        text(g, str(t.name), 10, cy, (float)headW - 33, 12.5f, juce::Colour(audible ? used[(size_t)i] || custom ? 0xffefe9e4 : 0xffa79fa4 : 0xff77707a), scale);
        const float lx = (float)headW - 14; g.setColour(juce::Colour(t.solo ? 0xfff0c065 : audible ? used[(size_t)i] ? 0xffff6f59 : 0xff94564c : 0xff3d3840)); g.fillEllipse(lx - 5, cy - 5, 10, 10); g.setColour(juce::Colour(0xff1a181b)); g.drawEllipse(lx - 5, cy - 5, 10, 10, 1.5f);
    }
    const float yb = Y((int)rows.size() - 1); if (yb < H && (int)p.tracks.size() < ct::kMaxTracks) text(g, "+ Spur", 10, yb + 14, (float)headW - 12, 12.5f, juce::Colour(0xffa79fa4), scale);
    g.setColour(juce::Colour(0xff121013)); g.fillRect(headW - 1, kTop, 1, (int)H - kTop);
}

void PlaylistView::paintTop(juce::Graphics& g, float scale) {
    const auto& p = s.p(); const float W = (float)canvas->getWidth(); const double bar = p.barTicks(), beat = tk::kPPQ * 4.0 / p.sigD;
    g.setColour(juce::Colour(0xff141215)); g.fillRect(0, 0, (int)W, kTop);
    // the minimap changes only with the clips, so its picture is kept
    const double k = std::max(0.0, (W - headW - 2) / endTick()); int n = 8; uint64_t h = mixHash(mixHash(mixHash(14695981039346656037ULL, k), W - headW), scale);
    for (const auto& c : p.clips) { n = std::max(n, c.track + 1); h = mixHash(mixHash(mixHash(mixHash(h, c.t), c.d), c.track), (double)(c.mute ? 0u : colourOf(c).getARGB())); }
    auto it = composed.find(h);
    if (it == composed.end()) {
        juce::Image im(juce::Image::RGB, std::max(1, juce::roundToInt((W - (float)headW) * scale)), juce::roundToInt(kOv * scale), false, juce::SoftwareImageType());
        { juce::Graphics q(im); q.fillAll(juce::Colour(0xff141215)); q.addTransform(juce::AffineTransform::scale(scale)); const float rh = (float)(kOv - 4) / (float)n;
          for (const auto& c : p.clips) { q.setColour(c.mute ? juce::Colour(0xff57505b) : mix(colourOf(c), .12f, 0xff1c1a1d)); q.fillRect((float)(c.t * k), 2 + (float)c.track * rh, std::max(1.f, (float)(c.d * k) - .5f), std::max(1.f, rh - (rh > 2.5f ? .6f : 0))); } }
        composedPixels += (size_t)(im.getWidth() * im.getHeight()); it = composed.emplace(h, std::move(im)).first;
    }
    blit(g, it->second, (float)headW, 0, scale);
    const float a = (float)(headW + vx * k), b = std::max(10.f, (float)((W - headW) / px * k));
    g.setColour(juce::Colour(0x1cefe9e4)); g.fillRect(a, 0.f, b, (float)kOv); g.setColour(juce::Colour(0xaaefe9e4)); g.drawRect(a, 0.f, b, (float)kOv, 1.f);
    {
        juce::Graphics::ScopedSaveState save(g); g.reduceClipRegion(headW, kOv, (int)W - headW, kTop - kOv);
        g.setColour(juce::Colour(0xff242126)); g.fillRect(headW, kOv, (int)W, kLoop); g.setColour(juce::Colour(0xff353137)); g.fillRect(headW, kOv + kLoop, (int)W, kBars);
        if (p.loopB > p.loopA) {
            const float x = X(p.loopA), w = (float)((p.loopB - p.loopA) * px);
            g.setColour(p.loopOn ? col::cool : juce::Colour(0xff4f4953)); g.fillRoundedRectangle(x, kOv + 2.f, std::max(4.f, w), kLoop - 4.f, 3);
            if (w > 40) text(g, "Loop", std::max(x, (float)headW) + 6, kOv + kLoop / 2.f, w - 8, 11, juce::Colour(p.loopOn ? 0xff16282a : 0xffa79fa4), scale);
        }
        int st = 1; while (st * bar * px < 30) st *= 2; const float y = kOv + kLoop;
        if (beat * px > 12) { g.setColour(juce::Colour(0xff6d666b)); for (double t = std::floor(vx / beat) * beat; X(t) < W; t += beat) g.fillRect(std::round(X(t)), y + kBars - 5, 1.f, 5.f); }
        for (int q = (int)std::floor(vx / bar / st) * st; X(q * bar) < W; q += st) {
            const float x = std::round(X(q * bar)); g.setColour(juce::Colour(0xff6d666b)); g.fillRect(x, y + 4, 1.f, (float)kBars);
            text(g, juce::String(q + 1), x + 4, y + kBars / 2.f, 40, 12, juce::Colour(q % 4 ? 0xffb9b0b4 : 0xffefe9e4), scale);
        }
        for (const auto& m : p.markers) {
            const float x = X(m.t), w = juce::GlyphArrangement::getStringWidth(cond(11), str(m.name)) + 12; if (x + w < headW || x > W) continue;
            juce::Path f; f.startNewSubPath(x, y + 2); f.lineTo(x + w, y + 2); f.lineTo(x + w - 5, y + kBars / 2.f); f.lineTo(x + w, y + kBars - 2); f.lineTo(x, y + kBars - 2); f.closeSubPath(); g.setColour(col::warn); g.fillPath(f);
            text(g, str(m.name), x + 4, y + kBars / 2.f, w - 4, 11, juce::Colour(0xff2b2210), scale);
        }
    }
    g.setColour(juce::Colour(0xff121013)); g.fillRect(0, kTop - 1, (int)W, 1); g.setColour(juce::Colour(0xff2b282d)); g.fillRect(0, 0, headW - 1, kTop - 1);
    g.setColour(s.ui.song ? col::ink : col::ink3); g.setFont(font(15, true)); g.drawText(shownPos, 0, kOv, headW - 1, kTop - kOv - 1, juce::Justification::centred);
}

void PlaylistView::paintCanvas(juce::Graphics& g) {
    const auto& p = s.p(); const int W = canvas->getWidth(), H = canvas->getHeight(); const float scale = physical(g); const auto vis = g.getClipBounds();
    const double bar = p.barTicks(), beat = tk::kPPQ * 4.0 / p.sigD; const int i0 = std::max(0, trackAt((float)std::max(kTop, vis.getY()))), i1 = std::min((int)rows.size() - 2, std::max(0, trackAt((float)vis.getBottom())));
    {
        juce::Graphics::ScopedSaveState save(g);
        if (g.reduceClipRegion(headW, kTop, W - headW, H - kTop)) {
            const auto cb = g.getClipBounds().toFloat(); const double t0 = std::max(0.0, T(cb.getX() - 1)), t1 = T(cb.getRight() + 1); const float yEnd = std::min((float)H, Y((int)rows.size() - 1));
            g.setColour(juce::Colour(0xff19171a)); g.fillRect(cb); g.setColour(juce::Colour(0xff242126)); g.fillRect((float)headW, (float)kTop, (float)(W - headW), yEnd - kTop);
            g.setColour(juce::Colour(0xff29262b)); for (double q = std::floor(t0 / bar / 8) * 8; q * bar < t1; q += 8) g.fillRect(X((q + 4) * bar), (float)kTop, (float)(4 * bar * px), yEnd - kTop);
            if (curTrack >= i0 && curTrack <= i1) { g.setColour(juce::Colour(0x07ffffff)); g.fillRect((float)headW, Y(curTrack), (float)W, (float)rowH(curTrack)); }
            auto lines = [&](double st, juce::Colour c) { if (st * px < 7) return; g.setColour(c); for (double t = std::ceil(t0 / st) * st; t < t1; t += st) g.fillRect(juce::roundToInt(X(t)), kTop, 1, (int)yEnd - kTop); };
            lines(tk::kStep, juce::Colour(0x991f1d21)); lines(beat, juce::Colour(0xff1c1a1e)); double bs = bar; while (bs * px < 9) bs *= 2; lines(bs, juce::Colour(0xff121013));
            g.setColour(juce::Colour(0xff161417)); for (int i = i0; i <= i1 + 1 && i < (int)rows.size(); i++) g.fillRect((float)headW, Y(i) - 1, (float)W, 1.f);
            for (const auto& m : p.markers) { g.setColour(juce::Colour(0x55f0c065)); g.fillRect(std::round(X(m.t)), (float)kTop, 1.f, (float)H); }
            if (p.loopOn && p.loopB > p.loopA) { g.setColour(juce::Colour(0x0d9fd3d6)); g.fillRect(X(p.loopA), (float)kTop, (float)((p.loopB - p.loopA) * px), (float)H); g.setColour(juce::Colour(0x669fd3d6)); g.fillRect(std::round(X(p.loopA)), (float)kTop, 1.f, (float)H); g.fillRect(std::round(X(p.loopB)), (float)kTop, 1.f, (float)H); }
            const bool solo = std::any_of(p.tracks.begin(), p.tracks.end(), [](const tk::PTrack& t) { return t.solo; });
            std::vector<const PClip*> late;
            auto draw = [&](const PClip& c) { const bool quiet = c.track < (int)p.tracks.size() && (p.tracks[(size_t)c.track].mute || (solo && !p.tracks[(size_t)c.track].solo)); paintClip(g, c, quiet, scale); };
            for (const auto& c : p.clips) { if (c.track < i0 || c.track > i1 || c.t > t1 || c.t + c.d < t0 - 4 / px) continue; if (selection.count(c.uid)) late.push_back(&c); else draw(c); }
            for (const auto* c : late) draw(*c);
            paintOverlaps(g);
            if (p.clips.empty()) { g.setColour(col::ink3); g.setFont(font(14)); g.drawFittedText("Klick setzt den gewählten Clip, Rechtsklick löscht ihn"_u, headW + 8, kTop + 40, W - headW - 16, 80, juce::Justification::centred, 3); }
        }
    }
    if (vis.getX() < headW) paintHeads(g, i0, i1, scale);
    if (vis.getY() < kTop) paintTop(g, scale);
    const int view = H - kTop, total = std::max(view, rows.back() + 40);
    if (total > view && vis.getRight() > W - kScroll) { g.setColour(juce::Colour(0x99141215)); g.fillRect(W - kScroll, kTop, kScroll, view); g.setColour(juce::Colour(0xff5f5863)); g.fillRoundedRectangle((float)(W - kScroll + 2), (float)(kTop + vy / total * view + 1), kScroll - 4.f, std::max(24.f, (float)view / (float)total * (float)view) - 2, 3); }
}

void PlaylistView::paintOver(juce::Graphics& g) {
    const float scale = physical(g); const int n = (int)rows.size() - 1;
    g.reduceClipRegion(headW, 0, std::max(0, over->getWidth() - headW), over->getHeight());
    auto box = [&](const Ghost& q) {
        if (q.track < 0 || q.track >= n) return; const juce::Rectangle<float> r(X(q.t), Y(q.track) + 1, std::max(4.f, (float)(q.d * px) - 1), (float)rowH(q.track) - 2); if (r.getBottom() < kTop) return;
        g.setColour(q.colour.withAlpha(.18f)); g.fillRoundedRectangle(r, 3); g.setColour(q.colour); g.drawRoundedRectangle(r.reduced(.5f), 3, 1);
        text(g, q.name, r.getX() + 6, r.getY() + 9, r.getWidth() - 8, 11, col::ink, scale);
    };
    if (s.recorder && s.recorder->active()) paintRecording(g, scale);
    if (dropGhost) box(*dropGhost); else if (ghost && !act) box(*ghost);
    if (marquee) { g.setColour(juce::Colour(0x1aefe9e4)); g.fillRect(*marquee); g.setColour(col::ink); const float d[] = { 4, 3 }; const auto r = *marquee; for (const auto& l : { juce::Line<float>(r.getTopLeft(), r.getTopRight()), juce::Line<float>(r.getTopRight(), r.getBottomRight()), juce::Line<float>(r.getBottomRight(), r.getBottomLeft()), juce::Line<float>(r.getBottomLeft(), r.getTopLeft()) }) g.drawDashedLine(l, d, 2, 1); }
    if (range) if (const auto* c = ct::find(s.p(), range->clip)) {
        const auto r = rectOf(*c); const juce::Rectangle<float> sel(X(range->from), r.getY(), (float)((range->to - range->from) * px), r.getHeight()); g.setColour(col::acc.withAlpha(.24f)); g.fillRect(sel); g.setColour(col::acc); g.fillRect(sel.getX(), sel.getY(), 1.5f, sel.getHeight()); g.fillRect(sel.getRight() - 1.5f, sel.getY(), 1.5f, sel.getHeight());
    }
    if (cutLine) { g.setColour(col::acc); g.fillRect(std::round(X(cutLine->t)) - .25f, Y(std::min(cutLine->a, cutLine->b)), 1.5f, Y(std::max(cutLine->a, cutLine->b) + 1) - Y(std::min(cutLine->a, cutLine->b))); }
}
/** the clip that grows while recording, on the track it will land on */
void PlaylistView::paintRecording(juce::Graphics& g, float scale) {
    const auto live = s.recorder->live(); if (!s.ui.song || live.to <= live.from) return;
    const int track = tk::ops::freeTrack(s.p(), live.from, live.to - live.from), n = (int)rows.size() - 1; if (track >= n) return;
    const juce::Rectangle<float> r(X(live.from), Y(track) + 1, std::max(3.f, (float)((live.to - live.from) * px)), (float)rowH(track) - 2); if (r.getBottom() < kTop || r.getY() > over->getHeight()) return;
    juce::Graphics::ScopedSaveState save(g); g.reduceClipRegion(headW, kTop, over->getWidth() - headW, over->getHeight() - kTop);
    const juce::Colour red(0xffe0453a); g.setColour(juce::Colour(0xf0381c1e)); g.fillRoundedRectangle(r, 3);
    const auto body = r.withTrimmedTop(15).reduced(0, 2); g.setColour(juce::Colour(0xffff9a8c));
    for (size_t i = 0; i < live.wave.size(); i++) {
        const float x = X(live.wave[i].first), w = std::max(1.f, i + 1 < live.wave.size() ? X(live.wave[i + 1].first) - x : 1.f);
        const float lo = juce::jlimit(-1.f, 1.f, live.wave[i].second.first), hi = juce::jlimit(-1.f, 1.f, live.wave[i].second.second);
        g.fillRect(x, body.getCentreY() - hi * body.getHeight() / 2, w, std::max(1.f, (hi - lo) * body.getHeight() / 2));
    }
    for (const auto& q : live.notes) g.fillRect(X(q[0]), body.getBottom() - (float)juce::jlimit(0.0, 1.0, (q[2] - 24) / 72) * body.getHeight(), std::max(2.f, (float)(q[1] * px)), 2.f);
    g.setColour(red); g.drawRoundedRectangle(r.reduced(.5f), 3, 1.5f);
    text(g, "Aufnahme", r.getX() + 6, r.getY() + 9, r.getWidth() - 8, 11, col::ink, scale, true);
}
} // namespace ui
