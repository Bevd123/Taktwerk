// Playlist mouse handling: hit testing, one action object per drag, hover.
#include "views/PlaylistParts.h"
#include "tk/remix.h"
#include "views/BrowserSongs.h"
#include <cmath>

namespace ui {
using tk::PClip; using tk::Project;
namespace {
double roundTo(double t, double g) { return g > 0 ? std::round(t / g) * g : std::round(t); }
double floorTo(double t, double g) { return g > 0 ? std::floor(t / g) * g : std::floor(t); }
using Gest = std::shared_ptr<Session::Gesture>;
void finish(Gest& g, bool keep) { if (!g) return; if (!keep) g->cancel(); g.reset(); }
}

PlaylistView::Hit PlaylistView::hit(juce::Point<float> p) const {
    const auto& P = s.p(); const float x = p.x, y = p.y, W = (float)canvas->getWidth(), H = (float)canvas->getHeight(); Hit h;
    if (y < kOv) { h.zone = x < headW ? Hit::Corner : Hit::Over; return h; }
    if (y < kTop) {
        if (x < headW) { h.zone = Hit::Corner; return h; }
        h.zone = y < kOv + kLoop ? Hit::Loop : Hit::Ruler; h.t = std::max(0.0, T(x));
        if (h.zone == Hit::Ruler) for (int i = (int)P.markers.size() - 1; i >= 0; i--) { const float a = X(P.markers[(size_t)i].t); if (x >= a - 2 && x < a + juce::GlyphArrangement::getStringWidth(cond(11), str(P.markers[(size_t)i].name)) + 12) { h.marker = i; break; } }
        return h;
    }
    const int i = trackAt(y), n = (int)rows.size() - 1;
    if (x < headW) {
        if (i >= n) { h.zone = Hit::Add; return h; }
        h.zone = Hit::Head; h.track = i; const double q = y - kTop + vy;
        if (rows[(size_t)i + 1] - q < 4) h.part = Hit::Size; else if (i > 0 && q - rows[(size_t)i] < 2) { h.part = Hit::Size; h.track = i - 1; } else h.part = x > headW - 26 ? Hit::Led : Hit::Name;
        return h;
    }
    if (x > W - kScroll && rows.back() > H - kTop - 40) { h.zone = Hit::VBar; return h; }
    h.zone = Hit::Grid; h.track = i < n ? i : -1; h.t = std::max(0.0, T(x));
    // the crossfade button sits above both clips
    for (const auto& o : ct::overlapsOf(P)) {
        if (o.matched) continue; const auto* a = ct::find(P, o.a); if (a->track != i) continue; const auto r = rectOf(*a); const float hh = r.getHeight() < 26 ? 0.f : (float)kHead, x0 = X(o.from), x1 = X(o.to);
        if (x1 - x0 >= 18 && r.getHeight() - hh >= 18 && p.getDistanceFrom({ (x0 + x1) / 2, r.getY() + hh + (r.getHeight() - hh) / 2 }) <= 9) { h.part = Hit::Fade; h.clip = o.a; h.other = o.b; return h; }
    }
    const PClip* c = nullptr;
    for (auto k = P.clips.rbegin(); k != P.clips.rend(); ++k) {
        const auto& q = *k; if (q.track != i) continue; const float a = X(q.t), b = a + std::max(4.f, (float)(q.d * px));
        if (x >= a && x < b + 3 && (!c || (x < b && x >= X(c->t) + (float)(c->d * px)) || (selection.count(q.uid) && !selection.count(c->uid)))) c = &q;
    }
    if (!c) return h;
    const auto r = rectOf(*c); const float hh = r.getHeight() < 26 ? 0.f : (float)kHead, ew = std::min(7.f, r.getWidth() / 4); h.clip = c->uid;
    if (chooserBox(*c).contains(p)) { h.part = Hit::Chooser; return h; }
    if (c->type == PClip::Audio && checkBox(*c).contains(p)) { h.part = Hit::Check; return h; }
    const auto ref = curveOf(c->uid); const bool isAuto = c->type == PClip::Auto, curved = isAuto ? c->ref >= 0 : !ref.param.empty();
    if (curved && r.getHeight() >= 30 && y > r.getY() + hh) {
        static const ct::Points none; const auto* found = curvePoints(ref); const auto& pts = found ? *found : none; const auto [y0, y1] = autoY(r); const double off = curveOff(ref);
        auto PX = [&](double t) { return r.getX() + (float)((t - off) * px); }; auto PY = [&, lo = y1, hi = y0](double v) { return lo - (float)v * (lo - hi); };
        float best = 9;
        for (int k = 0; k < (int)pts.size(); k++) { const auto& q = pts[(size_t)k]; if (q.t < off - 1 || q.t > off + c->d + 1) continue; const float d = p.getDistanceFrom({ PX(q.t), PY(q.v) }); if (d < best) { best = d; h.part = Hit::Point; h.index = k; } }
        if (h.part == Hit::Point) return h;
        const double t = off + (x - r.getX()) / px;
        for (int k = 0; k + 1 < (int)pts.size(); k++) {
            const auto &q = pts[(size_t)k], &m = pts[(size_t)k + 1]; if (q.hold || t < q.t || t > m.t || std::abs(m.v - q.v) <= .02f || (m.t - q.t) * px <= 12) continue;
            const float line = PY(ct::segValue(q, m, (t - q.t) / (m.t - q.t))), dot = (m.t - q.t) * px > 26 ? p.getDistanceFrom({ PX((q.t + m.t) / 2), PY(ct::segValue(q, m, .5)) }) : 99.f;
            if (std::abs(line - y) < 4.5f || dot < 8) { h.part = Hit::Mid; h.index = k; return h; }
        }
        if (!isAuto && y < r.getY() + hh + 10) { const float fi = r.getX() + (float)(c->fadeIn * px), fo = r.getRight() - (float)(c->fadeOut * px); if (std::abs(x - std::max(fi, r.getX() + 4)) < 7) { h.part = Hit::FadeIn; return h; } if (std::abs(x - std::min(fo, r.getRight() - 4)) < 7) { h.part = Hit::FadeOut; return h; } }
        if (x >= r.getX() + ew && x <= r.getRight() - ew && (isAuto || !pts.empty())) { h.part = Hit::Curve; return h; }
        if (!isAuto) { if (x < r.getX() + ew) h.part = Hit::Left; else if (x > r.getRight() - ew) h.part = Hit::Right; return h; }
    }
    if (hh > 0 && r.getWidth() > 46 && y < r.getY() + hh && x < std::max((float)headW, r.getX()) + 15 && x > r.getX() + 3) { h.part = Hit::MenuBtn; return h; }
    if (c->type == PClip::Audio && r.getWidth() > 30 && r.getHeight() - hh > 12 && y > r.getY() + hh) {
        const juce::Rectangle<float> body(r.getX(), r.getY() + hh, r.getWidth(), r.getHeight() - hh);
        const float fi = r.getX() + (float)(c->fadeIn * px), fo = r.getRight() - (float)(c->fadeOut * px);
        if (y < body.getY() + 10) { const float a = std::abs(x - std::max(fi, r.getX() + 4)), b = std::abs(x - std::min(fo, r.getRight() - 4)); if (a < 7 && a <= b) { h.part = Hit::FadeIn; return h; } if (b < 7) { h.part = Hit::FadeOut; return h; } }
        if (r.getWidth() > 50 && body.getHeight() > 20 && x > std::max(fi, r.getX() + ew) && x < std::min(fo, r.getRight() - ew) && std::abs(y - gainY(*c, body)) <= 3.5f) { h.part = Hit::Gain; return h; }
    }
    if (x < r.getX() + ew) h.part = Hit::Left; else if (x > r.getRight() - ew) h.part = Hit::Right;
    return h;
}

void PlaylistView::down(const juce::MouseEvent& e) {
    if (act) return;
    grabKeyboardFocus(); ghost.reset(); over->repaint(); prevFresh = freshClick; freshClick = false;
    const auto p = e.position; actFrom = lastPos = p; lastMods = e.mods;
    if (e.mods.isMiddleButtonDown()) act = panAct(p); else if (e.mods.isPopupMenu()) act = rightDown(p, e.mods); else act = begin(p, e.mods);
}
void PlaylistView::drag(const juce::MouseEvent& e) {
    if (!act) return; lastPos = e.position; lastMods = e.mods;
    if (!act->moved && e.position.getDistanceFrom(actFrom) < 3) return;
    act->moved = true; act->move(e.position, e.mods); over->repaint();
}
void PlaylistView::up(const juce::MouseEvent& e) { stopAct(e.mods, true); if (getLocalBounds().contains(e.getEventRelativeTo(this).getPosition())) hover(e); }
void PlaylistView::stopAct(juce::ModifierKeys m, bool ok) {
    if (!act) return; auto a = std::move(*act); act.reset();
    if (ok) { if (a.end) a.end(m, a.moved); } else if (a.cancel) a.cancel();
    a = {}; marquee.reset(); cutLine.reset(); canvas->setMouseCursor(juce::MouseCursor::NormalCursor); over->repaint(); canvas->repaint();
}

std::optional<PlaylistView::Act> PlaylistView::begin(juce::Point<float> p0, juce::ModifierKeys mods) {
    const auto o = hit(p0); const auto& P = s.p(); Act none;
    if (o.zone == Hit::Over) {
        const double k = (canvas->getWidth() - headW - 2) / endTick(); const float a = (float)(headW + vx * k), b = std::max(10.f, (float)((canvas->getWidth() - headW) / px * k)); float gx = p0.x - a; if (gx < 0 || gx > b) gx = b / 2;
        Act q; q.move = [this, k, gx](juce::Point<float> p, juce::ModifierKeys) { vx = (p.x - gx - headW) / k; clampView(); canvas->repaint(); updateHead(s.tick()); }; q.move(p0, mods); return q;
    }
    if (o.zone == Hit::VBar) { Act q; const double from = vy, total = rows.back() + 40; q.move = [this, from, total, p0](juce::Point<float> p, juce::ModifierKeys) { vy = from + (p.y - p0.y) * total / std::max(1, canvas->getHeight() - kTop); clampView(); canvas->repaint(); }; return q; }
    if (o.zone == Hit::Corner) { none.end = [this](juce::ModifierKeys, bool) { rulerMenu(s.ui.song ? s.tick() : 0).show(); }; return none; }
    if (o.zone == Hit::Add) { none.end = [this](juce::ModifierKeys, bool) { change("Spur hinzufügen"_u, Playlist, [](Project& q) { ct::ensureTracks(q, (int)q.tracks.size() + 4); }); }; return none; }
    if (o.zone == Hit::Loop || (o.zone == Hit::Ruler && mods.isCommandDown())) return loopAct(o, p0);
    if (o.zone == Hit::Ruler) {
        if (o.marker >= 0) {
            Act q; const int i = o.marker; const double t0 = P.markers[(size_t)i].t; Gest g = s.gesture("Marker verschieben");
            q.move = [this, g, i, t0, p0](juce::Point<float> p, juce::ModifierKeys m) { const double t = std::max(0.0, roundTo(t0 + T(p.x) - T(p0.x), grid(m))); g->fromStart(Playlist, [i, t](Project& x) { x.markers[(size_t)i].t = t; std::stable_sort(x.markers.begin(), x.markers.end(), [](const tk::PMarker& a, const tk::PMarker& b) { return a.t < b.t; }); }); };
            q.end = [this, g, t0](juce::ModifierKeys, bool moved) mutable { if (!moved) seek(t0); finish(g, moved); }; q.cancel = [g]() mutable { finish(g, false); }; return q;
        }
        Act q; q.scroll = true; q.move = [this](juce::Point<float> p, juce::ModifierKeys m) { const double g = m.isAltDown() ? 0 : std::min(grid(m) > 0 ? grid(m) : (double)tk::kStep, (double)tk::kPPQ); seek(roundTo(std::max(0.0, T(p.x)), g)); }; q.move(p0, mods); return q;
    }
    if (o.zone == Hit::Head) return headAct(o, p0);
    if (o.zone != Hit::Grid) return {};

    if (o.track >= 0) curTrack = o.track;
    const PClip* c = o.clip ? ct::find(P, o.clip) : nullptr; canvas->repaint(); const bool single = mods.isAltDown();
    if (range && !(c && tool == Select)) { range.reset(); over->repaint(); }
    if (tool == Zoom) return marqueeAct(p0, false, true);
    if (tool == Play) { const double g = grid(mods); seek(floorTo(o.t, g > 0 ? std::min(g, (double)tk::kPPQ) : 0)); if (!s.playing()) s.play(); return none; }
    if (c && o.part == Hit::Fade) { none.end = [this, a = o.clip, b = o.other](juce::ModifierKeys, bool) { change("Crossfade", Playlist, [a, b](Project& q) { ct::crossfade(q, { a, b }); }); s.hint("Crossfade: passende Aus- und Einblende. Die Griffe oben am Clip ändern die Länge."_u); }; return none; }
    if (c && o.part == Hit::Check) { none.end = [this, sample = c->sample](juce::ModifierKeys, bool) { song::checkGrid(s, sample); }; return none; }
    if (c && o.part == Hit::Chooser) { none.end = [this, id = o.clip](juce::ModifierKeys, bool) { chooserMenu(id).show(); }; return none; }
    auto withGroup = [this, single](int64_t u) { ct::Ids ids { u }; if (!single) for (const auto k : tk::remix::members(s.p(), u)) ids.insert(k); return ids; };
    if (mods.isCommandDown() && !mods.isShiftDown() && !(c && o.part == Hit::Point)) { if (c) { const bool had = selection.count(c->uid) > 0; for (const auto k : withGroup(c->uid)) if (had) selection.erase(k); else selection.insert(k); canvas->repaint(); } return marqueeAct(p0, true, false); }
    if (!c) {
        if (o.track < 0 && tool != Select) return {};
        if (tool == Draw) {
            auto n = sourceClip(P, o.track, floorTo(o.t, grid(mods))); if (n.d <= 0) return {};
            selection = { n.uid }; freshClick = true; Gest g = s.gesture("Clip setzen");
            return moveAct({ X(n.t) + std::max(4.f, p0.x - X(n.t)), p0.y }, n.uid, g, { n }, true);
        }
        if (tool == Paint) return paintAct(o, mods);
        if (tool == Slice) return sliceAct(o, mods);
        if (tool == Select) return marqueeAct(p0, mods.isShiftDown(), false);
        if (tool == Delete) return eraseAct(o);
        selection.clear(); canvas->repaint(); return {};
    }
    if (tool == Delete) return eraseAct(o);
    if (tool == Mute) return muteAct(o);
    if (tool == Slice) return sliceAct(o, mods);
    const int64_t id = c->uid; const auto type = c->type; const int ref = c->ref; const std::string sample = c->sample;
    if (o.part == Hit::MenuBtn) { none.end = [this, id](juce::ModifierKeys, bool) { clipMenu(id, {}).show(); }; return none; }
    if (tool == Select && type == PClip::Audio && o.part == Hit::Body && p0.y > rectOf(*c).getY() + kHead) { selection = withGroup(id); canvas->repaint(); return rangeAct(p0, id); }
    const bool picked = selection.count(id) > 0;
    if (!picked) selection = withGroup(id);
    if (o.part != Hit::Point && o.part != Hit::Mid && o.part != Hit::Curve) setSource(type, type == PClip::Audio ? sample : type == PClip::Pattern ? s.p().patterns[(size_t)ref].id : s.p().autos[(size_t)ref].id);
    canvas->repaint();
    if (tool == Slip) return slipAct(p0, id);
    if (mods.isShiftDown() && o.part != Hit::Left && o.part != Hit::Right && o.part != Hit::Point && o.part != Hit::Mid) {
        auto copies = ct::pick(s.p(), selection); tk::ops::regroup(copies); int64_t lead = 0; selection.clear();
        for (auto& k : copies) { const bool isLead = k.uid == id; k.uid = tk::newUid(); if (isLead) lead = k.uid; selection.insert(k.uid); }
        Gest g = s.gesture("Clips klonen"); freshClick = true; return moveAct(p0, lead, g, copies, false);
    }
    if (o.part == Hit::Point) return pointAct(id, o.index, s.gesture("Automationspunkt"), {});
    if (o.part == Hit::Mid) return bendAct(id, o.index, p0);
    if (o.part == Hit::Curve && (tool == Draw || tool == Paint)) { freshClick = true; return addPoint(id, p0, mods); }
    if (o.part == Hit::Left || o.part == Hit::Right) return edgeAct(p0, id, o.part == Hit::Left, mods);
    if (o.part == Hit::FadeIn || o.part == Hit::FadeOut) return fadeAct(id, o.part == Hit::FadeIn);
    if (o.part == Hit::Gain) return gainAct(p0, id);
    auto move = moveAct(p0, id, s.gesture(selection.size() > 1 ? "Clips verschieben" : "Clip verschieben"), {}, false);
    if (single && picked) {   // Alt+click picks one clip out of its group
        const auto end = move.end; move.end = [this, end, id](juce::ModifierKeys m, bool moved) { if (end) end(m, moved); if (!moved) select({ id }); };
    }
    return move;
}

PlaylistView::Act PlaylistView::addPoint(int64_t id, juce::Point<float> p0, juce::ModifierKeys mods) {
    const auto ref = curveOf(id); const auto* k = ct::find(s.p(), id); const auto r = rectOf(*k); const auto [y0, y1] = autoY(r); const bool clipCurve = !ref.param.empty();
    tk::PAutoPoint q { std::max(0.0, roundTo(T(p0.x) - k->t + curveOff(ref), pointGrid(mods))), juce::jlimit(0.f, 1.f, (y1 - p0.y) / (y1 - y0)), 0, false, false }; if (clipCurve) q.t = std::min(q.t, k->d);
    int i = 0; if (const auto* pts = curvePoints(ref)) { while (i < (int)pts->size() && (*pts)[(size_t)i].t <= q.t) i++; if (i > 0) { q.hold = (*pts)[(size_t)i - 1].hold; q.smooth = (*pts)[(size_t)i - 1].smooth; } }
    return pointAct(id, i, s.gesture(clipCurve ? "Kurvenpunkt setzen" : "Automationspunkt setzen"), q);
}

/** move, and place/clone (added: clips that do not exist before the gesture) */
PlaylistView::Act PlaylistView::moveAct(juce::Point<float> p0, int64_t lead, Gest g, std::vector<PClip> added, bool keepUnmoved) {
    struct St { std::map<int64_t, ct::Pos> orig; std::vector<PClip> added; double dt = 0; int dTrack = 0; bool xf = false; ct::Ids ids; };
    auto st = std::make_shared<St>(); st->added = std::move(added); st->ids = selection;
    if (st->added.empty()) for (const auto& c : ct::pick(s.p(), selection)) st->orig[c.uid] = { c.t, c.track }; else for (const auto& c : st->added) st->orig[c.uid] = { c.t, c.track };
    const ct::Pos m0 = st->orig[lead]; const double t0 = T(p0.x); const bool locks = st->added.empty();
    auto apply = [g, st] { g->fromStart(Playlist, [st](Project& q) { for (const auto& c : st->added) ct::addClip(q, c); ct::moveClips(q, st->orig, st->dt, st->dTrack); if (st->xf) ct::crossfade(q, st->ids); }); };
    if (keepUnmoved) apply();
    Act a; a.scroll = true; canvas->setMouseCursor(juce::MouseCursor::DraggingHandCursor);
    a.move = [this, st, apply, m0, t0, p0, lead, locks](juce::Point<float> p, juce::ModifierKeys m) {
        double dt = std::abs(p.x - p0.x) < 4 && st->dt == 0 ? 0 : roundTo(m0.t + T(p.x) - t0, grid(m)) - m0.t; if (m.isShiftDown() && locks) dt = st->dt;
        int dTrack = std::clamp(trackAt(p.y), 0, ct::kMaxTracks - 1) - m0.track; double mt = 1e18; int lo = ct::kMaxTracks, hi = 0;
        for (auto& [u, o] : st->orig) { mt = std::min(mt, o.t); lo = std::min(lo, o.track); hi = std::max(hi, o.track); }
        st->dt = std::max(dt, -mt); st->dTrack = std::clamp(dTrack, -lo, ct::kMaxTracks - 1 - hi); st->xf = m.isCommandDown(); apply();
        curTrack = m0.track + st->dTrack;
        const auto* c = ct::find(s.p(), lead); if (!c) return;
        const bool overlapping = c->type == PClip::Audio && [&] { for (const auto& o : ct::overlapsOf(s.p())) if (o.a == lead || o.b == lead) return true; return false; }();
        s.hint(overlapping ? (st->xf ? juce::String("Crossfade beim Loslassen") : "Überlappung: Strg halten setzt einen Crossfade"_u) : nameOf(*c) + ": " + position(s.p(), c->t) + ", " + str(s.p().tracks[(size_t)c->track].name));
    };
    a.end = [st, apply, g, keepUnmoved](juce::ModifierKeys m, bool moved) mutable {
        if (moved && m.isCommandDown() != st->xf) { st->xf = m.isCommandDown(); apply(); }
        finish(g, keepUnmoved || st->dt != 0 || st->dTrack != 0 || st->xf);
    };
    a.cancel = [g]() mutable { finish(g, false); };
    return a;
}

PlaylistView::Act PlaylistView::edgeAct(juce::Point<float> p0, int64_t id, bool left, juce::ModifierKeys start) {
    const auto group = ct::pick(s.p(), selection.count(id) ? selection : ct::Ids { id }); const PClip c0 = *ct::find(s.p(), id);
    const bool stretch = c0.type == PClip::Audio && (stretchMode || start.isShiftDown());
    Gest g = s.gesture(stretch ? "Clip dehnen" : "Cliplänge ändern"_u); auto dtv = std::make_shared<double>(0);
    Act a; a.scroll = true; canvas->setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
    a.move = [this, g, group, c0, id, left, stretch, dtv](juce::Point<float> p, juce::ModifierKeys m) {
        const double q = grid(m), from = left ? c0.t : c0.t + c0.d, dt = roundTo(T(p.x), q) - from; *dtv = dt;
        g->fromStart(Playlist, [&](Project& x) {
            for (const auto& o : group) {
                auto* c = ct::find(x, o.uid); if (!c) continue; const double min = q > 0 && q <= o.d ? std::min(q, o.d) : std::min(6.0, o.d);
                if (stretch && c->type == PClip::Audio) ct::stretchEdge(o, *c, left, dt); else if (left) ct::resizeLeft(x, *c, o.t + dt, min); else ct::resizeRight(x, *c, o.t + o.d + dt, min);
            }
        });
        if (const auto* c = ct::find(s.p(), id)) s.hint(stretch ? "Tempo " + juce::String(c->rate * 100, 1) + " %, Länge "_u + lengthText(c->d) : "Länge "_u + lengthText(c->d));
    };
    a.end = [g, dtv](juce::ModifierKeys, bool) mutable { finish(g, *dtv != 0); }; a.cancel = [g]() mutable { finish(g, false); };
    juce::ignoreUnused(p0); return a;
}

PlaylistView::Act PlaylistView::fadeAct(int64_t id, bool in) {
    Gest g = s.gesture(in ? "Einblenden" : "Ausblenden"); Act a; a.scroll = true; canvas->setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
    a.move = [this, g, id, in](juce::Point<float> p, juce::ModifierKeys m) {
        const double q = m.isAltDown() ? 0 : std::min(grid(m), (double)tk::kStep);
        g->fromStart(Playlist, [&](Project& x) {
            auto* c = ct::find(x, id); if (!c) return; const double t = std::clamp(T(p.x), c->t, c->t + c->d), len = roundTo(in ? t - c->t : c->t + c->d - t, q);
            std::vector<int64_t> ids { id }; if (selection.size() > 1) ids = tk::remix::members(x, id);                     // a group fades together
            for (const auto u : ids) if (auto* k = ct::find(x, u); k && k->type == PClip::Audio) ct::setAudio(x, *k, in ? ct::AudioProp::FadeIn : ct::AudioProp::FadeOut, len);
        });
        if (const auto* c = ct::find(s.p(), id)) s.hint((in ? "Einblenden " : "Ausblenden ") + lengthText(in ? c->fadeIn : c->fadeOut));
    };
    a.end = [g](juce::ModifierKeys, bool moved) mutable { finish(g, moved); }; a.cancel = [g]() mutable { finish(g, false); }; return a;
}

PlaylistView::Act PlaylistView::gainAct(juce::Point<float> p0, int64_t id) {
    const auto* c = ct::find(s.p(), id); const auto r = rectOf(*c); const float bh = std::max(10.f, r.getHeight() - (r.getHeight() < 26 ? 0.f : (float)kHead)), g0 = c->gain, pos0 = std::sqrt(g0 / 4);
    std::map<int64_t, float> others; for (const auto& q : ct::pick(s.p(), selection)) if (q.type == PClip::Audio && q.uid != id) others[q.uid] = q.gain;
    Gest g = s.gesture("Clip-Pegel"); Act a; canvas->setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
    a.move = [this, g, id, bh, g0, pos0, others, p0](juce::Point<float> p, juce::ModifierKeys m) {
        const float pos = juce::jlimit(0.f, 1.f, pos0 + (p0.y - p.y) / bh * (m.isShiftDown() ? .2f : 1.f)); float v = 4 * pos * pos; if (std::abs(v - 1) < .05f && !m.isAltDown()) v = 1;
        g->fromStart(Playlist, [&](Project& x) { if (auto* q = ct::find(x, id)) q->gain = v; for (auto& [u, k] : others) if (auto* q = ct::find(x, u)) q->gain = juce::jlimit(0.f, 4.f, g0 > 0 ? k * v / g0 : v); });
        s.hint("Pegel " + (v <= 0 ? "-∞ dB"_u : juce::String(juce::Decibels::gainToDecibels(v), 1).replaceCharacter('.', ',') + " dB"));
    };
    a.end = [g](juce::ModifierKeys, bool moved) mutable { finish(g, moved); }; a.cancel = [g]() mutable { finish(g, false); }; return a;
}

/** drags an existing curve point, or a new one (added) */
PlaylistView::Act PlaylistView::pointAct(int64_t id, int i, Gest g, std::optional<tk::PAutoPoint> added) {
    const auto ref = curveOf(id); const auto* c = ct::find(s.p(), id); const tk::PAutoPoint from = added ? *added : (*curvePoints(ref))[(size_t)i];
    auto apply = [this, g, ref, i, added](const std::function<void(ct::Points&, double&)>& f) {
        g->fromStart(curveWhat(ref), [&](Project& x) { editCurve(x, ref, [&](ct::Points& p, double& len) { if (added) p.insert(p.begin() + i, *added); if (f) f(p, len); }); });
    };
    const bool clipCurve = !ref.param.empty(); juce::ignoreUnused(c);
    if (added) apply({});
    Act a; canvas->setMouseCursor(juce::MouseCursor::DraggingHandCursor); auto touched = std::make_shared<bool>(added.has_value());
    a.move = [this, apply, ref, id, i, from, touched, clipCurve, isNew = added.has_value()](juce::Point<float> p, juce::ModifierKeys m) {
        const auto* k = ct::find(s.p(), id); if (!k) return; const PClip clip = *k; const auto r = rectOf(clip); const auto [y0, y1] = autoY(r); const double off = curveOff(ref);
        apply([&, y0 = y0, y1 = y1](ct::Points& pts, double& len) {
            auto& q = pts[(size_t)i]; const double lo = i > 0 ? pts[(size_t)i - 1].t : clipCurve ? 0 : 0, hi = i + 1 < (int)pts.size() ? pts[(size_t)i + 1].t : clipCurve ? clip.d : 1e12;
            if (!m.isShiftDown() || isNew) q.t = std::clamp(roundTo(T(p.x) - clip.t + off, pointGrid(m)), lo, std::max(lo, hi));
            const float v = (y1 - p.y) / (y1 - y0); q.v = juce::jlimit(0.f, 1.f, m.isCommandDown() ? from.v + (v - from.v) * .2f : v); len = std::max(len, q.t);
        });
        *touched = true; if (const auto* pts = curvePoints(ref)) s.hint(curveName(ref) + ": " + valueText(ref, (*pts)[(size_t)i].v) + " bei " + position(s.p(), clip.t + (*pts)[(size_t)i].t - off));
    };
    a.end = [g, touched](juce::ModifierKeys, bool) mutable { finish(g, *touched); }; a.cancel = [g]() mutable { finish(g, false); }; return a;
}

/** bends the segment; a click without movement sets a point on the curve instead */
PlaylistView::Act PlaylistView::bendAct(int64_t id, int seg, juce::Point<float> from) {
    const auto ref = curveOf(id); Gest g = s.gesture("Kurve biegen"); Act a; canvas->setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
    a.move = [this, g, id, ref, seg](juce::Point<float> p, juce::ModifierKeys) {
        const auto* c = ct::find(s.p(), id); if (!c) return; const auto [y0, y1] = autoY(rectOf(*c)); const double v = juce::jlimit(0.f, 1.f, (y1 - p.y) / (y1 - y0));
        g->fromStart(curveWhat(ref), [&](Project& x) { editCurve(x, ref, [&](ct::Points& pts, double&) { pts[(size_t)seg].c = ct::curvatureFor(pts[(size_t)seg], pts[(size_t)seg + 1], v); }); });
        if (const auto* pts = curvePoints(ref)) s.hint("Krümmung "_u + juce::String(juce::roundToInt((*pts)[(size_t)seg].c * 100)) + " %");
    };
    a.end = [this, g, id, ref, seg, from](juce::ModifierKeys m, bool moved) mutable {
        if (moved) return finish(g, true);
        finish(g, false); if (tool != Draw && tool != Paint) return;
        const auto* c = ct::find(s.p(), id); const auto* pts = curvePoints(ref); if (!c || !pts) return; const double t = std::max(0.0, roundTo(curveOff(ref) + (from.x - rectOf(*c).getX()) / px, pointGrid(m)));
        if (t <= (*pts)[(size_t)seg].t || t >= (*pts)[(size_t)seg + 1].t) return;
        const tk::PAutoPoint q { t, (float)ct::curveValue(*pts, t), 0, false, (*pts)[(size_t)seg].smooth };
        curveCommand(ref, "Automationspunkt setzen", [&](ct::Points& l, double&) { l[(size_t)seg].c = 0; l.insert(l.begin() + seg + 1, q); }); freshClick = true;
    };
    a.cancel = [g]() mutable { finish(g, false); }; return a;
}

/** selects a stretch of time inside an audio clip for the remix menu */
PlaylistView::Act PlaylistView::rangeAct(juce::Point<float> p0, int64_t id) {
    range.reset(); over->repaint(); const double t0 = T(p0.x); Act a; a.scroll = true;
    a.move = [this, id, t0](juce::Point<float> p, juce::ModifierKeys m) {
        const auto* c = ct::find(s.p(), id); if (!c) return; const double g = grid(m);
        const double x = std::clamp(roundTo(t0, g), c->t, c->t + c->d), y = std::clamp(roundTo(T(p.x), g), c->t, c->t + c->d);
        if (x == y) range.reset(); else range = Range { id, std::min(x, y), std::max(x, y) };
        over->repaint(); if (range) s.hint("Bereich "_u + position(s.p(), range->from) + " bis " + position(s.p(), range->to) + ", " + lengthText(range->to - range->from) + ". Rechtsklick: Remix");
    };
    return a;
}

PlaylistView::Act PlaylistView::slipAct(juce::Point<float> p0, int64_t id) {
    const double off0 = ct::find(s.p(), id)->off; Gest g = s.gesture("Clip-Inhalt verschieben"); Act a; canvas->setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
    a.move = [this, g, id, off0, p0](juce::Point<float> p, juce::ModifierKeys m) {
        const double dt = roundTo(T(p.x) - T(p0.x), std::min(grid(m), (double)tk::kStep));
        g->fromStart(Playlist, [&](Project& x) { if (auto* c = ct::find(x, id)) ct::slip(x, *c, dt, off0); });
        if (const auto* c = ct::find(s.p(), id)) s.hint("Versatz " + lengthText(c->off));
    };
    a.end = [this, g, id, off0](juce::ModifierKeys, bool) mutable { const auto* c = ct::find(s.p(), id); finish(g, c && c->off != off0); }; a.cancel = [g]() mutable { finish(g, false); }; return a;
}

PlaylistView::Act PlaylistView::paintAct(const Hit& o, juce::ModifierKeys mods) {
    const PClip proto = sourceClip(s.p(), 0, 0); if (proto.d <= 0) return {}; const double len = proto.d, t0 = floorTo(o.t, grid(mods)); selection.clear();
    Gest g = s.gesture("Clips malen"); auto lastT = std::make_shared<double>(o.t);
    auto put = [this, g, proto, len, t0](double t, int track) {
        if (track < 0 || track >= (int)s.p().tracks.size()) return; const double a = t0 + std::floor((t - t0) / len) * len;
        if (a < 0 || ct::overlaps(s.p(), track, a, len)) return;
        g->add(Playlist, [&](Project& x) { PClip c = proto; c.uid = tk::newUid(); c.t = a; c.track = track; ct::addClip(x, c); });
    };
    put(o.t, o.track); freshClick = true;
    Act a; a.scroll = true;
    a.move = [this, put, lastT, len](juce::Point<float> p, juce::ModifierKeys) { const double t = std::max(0.0, T(p.x)); const int i = trackAt(p.y); for (double k = std::min(*lastT, t); k < std::max(*lastT, t); k += len / 2) put(k, i); put(t, i); *lastT = t; };
    a.end = [g](juce::ModifierKeys, bool) mutable { finish(g, true); }; a.cancel = [g]() mutable { finish(g, false); }; return a;
}

PlaylistView::Act PlaylistView::eraseAct(const Hit& o) {
    Gest g = s.gesture("Clips löschen"_u);
    auto kill = [this, g](const Hit& h) {
        if (h.zone != Hit::Grid || !h.clip) return; ct::Ids ids { h.clip }; if (!juce::ModifierKeys::currentModifiers.isAltDown() && !lastMods.isAltDown()) for (const auto k : tk::remix::members(s.p(), h.clip)) ids.insert(k);
        for (const auto k : ids) selection.erase(k); g->add(Playlist, [&](Project& x) { ct::removeClips(x, ids); });
    };
    kill(o); Act a; a.move = [this, kill](juce::Point<float> p, juce::ModifierKeys) { kill(hit(p)); };
    a.end = [g](juce::ModifierKeys, bool) mutable { finish(g, true); }; a.cancel = [g]() mutable { finish(g, false); }; return a;
}

PlaylistView::Act PlaylistView::muteAct(const Hit& o) {
    const bool v = !ct::find(s.p(), o.clip)->mute; Gest g = s.gesture(v ? "Clips stummschalten" : "Stummschaltung aufheben");
    auto f = [this, g, v](const Hit& h) { const auto* c = h.clip ? ct::find(s.p(), h.clip) : nullptr; if (c && c->mute != v) g->add(Playlist, [&](Project& x) { ct::find(x, h.clip)->mute = v; }); };
    f(o); Act a; a.move = [this, f](juce::Point<float> p, juce::ModifierKeys) { f(hit(p)); };
    a.end = [g](juce::ModifierKeys, bool) mutable { finish(g, true); }; a.cancel = [g]() mutable { finish(g, false); }; return a;
}

PlaylistView::Act PlaylistView::marqueeAct(juce::Point<float> p0, bool add, bool zoom) {
    const ct::Ids base = add ? selection : ct::Ids(); const double t0 = T(p0.x), v0 = p0.y + vy; if (!zoom) { selection = base; canvas->repaint(); }
    Act a; a.scroll = !zoom;
    a.move = [this, base, t0, v0, zoom](juce::Point<float> p, juce::ModifierKeys) {
        const float ax = X(t0), ay = (float)(v0 - vy), by = std::max((float)kTop, p.y);
        marquee = juce::Rectangle<float>::leftTopRightBottom(std::min(ax, p.x), std::min(ay, by), std::max(ax, p.x), std::max(ay, by));
        if (zoom) return;
        const double from = std::min(t0, T(p.x)), to = std::max(t0, T(p.x)); auto sel = base;
        for (const auto& c : s.p().clips) { const auto r = rectOf(c); if (c.t < to && c.t + c.d > from && r.getY() < marquee->getBottom() && r.getBottom() > marquee->getY()) { if (c.group.empty()) sel.insert(c.uid); else for (const auto k : tk::remix::members(s.p(), c.uid)) sel.insert(k); } }
        if (sel != selection) { selection = std::move(sel); canvas->repaint(); }
        s.hint(juce::String((int)selection.size()) + " Clips ausgewählt"_u);
    };
    a.end = [this, p0, zoom](juce::ModifierKeys m, bool) {
        if (!zoom) return;
        if (marquee && marquee->getWidth() > 6) { const double from = T(marquee->getX()), to = T(marquee->getRight()); px = juce::jlimit(.004, 6.0, (canvas->getWidth() - headW) / (to - from)); vx = from; clampView(); }
        else zoomAt(m.isAltDown() ? 1 / 1.6 : 1.6, p0.x);
    };
    return a;
}

PlaylistView::Act PlaylistView::sliceAct(const Hit& o, juce::ModifierKeys mods) {
    const int n = (int)rows.size() - 2, first = std::clamp(o.track, 0, n); cutLine = Cut { roundTo(o.t, grid(mods)), first, first }; over->repaint();
    Act a;
    a.move = [this, n](juce::Point<float> p, juce::ModifierKeys m) { if (!cutLine) return; cutLine->t = roundTo(std::max(0.0, T(p.x)), grid(m)); cutLine->b = std::clamp(trackAt(p.y), 0, n); s.hint("Schneiden bei " + position(s.p(), cutLine->t)); };
    a.end = [this](juce::ModifierKeys, bool) {
        if (!cutLine) return; const Cut l = *cutLine; const int lo = std::min(l.a, l.b), hi = std::max(l.a, l.b);
        ct::Ids ids; for (const auto& c : s.p().clips) if (c.track >= lo && c.track <= hi && c.t < l.t && c.t + c.d > l.t) ids.insert(c.uid);
        if (!ids.empty()) change("Clips schneiden", Playlist, [&](Project& x) { ct::splitAt(x, ids, l.t); });
    };
    return a;
}

PlaylistView::Act PlaylistView::panAct(juce::Point<float> p0) {
    const double x = vx, y = vy; canvas->setMouseCursor(juce::MouseCursor::DraggingHandCursor);
    Act a; a.move = [this, x, y, p0](juce::Point<float> p, juce::ModifierKeys) { vx = x - (p.x - p0.x) / px; vy = y - (p.y - p0.y); clampView(); canvas->repaint(); updateHead(s.tick()); }; return a;
}

PlaylistView::Act PlaylistView::loopAct(const Hit& o, juce::Point<float> p0) {
    const double a0 = s.p().loopA, b0 = s.p().loopB, t0 = T(p0.x); const bool on0 = s.p().loopOn, near = o.zone == Hit::Loop && b0 > a0; const float xa = X(a0), xb = X(b0);
    const int mode = near && std::abs(p0.x - xa) < 7 ? 1 : near && std::abs(p0.x - xb) < 7 ? 2 : near && p0.x > xa && p0.x < xb ? 3 : 0;
    Gest g = s.gesture("Loop-Bereich"); Act a; a.scroll = true;
    a.move = [this, g, a0, b0, t0, mode](juce::Point<float> p, juce::ModifierKeys m) {
        const double q = std::max(1.0, grid(m)), t = std::max(0.0, roundTo(T(p.x), q)); double from = a0, to = b0;
        if (mode == 1) from = std::min(t, b0 - q); else if (mode == 2) to = std::max(t, a0 + q); else if (mode == 3) { const double d = std::max(-a0, roundTo(a0 + T(p.x) - t0, q) - a0); from += d; to += d; }
        else { const double s0 = floorTo(t0, q); from = std::max(0.0, std::min(s0, floorTo(T(p.x), q))); to = std::max(s0 + q, std::ceil(T(p.x) / q) * q); }
        g->fromStart(Playlist, [&](Project& x) { x.loopA = std::max(0.0, from); x.loopB = to; x.loopOn = true; });
        s.hint("Loop " + position(s.p(), s.p().loopA) + " bis " + position(s.p(), s.p().loopB));
    };
    a.end = [this, g, mode, on0, a0, b0](juce::ModifierKeys, bool moved) mutable {
        if (!moved) { if (mode != 0 && b0 > a0) g->fromStart(Playlist, [on0](Project& x) { x.loopOn = !on0; }); else { s.hint("Ziehen legt den Loop-Bereich fest"); finish(g, false); return; } }
        finish(g, true); if (s.p().loopOn && !on0) s.setSong(true); syncLoop();
    };
    a.cancel = [g]() mutable { finish(g, false); }; return a;
}

PlaylistView::Act PlaylistView::headAct(const Hit& o, juce::Point<float> p0) {
    curTrack = o.track; canvas->repaint(); const int from = o.track; Act a;
    if (o.part == Hit::Size) {
        Gest g = s.gesture("Spurhöhe"_u); const float h0 = s.p().tracks[(size_t)from].height; canvas->setMouseCursor(juce::MouseCursor::UpDownResizeCursor); tall.erase(from);
        a.move = [this, g, h0, from, p0](juce::Point<float> p, juce::ModifierKeys) { const float h = juce::jlimit(.45f, 8.f, h0 + (p.y - p0.y) / kRow / zy); g->fromStart(Playlist, [&](Project& x) { x.tracks[(size_t)from].height = h; }); };
        a.end = [g](juce::ModifierKeys, bool moved) mutable { finish(g, moved); }; a.cancel = [g]() mutable { finish(g, false); }; return a;
    }
    if (o.part == Hit::Led) {
        Gest g = s.gesture("Spur stummschalten"); const bool v = !s.p().tracks[(size_t)from].mute;
        auto f = [this, g, v](int i) { if (i >= 0 && i < (int)s.p().tracks.size() && s.p().tracks[(size_t)i].mute != v) g->add(Playlist, [&](Project& x) { x.tracks[(size_t)i].mute = v; }); };
        f(from); a.move = [this, f](juce::Point<float> p, juce::ModifierKeys) { f(trackAt(p.y)); };
        a.end = [g](juce::ModifierKeys, bool) mutable { finish(g, true); }; a.cancel = [g]() mutable { finish(g, false); }; return a;
    }
    auto to = std::make_shared<int>(from);
    a.scroll = true;
    a.move = [this, to, from, p0](juce::Point<float> p, juce::ModifierKeys) {
        if (std::abs(p.y - p0.y) < 8 && *to == from) return; canvas->setMouseCursor(juce::MouseCursor::DraggingHandCursor); *to = std::clamp(trackAt(p.y), 0, (int)s.p().tracks.size() - 1);
        marquee = juce::Rectangle<float>((float)headW, Y(*to > from ? *to + 1 : *to) - 1, (float)canvas->getWidth() - headW, 2);
        s.hint(*to == from ? str(s.p().tracks[(size_t)from].name) : str(s.p().tracks[(size_t)from].name) + " an Position " + juce::String(*to + 1) + " verschieben");
    };
    a.end = [this, to, from](juce::ModifierKeys, bool) { if (*to == from) return; change("Spur verschieben", Playlist, [&](Project& x) { ct::moveTrack(x, from, *to); }); curTrack = *to; tall.clear(); layout(); };
    return a;
}

std::optional<PlaylistView::Act> PlaylistView::rightDown(juce::Point<float> p, juce::ModifierKeys mods) {
    const auto o = hit(p); const PClip* c = o.clip ? ct::find(s.p(), o.clip) : nullptr; const bool force = mods.isCtrlDown() || mods.isAltDown() || mods.isCommandDown();
    if (o.zone == Hit::Head) { if (o.part == Hit::Led) soloTrack(o.track); else { curTrack = o.track; canvas->repaint(); trackMenu(o.track).show(); } return {}; }
    if (o.zone == Hit::Loop || o.zone == Hit::Ruler || o.zone == Hit::Corner) { if (o.marker >= 0) markerMenu(o.marker).show(); else rulerMenu(o.zone == Hit::Corner ? (s.ui.song ? s.tick() : 0) : roundTo(o.t, grid(mods))).show(); return {}; }
    if (o.zone != Hit::Grid) return {};
    if (tool == Zoom) { zoomAt(1 / 1.6, p.x); return {}; }
    if (c && o.part == Hit::Point && !force) {
        const auto ref = curveOf(o.clip); const int i = o.index; const auto* pts = curvePoints(ref);
        if (pts && (pts->size() > 1 || !ref.param.empty())) curveCommand(ref, "Automationspunkt löschen"_u, [i](ct::Points& l, double&) { l.erase(l.begin() + i); }); hot = {}; return {};
    }
    if (c && o.part == Hit::Chooser) { chooserMenu(o.clip).show(); return {}; }
    if (c && (o.part == Hit::Point || o.part == Hit::Mid)) { pointMenu(o.clip, o.index).show(); return {}; }
    if (c && (tool == Draw || tool == Paint || tool == Delete) && !force) return eraseAct(o);
    if (c) clipMenu(o.clip, o.t).show(); else gridMenu(o.track, o.t).show();
    return {};
}

void PlaylistView::doubleClick(const juce::MouseEvent& e) {
    if (e.mods.isPopupMenu() || prevFresh || freshClick) return;
    const auto o = hit(e.position);
    if (o.zone == Hit::Head && o.part == Hit::Name) { stopAct(e.mods, false); renameTrack(o.track); return; }
    if (o.zone != Hit::Grid || !o.clip || (tool != Draw && tool != Paint && tool != Select)) return;
    stopAct(e.mods, false);
    if (o.part == Hit::Point) return pointValue(o.clip, o.index);
    if (o.part == Hit::Chooser || o.part == Hit::Check) return;
    if (const auto ref = curveOf(o.clip); !ref.param.empty() && !curvePoints(ref) && e.position.y > rectOf(*ct::find(s.p(), o.clip)).getY() + kHead && o.part != Hit::FadeIn && o.part != Hit::FadeOut) {   // the first point of an empty curve
        act = addPoint(o.clip, e.position, e.mods); actFrom = e.position; freshClick = true; return;
    }
    if (o.part == Hit::Gain) return change("Clip-Pegel", Playlist, [id = o.clip](Project& x) { if (auto* c = ct::find(x, id)) c->gain = 1; });
    if (o.part == Hit::FadeIn || o.part == Hit::FadeOut) return change("Blende entfernen", Playlist, [id = o.clip, in = o.part == Hit::FadeIn](Project& x) { if (auto* c = ct::find(x, id)) (in ? c->fadeIn : c->fadeOut) = 0; });
    if (o.part == Hit::Curve || o.part == Hit::Mid) return;
    openClip(o.clip);
}

void PlaylistView::hover(const juce::MouseEvent& e) {
    if (act) return;
    const auto o = hit(e.position); const Hit old = hot; hot = o.zone == Hit::Grid ? o : Hit(); std::optional<Ghost> g; auto cur = juce::MouseCursor::NormalCursor; juce::String tip;
    if (o.zone == Hit::Grid) {
        const PClip* c = o.clip ? ct::find(s.p(), o.clip) : nullptr;
        if (c) switch (o.part) {
            case Hit::Left: cur = juce::MouseCursor::LeftRightResizeCursor; tip = "Linker Rand: Ziehen kürzt, der Inhalt bleibt stehen"_u; break;
            case Hit::Right: cur = juce::MouseCursor::LeftRightResizeCursor; tip = c->type == PClip::Audio ? "Rechter Rand: Ziehen ändert die Länge, mit Umschalt dehnen"_u : "Rechter Rand: Ziehen ändert die Länge"_u; break;
            case Hit::MenuBtn: cur = juce::MouseCursor::PointingHandCursor; tip = "Clip-Menü"_u; break;
            case Hit::Point: cur = juce::MouseCursor::DraggingHandCursor; if (const auto ref = curveOf(c->uid); const auto* pts = curvePoints(ref)) tip = curveName(ref) + ": " + valueText(ref, (*pts)[(size_t)o.index].v) + ". Ziehen, Doppelklick = Wert, Rechtsklick = löschen"_u; break;
            case Hit::Check: cur = juce::MouseCursor::PointingHandCursor; tip = "Das Taktraster ist unsicher: kurz anhören und bestätigen"_u; break;
            case Hit::Chooser: cur = juce::MouseCursor::PointingHandCursor; tip = "Kurve im Clip wählen: Lautstärke, Tonhöhe, Tempo, EQ, Filter"_u; break;
            case Hit::Mid: cur = juce::MouseCursor::UpDownResizeCursor; tip = "Linie ziehen biegt die Kurve, Klick setzt einen Punkt, Rechtsklick = Kurvenform"_u; break;
            case Hit::Curve: cur = juce::MouseCursor::CrosshairCursor; tip = "Klick setzt einen Punkt, die Titelzeile verschiebt den Clip"_u; break;
            case Hit::FadeIn: cur = juce::MouseCursor::LeftRightResizeCursor; tip = "Einblenden ziehen, Doppelklick = aus"_u; break;
            case Hit::FadeOut: cur = juce::MouseCursor::LeftRightResizeCursor; tip = "Ausblenden ziehen, Doppelklick = aus"_u; break;
            case Hit::Gain: cur = juce::MouseCursor::UpDownResizeCursor; tip = "Pegellinie ziehen (Umschalt = fein), Doppelklick = 0 dB"_u; break;
            case Hit::Fade: cur = juce::MouseCursor::PointingHandCursor; tip = "Crossfade: blendet den ersten Clip aus und den zweiten ein"_u; break;
            default: cur = juce::MouseCursor::DraggingHandCursor; tip = nameOf(*c) + ", " + position(s.p(), c->t) + ", " + lengthText(c->d); break;
        } else { tip = position(s.p(), floorTo(o.t, grid(e.mods))); if (tool == Select) cur = juce::MouseCursor::CrosshairCursor; }
        if (tool == Slip) cur = juce::MouseCursor::LeftRightResizeCursor; else if (tool == Slice) cur = juce::MouseCursor::CrosshairCursor; else if (tool == Delete || tool == Mute || tool == Play || tool == Zoom) cur = juce::MouseCursor::PointingHandCursor;
        if (!c && o.track >= 0 && (tool == Draw || tool == Paint) && !e.mods.isCommandDown()) { const auto n = sourceClip(s.p(), o.track, floorTo(o.t, grid(e.mods))); if (n.d > 0) g = Ghost { o.track, n.t, n.d, colourOf(n), {} }; }
    } else if (o.zone == Hit::Head) { cur = o.part == Hit::Size ? juce::MouseCursor::UpDownResizeCursor : o.part == Hit::Led ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor; tip = o.part == Hit::Led ? "Klick: stumm, Rechtsklick: solo" : "Doppelklick: umbenennen, Rechtsklick: Spurmenü, ziehen: verschieben"_u; }
    else if (o.zone == Hit::Loop) { cur = std::abs(e.position.x - X(s.p().loopA)) < 7 || std::abs(e.position.x - X(s.p().loopB)) < 7 ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::PointingHandCursor; tip = "Loop: ziehen legt den Bereich fest, Klick schaltet ihn um"; }
    else if (o.zone == Hit::Ruler) { cur = juce::MouseCursor::PointingHandCursor; tip = o.marker >= 0 ? "Marker " + str(s.p().markers[(size_t)o.marker].name) + ": ziehen, Rechtsklick für Menü"_u : "Songposition setzen, Rechtsklick für Marker"_u; }
    canvas->setMouseCursor(cur); if (tip.isNotEmpty()) s.hint(tip);
    // narrow repaints only: the ghost and the two clips whose handles changed
    auto ghostRect = [&](const std::optional<Ghost>& q) { return q ? juce::Rectangle<float>(X(q->t), Y(q->track), (float)(q->d * px), (float)rowH(q->track)).getSmallestIntegerContainer().expanded(2) : juce::Rectangle<int>(); };
    const auto a = ghostRect(ghost), b = ghostRect(g); ghost = g; if (a != b) { over->repaint(a); over->repaint(b); }
    if (old.clip != hot.clip || old.index != hot.index || old.part != hot.part) for (const auto u : { old.clip, hot.clip }) if (const auto* c = u ? ct::find(s.p(), u) : nullptr) canvas->repaint(rectOf(*c).getSmallestIntegerContainer().expanded(8));
}

void PlaylistView::wheel(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) {
    const float dy = (w.isReversed ? -1.f : 1.f) * w.deltaY, dx = (w.isReversed ? -1.f : 1.f) * w.deltaX;
    if (e.mods.isCommandDown()) zoomAt(std::exp(dy * .7), e.position.x);
    else if (e.mods.isAltDown()) { const double v = e.position.y - kTop + vy; const float z = zy; zy = juce::jlimit(.5f, 5.f, zy * std::exp(dy * .6f)); layout(); vy = v * zy / z - (e.position.y - kTop); }
    else if (e.mods.isShiftDown() || e.position.y < kTop) vx -= (dy != 0 ? w.deltaY : w.deltaX) * 240 / px;
    else { vy -= w.deltaY * 240; vx -= w.deltaX * 240 / px; juce::ignoreUnused(dx); }
    clampView(); canvas->repaint(); updateHead(s.tick()); if (act && act->moved) act->move(e.position, e.mods); else hover(e);
}
} // namespace ui
