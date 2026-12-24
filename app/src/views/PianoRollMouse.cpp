#include "PianoRollImpl.h"

namespace ui {
using tk::PNote;
using Ids = std::unordered_set<int64_t>;

PianoRoll::Zone PianoRoll::zone(juce::Point<float> p) const {
    const float gb = gridBottom();
    if (p.y < kRuler) return p.x < (float)kw ? Zone::Corner : Zone::Ruler;
    if (p.y >= gb && p.y < gb + kSplit) return Zone::Split;
    if (p.y >= gb + kSplit) return p.x < (float)kw ? Zone::LaneHead : Zone::Lane;
    return p.x < (float)kw ? Zone::Keys : p.x >= (float)rightEdge() ? Zone::VScroll : Zone::Grid;
}
PianoRoll::Pt PianoRoll::point(const juce::MouseEvent& e) const {
    const auto p = e.position; return { p.x, p.y, tAt(p.x), kAt(p.y), e.mods.isAltDown(), e.mods.isShiftDown(), e.mods.isCommandDown() };
}
const PNote* PianoRoll::hit(float x, float y) const {
    if (x < (float)kw || x >= (float)rightEdge() || y < kRuler || y > gridBottom()) return nullptr;
    const int k = kAt(y); const auto& l = notes();
    for (bool pass : { true, false }) for (int i = (int)l.size() - 1; i >= 0; i--) { const PNote& n = l[(size_t)i]; if ((int)std::lround(n.key) != k || (v.sel.count(n.uid) > 0) != pass) continue; const float a = X(n.t), b = std::max(a + 5, X(n.t + n.d)); if (x >= a && x < b) return &n; }
    return nullptr;
}
bool PianoRoll::onEdge(const PNote& n, float x) const { const float a = X(n.t), w = std::max(5.f, (float)(n.d * v.zx)); return x > a + w - std::min(9.f, w * .4f); }
double PianoRoll::snapped(double t, bool alt) const { const double sn = alt ? 0 : snapTicks(); return std::max(0.0, sn > 0 ? std::round(t / sn) * sn : std::round(t)); }
std::vector<PNote> PianoRoll::make(double t, int k, double d) const {
    k = lockKey(k); std::vector<int> keys { k };
    if (const auto* c = v.chord.empty() ? nullptr : theory::chord(v.chord)) { keys.clear(); for (int i : theory::invertIv(c->iv, v.inv % (int)c->iv.size())) if (k + i <= 127) keys.push_back(k + i); }
    std::vector<PNote> out; for (int q : keys) { PNote n {}; n.t = std::max(0.0, std::round(t)); n.d = std::max(1.0, std::round(d)); n.key = (float)q; n.vel = v.vel; n.pan = v.pan; n.slide = v.slide; n.uid = tk::newUid(); out.push_back(n); }
    return out;
}
static std::vector<int> keysOf(const std::vector<PNote>& l) { std::vector<int> k; for (auto& n : l) k.push_back((int)std::lround(n.key)); return k; }
/** calls fn along the way from a to b, so that fast drags leave no holes */
static void walk(float ax, float ay, float bx, float by, float step, const std::function<void(float, float)>& fn) {
    const int c = std::max(1, (int)std::ceil(std::hypot(bx - ax, by - ay) / step)); for (int i = 1; i <= c; i++) fn(ax + (bx - ax) * (float)i / (float)c, ay + (by - ay) * (float)i / (float)c);
}

/* ---------- moving and resizing ---------- */
std::unique_ptr<PianoRoll::Op> PianoRoll::opMove(const Pt& p, const Ids& ids, int64_t grab, std::unique_ptr<Session::Gesture> g, bool fresh, std::vector<PNote> clones) {
    struct St { std::map<int64_t, std::pair<double, int>> base; double minT = 1e18; int lo = 127, hi = 0; double pt = 0; int pk = 0; float vel = .8f; std::vector<PNote> clones; bool added = false; };
    auto st = std::make_shared<St>(); st->clones = std::move(clones); const bool clone = !st->clones.empty();
    for (auto& n : clone ? st->clones : notes()) if (ids.count(n.uid)) { const int k = (int)std::lround(n.key); st->base[n.uid] = { n.t, k }; st->minT = std::min(st->minT, n.t); st->lo = std::min(st->lo, k); st->hi = std::max(st->hi, k); if (n.uid == grab) st->vel = n.vel; }
    if (!st->base.count(grab)) return nullptr;
    auto together = [st, grab](int dk, const PianoRoll& r) { std::vector<int> k; const double t = st->base[grab].first; if (st->base.size() == 1) return std::vector<int> { r.lockKey(st->base[grab].second + dk) }; for (auto& [id, b] : st->base) if (b.first == t) k.push_back(dk ? r.lockKey(b.second + dk) : b.second); return k; };
    play(together(0, *this), st->vel);
    auto o = std::make_unique<Op>(); o->g = std::move(g); o->cursor = juce::MouseCursor::DraggingHandCursor; o->scrolls = true;
    const double t0 = p.t; const int k0 = p.k; const auto pid = patternId(), cid = channelId(); Op* self = o.get();
    o->move = [this, st, grab, ids, t0, k0, pid, cid, self, together](const Pt& q) {
        const double sn = q.alt ? 0 : snapTicks(), dt = std::max(-st->minT, sn > 0 ? std::round((q.t - t0) / sn) * sn : std::round(q.t - t0)); const int dk = juce::jlimit(-st->lo, 127 - st->hi, q.k - k0);
        if (dt == st->pt && dk == st->pk) return; const bool pitch = dk != st->pk; st->pt = dt; st->pk = dk;
        if (!st->clones.empty() && !st->added) { st->added = true; if (!v.sel.empty()) v.sel = ids; }
        edit(*self->g, pid, cid, [this, st, dt, dk](std::vector<PNote>& l) { if (!st->clones.empty() && std::none_of(l.begin(), l.end(), [&](const PNote& n) { return st->base.count(n.uid) > 0; })) l.insert(l.end(), st->clones.begin(), st->clones.end()); for (auto& n : l) { const auto b = st->base.find(n.uid); if (b == st->base.end()) continue; n.t = b->second.first + dt; n.key = (float)(dk ? lockKey(b->second.second + dk) : b->second.second); if (dt != 0 || dk != 0) n.step = false; } });
        if (pitch) play(together(dk, *this), st->vel);
        if (const auto* n = note(grab)) s.hint(describe(*n) + (st->base.size() > 1 ? " · "_u + juce::String((int)st->base.size()) + " Noten" : juce::String()));
    };
    // back where it started: nothing to undo
    o->end = [this, st, fresh, clone, self](bool) {
        stopAudition(); if (st->pt != 0 || st->pk != 0 || (fresh && !clone) || !self->g) return;
        if (st->added && !v.sel.empty()) { v.sel.clear(); for (auto& c : st->clones) v.sel.insert(c.uid); }
        self->g->cancel(); if (st->added) v.sel.clear();
    };
    o->abort = [this] { stopAudition(); };
    return o;
}
std::unique_ptr<PianoRoll::Op> PianoRoll::opSize(const Pt& p, const Ids& ids, int64_t grab, std::unique_ptr<Session::Gesture> g, bool fresh) {   // fresh: the gesture also added the note, so never cancel it
    auto base = std::make_shared<std::map<int64_t, double>>(); double a = 0; for (auto& n : notes()) if (ids.count(n.uid)) { (*base)[n.uid] = n.d; if (n.uid == grab) a = n.t; }
    if (!base->count(grab)) return nullptr;
    auto o = std::make_unique<Op>(); o->g = std::move(g); o->cursor = juce::MouseCursor::LeftRightResizeCursor; o->scrolls = true;
    const double t0 = p.t, d0 = (*base)[grab]; const auto pid = patternId(), cid = channelId(); Op* self = o.get(); auto last = std::make_shared<std::optional<double>>();
    o->move = [this, base, a, t0, d0, pid, cid, self, last](const Pt& q) {
        const double sn = q.alt ? 0 : snapTicks(), e = a + d0 + q.t - t0; double d = sn > 0 ? std::round(e / sn) * sn - a : std::round(e - a); if (sn > 0) while (d <= 0) d += sn; d = std::max(1.0, d);
        if (std::abs(q.t - t0) * v.zx < 2 && !*last) return;
        const double dd = d - d0; if (*last ? **last == dd : dd == 0) return; *last = dd;
        edit(*self->g, pid, cid, [base, sn, dd](std::vector<PNote>& l) { for (auto& n : l) { const auto b = base->find(n.uid); if (b == base->end()) continue; n.d = std::max(sn > 0 && b->second > sn ? std::min(sn, b->second) : 1.0, b->second + dd); if (dd != 0) n.step = false; } });
        v.len = d; s.hint("Länge "_u + str(nt::fmtLen(d)));
    };
    o->end = [this, self, last, fresh](bool) { stopAudition(); if (!fresh && *last && **last == 0 && self->g) self->g->cancel(); }; o->abort = [this] { stopAudition(); };
    return o;
}
std::unique_ptr<PianoRoll::Op> PianoRoll::opAdd(const Pt& p, bool resize) {
    auto g = gesture(v.chord.empty() ? "Note setzen" : "Akkord setzen");
    const double sn = p.alt ? 0 : snapTicks(), t = sn > 0 ? std::floor(p.t / sn + .001) * sn : std::floor(p.t);
    const auto ns = make(t, p.k, v.len); if (ns.empty()) return nullptr;
    v.sel.clear(); lastAdded = ns[0].uid; lastAddedAt = juce::Time::getMillisecondCounter();
    g->add(Notes, inList(patternId(), channelId(), [&](std::vector<PNote>& l) { l.insert(l.end(), ns.begin(), ns.end()); }));
    s.hint(describe(ns[0])); Ids ids; for (auto& n : ns) ids.insert(n.uid);
    Pt q = p; if (resize) { blip(keysOf(ns)); q.t = ns[0].t + ns[0].d; return opSize(q, ids, ns[0].uid, std::move(g), true); }
    return opMove(p, ids, ns[0].uid, std::move(g), true);
}

/* ---------- brush, eraser, mute, slice ---------- */
std::unique_ptr<PianoRoll::Op> PianoRoll::opPaint(const Pt& p) {
    auto o = std::make_unique<Op>(); o->g = gesture("Noten malen"); o->cursor = juce::MouseCursor::CrosshairCursor; o->scrolls = true;
    const double len = std::max(1.0, v.len), sn = p.alt ? 0 : snapTicks(), t0 = sn > 0 ? std::floor(p.t / sn) * sn : std::floor(p.t); v.sel.clear();
    const auto pid = patternId(), cid = channelId(); Op* self = o.get(); auto prev = std::make_shared<Pt>(p);
    auto at = [this, len, t0, pid, cid, self](float x, float y) {
        const double t = t0 + std::floor((tAt(x) - t0) / len) * len; if (t < 0) return; auto add = make(t, kAt(y), len);
        std::erase_if(add, [&](const PNote& q) { for (auto& n : notes()) if (n.key == q.key && n.t < q.t + q.d && n.t + n.d > q.t) return true; return false; });
        if (add.empty()) return;
        edit(*self->g, pid, cid, [&](std::vector<PNote>& l) { l.insert(l.end(), add.begin(), add.end()); });
        blip(keysOf(add)); s.hint(describe(add[0]));
    };
    at(p.x, p.y); o->move = [at, prev](const Pt& q) { walk(prev->x, prev->y, q.x, q.y, 5, at); *prev = q; };
    return o;
}
std::unique_ptr<PianoRoll::Op> PianoRoll::opErase(const Pt& p) {
    auto o = std::make_unique<Op>(); o->g = gesture("Noten löschen"_u); o->scrolls = true;
    const auto pid = patternId(), cid = channelId(); Op* self = o.get(); auto prev = std::make_shared<Pt>(p);
    auto at = [this, pid, cid, self](float x, float y) {
        const auto* n = hit(x, y); if (!n) return; const auto id = n->uid; v.sel.erase(id);
        edit(*self->g, pid, cid, [id](std::vector<PNote>& l) { std::erase_if(l, [id](const PNote& m) { return m.uid == id; }); });
    };
    at(p.x, p.y); o->move = [at, prev](const Pt& q) { walk(prev->x, prev->y, q.x, q.y, 4, at); *prev = q; };
    return o;
}
std::unique_ptr<PianoRoll::Op> PianoRoll::opMute(const Pt& p) {
    auto o = std::make_unique<Op>(); o->g = gesture("Noten stummschalten");
    const auto* first = hit(p.x, p.y); const bool on = first ? !first->mute : true;
    const auto pid = patternId(), cid = channelId(); Op* self = o.get(); auto prev = std::make_shared<Pt>(p); auto done = std::make_shared<Ids>();
    auto at = [this, on, pid, cid, self, done](float x, float y) {
        const auto* n = hit(x, y); if (!n || done->count(n->uid)) return;
        const Ids ids = v.sel.count(n->uid) ? v.sel : Ids { n->uid }; done->insert(ids.begin(), ids.end());
        edit(*self->g, pid, cid, [&](std::vector<PNote>& l) { for (auto& m : l) if (ids.count(m.uid)) m.mute = on; });
    };
    at(p.x, p.y); o->move = [at, prev](const Pt& q) { walk(prev->x, prev->y, q.x, q.y, 4, at); *prev = q; };
    return o;
}
std::unique_ptr<PianoRoll::Op> PianoRoll::opSlice(const Pt& p) {
    auto o = std::make_unique<Op>(); o->cursor = juce::MouseCursor::CrosshairCursor; o->scrolls = true;
    const double ta = snapped(p.t, p.alt); auto last = std::make_shared<Pt>(p); const auto* under = hit(p.x, p.y); const int64_t uid = under ? under->uid : 0;
    line = juce::Line<float>(X(ta), p.y, X(ta), p.y); dashed = false;
    o->move = [this, ta, p, last](const Pt& q) { *last = q; line = juce::Line<float>(X(ta), p.y, X(snapped(q.t, q.alt)), q.y); over->repaint(); };
    o->end = [this, ta, p, last, uid](bool) {
        line.reset(); over->repaint(); const Pt q = *last; const double tb = snapped(q.t, q.alt);
        const bool single = std::abs(q.y - p.y) < 5; const float ya = std::min(p.y, q.y), yb = std::max(p.y, q.y), zy = (float)v.zy;
        std::function<std::optional<double>(const PNote&)> at = [&](const PNote& n) -> std::optional<double> {
            if (single) return n.uid == uid ? std::optional<double>(ta) : std::nullopt;
            const float y = Y((int)std::lround(n.key)) + zy / 2; if (y < ya - zy / 2 || y > yb + zy / 2) return {};
            return std::round(ta + (tb - ta) * juce::jlimit(0.f, 1.f, (y - p.y) / (q.y - p.y)));
        };
        const auto before = notes(); auto after = nt::slice(before, at); if (after.size() == before.size()) return;
        change("Noten schneiden", [&](std::vector<PNote>& l) { l = after; });
    };
    o->abort = [this] { line.reset(); over->repaint(); };
    return o;
}

/* ---------- selection, zoom, pan, listen ---------- */
std::unique_ptr<PianoRoll::Op> PianoRoll::opMarquee(const Pt& p, bool add, bool zoom) {
    auto o = std::make_unique<Op>(); o->cursor = juce::MouseCursor::CrosshairCursor; o->scrolls = true;
    const Ids keep = add ? v.sel : Ids {}; const Ids before = v.sel; const double sx0 = v.sx, sy0 = v.sy; mark = juce::Rectangle<float>(p.x, p.y, 0, 0);
    o->move = [this, p, sx0, sy0, keep, zoom](const Pt& q) {
        const juce::Point<float> a((float)(p.x + sx0 - v.sx), (float)(p.y + sy0 - v.sy)), b(juce::jlimit((float)kw, (float)rightEdge(), q.x), juce::jlimit((float)kRuler, gridBottom(), q.y));
        mark = juce::Rectangle<float>(a, b); over->repaint(); if (zoom) return;
        const double ta = tAt(mark->getX()), tb = tAt(mark->getRight()); const int hi = kAt(mark->getY()), lo = kAt(mark->getBottom()); auto sel = keep;
        for (auto& n : notes()) if (n.t < tb && n.t + n.d > ta && n.key >= (float)lo && n.key <= (float)hi) sel.insert(n.uid);
        if (sel != v.sel) { v.sel = std::move(sel); cv->repaint(); s.hint(juce::String((int)v.sel.size()) + " Noten ausgewählt"_u); }
    };
    o->end = [this, p, zoom, keep](bool m) {
        const auto box = mark.value_or(juce::Rectangle<float>()); mark.reset(); over->repaint();
        if (zoom) {
            if (!m || box.getWidth() <= 8) { zoomAt(p.x, p.y, 1.5, 1.2); return; }
            const double a = tAt(box.getX()), b = tAt(box.getRight()), f = 127 - (box.getY() - kRuler + v.sy) / v.zy, l = 127 - (box.getBottom() - kRuler + v.sy) / v.zy;
            v.zx = juce::jlimit(.03, 14.0, (rightEdge() - kw) / (b - a)); v.zy = juce::jlimit(4.0, 44.0, (gridBottom() - kRuler) / std::max(1.0, f - l)); v.sx = a * v.zx; v.sy = (127 - f) * v.zy; bound(); redraw(); return;
        }
        if (!m) v.sel = keep; selInfo(); redraw();
    };
    o->abort = [this, before] { mark.reset(); v.sel = before; redraw(); };
    return o;
}
std::unique_ptr<PianoRoll::Op> PianoRoll::opPan() {
    auto o = std::make_unique<Op>(); o->cursor = juce::MouseCursor::DraggingHandCursor; const double x = v.sx, y = v.sy;
    o->raw = [this, x, y](float dx, float dy) { v.sx = x - dx; v.sy = y - dy; bound(); redraw(); };
    return o;
}
std::unique_ptr<PianoRoll::Op> PianoRoll::opListen(const Pt& p) {
    auto o = std::make_unique<Op>(); auto now = std::make_shared<std::vector<int>>(); auto prev = std::make_shared<double>(p.t);
    auto at = [this, now, prev](const Pt& q) {
        const double t = q.t; std::vector<int> ks; for (auto& n : notes()) if (!n.mute && ((t >= n.t && t < n.t + n.d) || (n.t > std::min(*prev, t) && n.t <= std::max(*prev, t)))) ks.push_back((int)std::lround(n.key));
        *prev = t; if (ks != *now) { *now = ks; if (ks.empty()) stopAudition(); else play(ks, v.vel); }
        line = juce::Line<float>(q.x, (float)kRuler, q.x, gridBottom()); dashed = false; over->repaint();
        juce::String h; for (int k : ks) h << str(nt::noteName(k)) << " "; s.hint(ks.empty() ? str(nt::fmtPos(std::max(0.0, t), bar())) : h + " " + str(theory::chordName(ks)));
    };
    auto done = [this] { stopAudition(); line.reset(); over->repaint(); };
    at(p); o->move = at; o->end = [done](bool) { done(); }; o->abort = done;
    return o;
}

/* ---------- ruler, keys, lane ---------- */
std::unique_ptr<PianoRoll::Op> PianoRoll::opRuler(const Pt& p) {
    auto o = std::make_unique<Op>(); o->cursor = juce::MouseCursor::LeftRightResizeCursor;
    auto f = [this](const Pt& q) { const double sn = snapTicks() > 0 ? snapTicks() : 1, t = std::max(0.0, q.alt ? q.t : std::round(q.t / sn) * sn); seek(t); s.hint("Position " + str(nt::fmtPos(t, bar()))); };
    f(p); o->move = f; return o;
}
/** dragging the marker sets the pattern length */
std::unique_ptr<PianoRoll::Op> PianoRoll::opLength(const Pt& p) {
    auto o = std::make_unique<Op>(); o->g = gesture("Pattern-Länge"_u); o->cursor = juce::MouseCursor::LeftRightResizeCursor; o->scrolls = true;
    const auto pid = patternId(); Op* self = o.get(); const double off = p.t - patLen();
    o->move = [this, pid, self, off](const Pt& q) {
        const double sn = q.alt ? 1 : std::max((double)tk::kStep, snapTicks()), len = std::max(q.alt ? (double)tk::kStep : sn, std::round((q.t - off) / sn) * sn);
        if (len == patLen()) return;
        auto set = [&](tk::Project& pr) { for (auto& x : pr.patterns) if (x.id == pid) { x.len = 0; if (pr.patLen(x) != len) x.len = len; } };
        self->g->add(Patterns, set);
        s.hint("Pattern-Länge: "_u + juce::String(len / bar(), 2).trimCharactersAtEnd("0").trimCharactersAtEnd(".").replaceCharacter('.', ',') + " Takte"); redraw();
    };
    return o;
}
std::unique_ptr<PianoRoll::Op> PianoRoll::opTime(const Pt& p) {
    auto o = std::make_unique<Op>(); o->cursor = juce::MouseCursor::LeftRightResizeCursor; o->scrolls = true;
    const double sn = snapTicks() > 0 ? snapTicks() : 1, a = std::max(0.0, std::floor(p.t / sn) * sn);
    o->move = [this, a, sn](const Pt& q) {
        const double b = std::max(0.0, q.t); v.hasTime = true; v.ta = std::min(a, std::floor(b / sn) * sn); v.tb = std::max(a + sn, std::ceil(b / sn) * sn);
        v.sel.clear(); for (auto& n : notes()) if (n.t >= v.ta && n.t < v.tb) v.sel.insert(n.uid);
        s.hint("Zeitbereich "_u + str(nt::fmtPos(v.ta, bar())) + " – "_u + str(nt::fmtPos(v.tb, bar()))); redraw();
    };
    o->end = [this](bool m) { if (!m) { v.hasTime = false; v.sel.clear(); } selInfo(); redraw(); };
    o->abort = [this] { v.hasTime = false; redraw(); };
    return o;
}
std::unique_ptr<PianoRoll::Op> PianoRoll::opKeys(const Pt& p) {
    auto o = std::make_unique<Op>(); auto k = std::make_shared<int>(p.k); const float vel = juce::jlimit(.3f, 1.f, .35f + p.x / (float)kw * .6f);
    play({ p.k }, vel); s.hint(str(nt::noteName(p.k)));
    o->move = [this, k, vel](const Pt& q) { if (q.k != *k) { *k = q.k; play({ q.k }, vel); s.hint(str(nt::noteName(q.k))); } };
    o->end = [this](bool) { stopAudition(); }; o->abort = [this] { stopAudition(); };
    return o;
}
std::unique_ptr<PianoRoll::Op> PianoRoll::opSplit() {
    auto o = std::make_unique<Op>(); o->cursor = juce::MouseCursor::UpDownResizeCursor; const double l0 = laneHeight();
    o->raw = [this, l0](float, float dy) { v.lane = juce::jlimit(0.0, std::max(0.0, (double)cv->getHeight() - kRuler - kSplit - 70), l0 - dy); if (v.lane < 26) v.lane = 0; bound(); redraw(); };
    o->end = [this, l0](bool m) { if (!m && l0 == 0) { v.lane = 96; bound(); redraw(); } };
    return o;
}
std::unique_ptr<PianoRoll::Op> PianoRoll::opLane(const Pt& p, bool straight) {
    static const char* const names[3] = { "Velocity", "Panorama", "Feinstimmung" };
    const int prop = v.prop; auto o = std::make_unique<Op>(); o->g = gesture(juce::String(names[prop]) + " zeichnen"); o->cursor = juce::MouseCursor::CrosshairCursor; o->scrolls = true;
    const float T0 = gridBottom() + kSplit, L = (float)laneHeight(); const bool some = !selected().empty();
    auto field = [prop](PNote& n) -> float& { return prop == LaneVel ? n.vel : prop == LanePan ? n.pan : n.fine; };
    auto orig = std::make_shared<std::map<int64_t, float>>(); for (auto n : notes()) (*orig)[n.uid] = field(n);
    auto val = [prop, T0, L](float y) { float f = juce::jlimit(0.f, 1.f, (T0 + L - 2 - y) / (L - 8)); if (prop != LaneVel && std::abs(f - .5f) < .025f) f = .5f; const float x = prop == LaneVel ? std::max(.01f, f) : prop == LanePan ? f * 2 - 1 : f * 200 - 100; return prop == LaneFine ? std::round(x) : std::round(x * 1000) / 1000; };
    auto say = [this, prop](float x) { s.hint(juce::String(names[prop]) + ": " + (prop == LaneVel ? juce::String((int)std::lround(x * 100)) + " %" : prop == LanePan ? (std::abs(x) < .005f ? juce::String("Mitte") : juce::String((int)std::lround(std::abs(x) * 100)) + " % " + (x < 0 ? "L" : "R")) : (x > 0 ? "+" : "") + juce::String((int)std::lround(x)) + " ct")); };
    const auto pid = patternId(), cid = channelId(); Op* self = o.get();
    auto apply = [this, pid, cid, self](const std::function<void(std::vector<PNote>&)>& f) { edit(*self->g, pid, cid, f); };
    auto sweep = [this, straight, some, orig, val, say, field, apply, prop](juce::Point<float> a, juce::Point<float> b) {
        const float x0 = std::min(a.x, b.x) - 5, x1 = std::max(a.x, b.x) + 5; std::optional<float> got;
        apply([&](std::vector<PNote>& l) {
            for (auto& n : l) {
                if (some && !v.sel.count(n.uid)) continue; const float x = X(n.t);
                if (x < x0 || x > x1) { if (straight) field(n) = (*orig)[n.uid]; continue; }
                const float f = std::abs(b.x - a.x) < 1 ? 1.f : juce::jlimit(0.f, 1.f, (x - a.x) / (b.x - a.x)); field(n) = val(a.y + (b.y - a.y) * f); got = field(n);
            }
        });
        if (got) { if (prop == LaneVel) v.vel = *got; say(*got); }
    };
    // a click on the body of a stem (not only its foot) also counts
    const bool foot = std::any_of(notes().begin(), notes().end(), [&](const PNote& n) { return std::abs(X(n.t) - p.x) <= 5; });
    if (foot) sweep({ p.x, p.y }, { p.x, p.y });
    else {
        std::optional<double> at; for (auto& n : notes()) if (X(n.t) <= p.x && X(n.t) + juce::jlimit(4.f, 40.f, (float)(n.d * v.zx)) >= p.x && (!some || v.sel.count(n.uid))) at = n.t;
        if (at) { const float x = val(p.y); apply([&](std::vector<PNote>& l) { for (auto& n : l) if (n.t == *at && (!some || v.sel.count(n.uid))) field(n) = x; }); say(x); }
    }
    auto prev = std::make_shared<juce::Point<float>>(p.x, p.y); const juce::Point<float> start(p.x, p.y);
    o->move = [this, straight, prev, start, sweep](const Pt& q) { const juce::Point<float> to(q.x, q.y); if (straight) { line = juce::Line<float>(start, to); dashed = true; over->repaint(); sweep(start, to); } else { sweep(*prev, to); *prev = to; } };
    o->end = [this](bool) { line.reset(); over->repaint(); }; o->abort = [this] { line.reset(); over->repaint(); };
    return o;
}
std::unique_ptr<PianoRoll::Op> PianoRoll::opVScroll(const Pt& p) {
    auto o = std::make_unique<Op>(); const float h = gridBottom() - kRuler; const double total = 128 * v.zy; const float th = std::min(h, std::max(24.f, (float)(h * h / total)));
    const double perPx = std::max(1.0, total - h) / std::max(1.f, h - th); const float ty = (float)(v.sy / std::max(1.0, total - h)) * (h - th);
    if (p.y - kRuler < ty || p.y - kRuler > ty + th) { v.sy = (p.y - kRuler - th / 2) * perPx; bound(); redraw(); }
    const double y0 = v.sy; o->raw = [this, y0, perPx](float, float dy) { v.sy = y0 + dy * perPx; bound(); redraw(); };
    return o;
}

/* ---------- dispatch ---------- */
std::unique_ptr<PianoRoll::Op> PianoRoll::opGrid(const Pt& p, const juce::MouseEvent& e) {
    const auto* found = hit(p.x, p.y); const int64_t uid = found ? found->uid : 0; const int tool = v.tool;
    if (e.mods.isRightButtonDown() || (e.mods.isPopupMenu() && !p.ctrl)) {
        if (uid && tool == Select) { if (!v.sel.count(uid)) v.sel = { uid }; redraw(); noteMenu(uid); return nullptr; }
        if (tool == Zoom) { zoomAt(p.x, p.y, .7, .85); return nullptr; }
        return uid || tool == Erase ? opErase(p) : opPan();
    }
    if (p.ctrl) {
        if (uid && !p.shift) { if (!v.sel.erase(uid)) v.sel.insert(uid); redraw(); return opMarquee(p, true, false); }
        return opMarquee(p, p.shift, false);
    }
    if (tool == Erase) return opErase(p); if (tool == Mute) return opMute(p); if (tool == Slice) return opSlice(p); if (tool == Listen) return opListen(p); if (tool == Zoom) return opMarquee(p, false, true);
    if (uid && !(tool == Paint && p.shift)) {
        const PNote n = *found;
        if (!v.sel.count(uid)) v.sel.clear();
        v.len = n.d; v.vel = n.vel; v.pan = n.pan; Ids ids = v.sel.count(uid) ? v.sel : Ids { uid }; redraw(); s.hint(describe(n));
        if (onEdge(n, p.x)) return opSize(p, ids, uid, gesture("Notenlänge ändern"_u));
        if (p.shift) {
            auto g = gesture("Noten klonen"); std::vector<PNote> src; for (auto& m : notes()) if (ids.count(m.uid)) src.push_back(m);
            const auto cp = nt::copyNotes(src); int64_t grab = 0; Ids fresh; for (size_t i = 0; i < src.size(); i++) { if (src[i].uid == uid) grab = cp[i].uid; fresh.insert(cp[i].uid); }
            return opMove(p, fresh, grab, std::move(g), true, cp);
        }
        return opMove(p, ids, uid, gesture(ids.size() > 1 ? "Noten verschieben" : "Note verschieben"), false);
    }
    if (tool == Select) return opMarquee(p, p.shift, false);
    return tool == Paint ? opPaint(p) : opAdd(p, p.shift);
}
void PianoRoll::down(const juce::MouseEvent& e) {
    if (isShowing()) grabKeyboardFocus();
    if (op || !ok()) return;
    const Pt p = point(e); const auto z = zone(e.position); downPos = lastPos = e.position; moved = false; lastPt = p;
    const bool right = e.mods.isRightButtonDown() || (e.mods.isPopupMenu() && !p.ctrl);
    if (e.mods.isMiddleButtonDown()) op = opPan();
    else if (z == Zone::Grid) op = opGrid(p, e);
    else if (z == Zone::Ruler) op = p.ctrl || right ? opTime(p) : std::abs(p.x - (X(patLen()) - 3)) <= 8 ? opLength(p) : opRuler(p);
    else if (z == Zone::Keys) {
        if (right) keyMenu(p.k);
        else if (p.ctrl) { v.sel.clear(); for (auto& n : notes()) if ((int)std::lround(n.key) == p.k) v.sel.insert(n.uid); selInfo(); redraw(); }
        else op = opKeys(p);
    }
    else if (z == Zone::Split) op = opSplit();
    else if (z == Zone::Lane) op = opLane(p, right || p.shift);
    else if (z == Zone::VScroll) op = opVScroll(p);
    if (op) { cv->setMouseCursor(op->cursor); if (op->scrolls) scrollTimer.startTimer(30); }
}
void PianoRoll::drag(const juce::MouseEvent& e) {
    if (!op) return; lastPos = e.position; lastPt = point(e);
    const auto d = e.position - downPos; if (!moved && d.getDistanceFromOrigin() > 3) moved = true;
    if (op->raw) op->raw(d.x, d.y); else if (moved && op->move) op->move(lastPt);
}
void PianoRoll::up(const juce::MouseEvent& e) {
    scrollTimer.stopTimer(); if (!op) return;
    auto o = std::move(op); if (o->end) o->end(moved);
    if (o->g && !o->g->done() && unchanged(o->g->start(), patternId(), channelId())) o->g->cancel();
    o.reset();
    cv->setMouseCursor(juce::MouseCursor::NormalCursor); if (cv->getLocalBounds().toFloat().contains(e.position)) hover(e);
}
void PianoRoll::cancelDrag() { scrollTimer.stopTimer(); if (!op) return; auto o = std::move(op); o->cancel(); cv->setMouseCursor(juce::MouseCursor::NormalCursor); redraw(); }
/** dragging beyond the grid scrolls it */
void PianoRoll::autoScroll() {
    if (!op || !moved || zone(downPos) != Zone::Grid) { if (!op) scrollTimer.stopTimer(); return; }
    const auto p = lastPos; const float gx = (float)rightEdge(), gb = gridBottom(); auto f = [](float d) { return juce::jlimit(-26.f, 26.f, d * .35f); };
    const float dx = p.x > gx ? f(p.x - gx) : p.x < (float)kw ? f(p.x - (float)kw) : 0, dy = p.y > gb ? f(p.y - gb) : p.y < kRuler ? f(p.y - kRuler) : 0;
    if (dx == 0 && dy == 0) return;
    const double a = v.sx, b = v.sy; v.sx += dx; v.sy += dy; bound(); if (a == v.sx && b == v.sy) return;
    lastPt.t = tAt(p.x); lastPt.k = kAt(p.y); redraw(); if (op->move) op->move(lastPt);
}
void PianoRoll::hover(const juce::MouseEvent& e) {
    if (op || !ok()) return;
    const Pt p = point(e); const auto z = zone(e.position); const auto* n = z == Zone::Grid ? hit(p.x, p.y) : nullptr;
    const int k = z == Zone::Grid || z == Zone::Keys ? p.k : -1; if (k != hoverKey) { hoverKey = k; over->repaint(); }
    using C = juce::MouseCursor; C::StandardCursorType c = C::NormalCursor;
    if (z == Zone::Split) c = C::UpDownResizeCursor; else if (z == Zone::Lane) c = C::CrosshairCursor; else if (z == Zone::Keys) c = C::PointingHandCursor;
    else if (z == Zone::Ruler) c = std::abs(p.x - (X(patLen()) - 3)) <= 8 ? C::LeftRightResizeCursor : C::PointingHandCursor;
    else if (z == Zone::Grid) c = v.tool == Zoom ? C::CrosshairCursor : v.tool == Erase ? C::PointingHandCursor : n && v.tool != Slice && v.tool != Mute ? (onEdge(*n, p.x) ? C::LeftRightResizeCursor : C::DraggingHandCursor) : v.tool == Slice || v.tool == Select || v.tool == Paint || p.ctrl ? C::CrosshairCursor : C::NormalCursor;
    cv->setMouseCursor(c);
    if (n) s.hint(describe(*n));
    else if (z == Zone::Grid) { const double sn = snapTicks(), t = std::max(0.0, sn > 0 ? std::floor(p.t / sn) * sn : p.t); s.hint(str(nt::noteName(p.k)) + " · "_u + str(nt::fmtPos(t, bar()))); }
    else if (z == Zone::Keys) s.hint(str(nt::noteName(p.k)));
    else if (z == Zone::Ruler) s.hint(std::abs(p.x - (X(patLen()) - 3)) <= 8 ? "Pattern-Länge: ziehen ändert, Doppelklick = automatisch"_u : str(nt::fmtPos(std::max(0.0, p.t), bar())) + " · Klicken setzt die Position, Rechtsziehen wählt einen Zeitbereich"_u);
    else if (z == Zone::Lane) s.hint("Ziehen zeichnet, Rechtsziehen zieht eine Linie");
}
void PianoRoll::leave() { if (!op && hoverKey >= 0) { hoverKey = -1; over->repaint(); } }
void PianoRoll::dbl(const juce::MouseEvent& e) {
    if (!ok()) return; const Pt p = point(e); const auto z = zone(e.position);
    if (z == Zone::Ruler && std::abs(p.x - (X(patLen()) - 3)) <= 8) { cancelDrag(); const auto pid = patternId(); commitPreview(); if (s.p().patterns[(size_t)s.curPattern()].len > 0) s.edit("Pattern-Länge automatisch"_u, Patterns, [&](tk::Project& pr) { for (auto& x : pr.patterns) if (x.id == pid) x.len = 0; }); return; }
    if (z != Zone::Grid) return; const auto* n = hit(p.x, p.y);
    if (n && (v.tool == Draw || v.tool == Select || v.tool == Paint) && !(n->uid == lastAdded && juce::Time::getMillisecondCounter() - lastAddedAt < 700)) { const auto uid = n->uid; cancelDrag(); openProps(uid); }
}
void PianoRoll::wheel(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) {
    const auto pos = e.position; const auto z = zone(pos); const double d = -(double)w.deltaY * 500, dx = -(double)w.deltaX * 500; const bool ctrl = e.mods.isCommandDown();
    if (e.mods.isAltDown() && z == Zone::Grid) if (const auto* n = hit(pos.x, pos.y)) {
        const auto uid = n->uid; const Ids ids = v.sel.count(uid) ? v.sel : Ids { uid }; const float by = (d != 0 ? d : dx) > 0 ? -.05f : .05f;
        change("Velocity", [&](std::vector<PNote>& l) { for (auto& m : l) if (ids.count(m.uid)) m.vel = juce::jlimit(.02f, 1.f, std::round((m.vel + by) * 1000) / 1000); });
        if (const auto* m = note(uid)) s.hint(describe(*m)); return;
    }
    if ((z == Zone::Keys && ctrl) || e.mods.isAltDown()) zoomAt(pos.x, pos.y, 1, std::pow(1.0016, -(d != 0 ? d : dx)));
    else if (ctrl || z == Zone::Ruler) zoomAt(pos.x, pos.y, std::pow(1.0022, -(d != 0 ? d : dx)), 1);
    else { if (e.mods.isShiftDown()) v.sx += d != 0 ? d : dx; else { v.sy += d; v.sx += dx; } bound(); redraw(); }
}

/* ---------- minimap ---------- */
void PianoRoll::miniDown(const juce::MouseEvent& e) {
    if (!ok()) return; const double w = mini->getWidth(), M = maxT(), sc = w / M, gw = rightEdge() - kw, x = e.position.x, a = v.sx / v.zx * sc, b = std::min(w, (v.sx + gw) / v.zx * sc);
    const int part = std::abs(x - a) < 8 ? 1 : std::abs(x - b) < 8 ? 2 : 0;
    if (part == 0 && (x < a || x > b)) { v.sx = x / sc * v.zx - gw / 2; bound(); redraw(); }
    md = { part, sc, gw, v.sx / v.zx, (v.sx + gw) / v.zx, M };
}
void PianoRoll::miniDrag(const juce::MouseEvent& e) {
    const double d = e.getDistanceFromDragStartX() / md.s;
    if (md.part == 0) v.sx = (md.t0 + d) * v.zx;
    else { const double a = md.part == 1 ? juce::jlimit(0.0, std::max(0.0, md.t1 - 24), md.t0 + d) : md.t0, b = md.part == 2 ? juce::jlimit(md.t0 + 24, std::max(md.t0 + 24, md.m), md.t1 + d) : md.t1; v.zx = md.gw / (b - a); bound(); v.sx = a * v.zx; }
    bound(); redraw();
}
} // namespace ui
