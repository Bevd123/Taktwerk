#include "RackParts.h"
#include "../vst/Ui.h"
namespace ui::rack {
Row::Row(RackView& view, std::string channelId) : r(view), id(std::move(channelId)), pan(view.s, "ch/" + id + "/pan", ""), vol(view.s, "ch/" + id + "/vol", "") {
    addAndMakeVisible(pan); addAndMakeVisible(vol); setRepaintsOnMouseActivity(false);
}
const std::vector<tk::PNote>* Row::notes() const { const auto& p = r.s.p(); const int c = r.s.channel(id), q = r.s.curPattern(); if (c < 0 || q < 0 || c >= (int)p.patterns[(size_t)q].notes.size()) return nullptr; return &p.patterns[(size_t)q].notes[(size_t)c]; }

juce::Rectangle<int> Row::zone(Zone z) const {
    const bool strip = !r.narrow || r.stripOn; const int lw = r.lw;
    switch (z) {
        case Led: return { 4, 1, 22, kRowH - 2 };
        case Ins: return strip ? juce::Rectangle<int>(r.narrow ? 80 : 86, 5, 28, 24) : juce::Rectangle<int>();
        case Name: { const int x = strip ? (r.narrow ? 112 : 119) : 28; return { x, 4, lw - 23 - x, 26 }; }
        case Act: return { lw - 18, 4, 12, 26 };
        case Steps: return { lw, 0, std::max(0, getWidth() - lw), kRowH };
        default: return {};
    }
}
Row::Zone Row::zoneAt(juce::Point<int> p) const { for (auto z : { Led, Ins, Name, Act, Steps }) if (zone(z).contains(p)) return z; return None; }
int Row::stepAt(float x) const { return juce::jlimit(0, r.nSteps - 1, (int)std::floor((x - (float)r.lw + r.off) / r.sw)); }
void Row::resized() { place(); }
void Row::place() {
    const bool strip = !r.narrow || r.stripOn; pan.setVisible(strip); vol.setVisible(strip);
    const int x = r.narrow ? 28 : 29, gap = r.narrow ? 1 : 3; pan.setBounds(x, 5, 24, 24); vol.setBounds(x + 24 + gap, 5, 24, 24);
}
void Row::refreshKnobs() { pan.refresh(); vol.refresh(); }

void Row::sync() {
    const auto& p = r.s.p(); const int ci = r.s.channel(id); if (ci < 0) return; const auto& c = p.channels[(size_t)ci]; const auto* n = notes();
    refreshKnobs(); roll = n != nullptr && !nt::isStepList(*n);
    size_t h = 1469598103934665603ull; auto mix = [&h](uint64_t v) { h = (h ^ v) * 1099511628211ull; }; auto num = [&mix](double v) { uint64_t u; std::memcpy(&u, &v, 8); mix(u); }; auto text = [&mix](const std::string& v) { mix(std::hash<std::string>()(v)); };
    bool any = false; for (auto& x : p.channels) any |= x.solo;
    text(c.name); text(c.color); text(c.type); mix((uint64_t)c.mute * 2 + (uint64_t)c.solo * 4 + (uint64_t)any * 8 + (uint64_t)(r.s.ui.channel == id) * 16); mix((uint64_t)c.insert);
    if (c.insert >= 0 && c.insert < (int)p.inserts.size()) { text(p.inserts[(size_t)c.insert].color); }
    pat = r.s.ui.pattern; text(pat); num(p.barTicks()); mix((uint64_t)(r.cursor + 1) * (r.s.ui.channel == id));
    if (n) for (auto& x : *n) { num(x.t); num(x.d); num(x.key); num(x.vel); mix((uint64_t)x.mute + (uint64_t)x.step * 2); }
    if (h != signature) { signature = h; repaint(); }
}

void Row::paint(juce::Graphics& g) {
    const auto& p = r.s.p(); const int ci = r.s.channel(id); if (ci < 0) return; const auto& c = p.channels[(size_t)ci];
    const bool cur = r.s.ui.channel == id; bool any = false; for (auto& x : p.channels) any |= x.solo; const bool audible = !c.mute && (!any || c.solo); const auto clip = g.getClipBounds(); const auto colour = hex(c.color);
    g.fillAll(cur ? col::panel2 : col::panel);
    if (clip.getX() < r.lw) {
        const auto led = juce::Rectangle<float>(15, 15).withCentre({ 15.f, kRowH * .5f });
        g.setColour(c.solo ? col::warn : audible ? juce::Colour(0xff8fce7f) : juce::Colour(0xff5a535c)); g.fillEllipse(led); g.setColour(c.solo ? col::warn : col::line); g.drawEllipse(led, c.solo ? 1.2f : 2.f);
        if (const auto ins = zone(Ins).toFloat(); !ins.isEmpty()) {
            g.setColour(col::well); g.fillRoundedRectangle(ins, 3); const bool ok = c.insert >= 0 && c.insert < (int)p.inserts.size();
            g.setColour(ok ? hex(p.inserts[(size_t)c.insert].color) : col::ink3); g.fillRect(ins.withTop(ins.getBottom() - 2).reduced(1, 0));
            g.setColour(hover == Ins ? col::ink : col::ink2); g.setFont(font(12)); g.drawText(c.insert ? juce::String(c.insert) : "M", ins.toNearestInt(), juce::Justification::centred, false);
        }
        const auto name = zone(Name).toFloat(); const juce::Colour base(0xff3a353d);
        juce::Path box; box.addRoundedRectangle(name, 4); g.setColour(base.interpolatedWith(colour, cur ? .46f : hover == Name ? .38f : .24f)); g.fillPath(box);
        { juce::Graphics::ScopedSaveState state(g); g.reduceClipRegion(box); g.setColour(colour); g.fillRect(name.withWidth(5)); }
        g.setColour(!audible ? col::ink3 : cur ? juce::Colours::white : col::ink); g.setFont(font(13)); if (tk::moduleMissing(c)) { g.setColour(col::warn); g.fillEllipse(name.getRight() - 9, name.getY() + 3, 6, 6); g.setColour(col::ink3); }
        g.drawText(str(c.name), name.withTrimmedLeft(12).withTrimmedRight(4).toNearestInt(), juce::Justification::centredLeft, true);
        const auto act = zone(Act).toFloat(); g.setColour(col::well); g.fillRoundedRectangle(act, 3);
        if (lit > .02f) { g.setColour(col::cool); auto in = act.reduced(2); g.fillRoundedRectangle(in.removeFromBottom(std::max(2.f, in.getHeight() * lit)), 2); }
        if (cur) { g.setColour(col::acc); g.drawRoundedRectangle(act.expanded(1), 4, 2); }
    }
    if (clip.getRight() > r.lw) {
        juce::Graphics::ScopedSaveState state(g); if (!g.reduceClipRegion(zone(Steps))) return;
        roll ? paintRoll(g, c) : paintSteps(g, c);
    }
}

void Row::paintSteps(juce::Graphics& g, const tk::PChannel& c) {
    const auto* ns = notes(); if (!ns) return; const auto& p = r.s.p(); const bool cur = r.s.ui.channel == id; bool any = false; for (auto& x : p.channels) any |= x.solo;
    const float alpha = !c.mute && (!any || c.solo) ? 1.f : .45f, sw = r.sw, off = r.off; const int lw = r.lw, perBar = std::max(1, (int)(p.barTicks() / tk::kStep)); const auto clip = g.getClipBounds();
    const int i0 = std::max(0, (int)std::floor(((float)(clip.getX() - lw) + off) / sw) - 1), i1 = std::min(r.nSteps, (int)std::ceil(((float)(clip.getRight() - lw) + off) / sw) + 1); if (i1 <= i0) return;
    std::vector<const tk::PNote*> at((size_t)(i1 - i0), nullptr); for (auto& n : *ns) { const int i = nt::stepIndex(n); if (i >= i0 && i < i1) at[(size_t)(i - i0)] = &n; }
    const float bw = sw - (sw > 22 ? 4.f : 3.f), y = 4, bh = kRowH - 8, rad = std::min(4.f, bw / 4); const auto colour = hex(c.color);
    for (int i = i0; i < i1; i++) {
        const float x = (float)lw + (float)i * sw - off + 1; const auto* n = at[(size_t)(i - i0)]; const bool play = i == r.playStep, beat = (i / 4) % 2;
        const juce::Rectangle<float> box(x, y, bw, bh);
        if (n) {
            g.setColour((play ? juce::Colour(0xfffff4ec) : n->mute ? juce::Colour(0xff4c464f) : ramp(colour, .35f + n->vel * .65f)).withMultipliedAlpha(alpha)); g.fillRoundedRectangle(box, rad);
            g.setColour(juce::Colours::white.withAlpha(.3f * alpha)); g.fillRect(x + 2, y + 1, bw - 4, 1.5f); g.setColour(juce::Colours::black.withAlpha(.19f * alpha)); g.fillRect(x + 2, y + bh - 3, bw - 4, 2.f);
            if (n->key != 60 || std::fmod(n->t, (double)tk::kStep) != 0) { g.setColour(juce::Colour(0xff1b171a)); g.fillRect(x + 4, y + bh / 2 - 1 - juce::jlimit(-10.f, 10.f, n->key - 60) * .8f, bw - 8, 2.f); }
        } else {
            g.setColour(juce::Colour(play ? 0xff8a7f8d : beat ? 0xff5a4a4c : 0xff4d4751).withMultipliedAlpha(alpha)); g.fillRoundedRectangle(box, rad); g.setColour(juce::Colours::white.withAlpha(.07f * alpha)); g.fillRect(x + 2, y + 1, bw - 4, 1.f);
        }
        if (cur && i == r.cursor) { g.setColour(col::acc); g.drawRoundedRectangle(box, rad, 2); }
        if (i && i % perBar == 0) { g.setColour(col::ink3.withMultipliedAlpha(alpha)); g.fillRect(x - 3, y + 2, 1.f, bh - 4); }
    }
}

void Row::paintRoll(juce::Graphics& g, const tk::PChannel& c) {
    const auto* ns = notes(); if (!ns || ns->empty()) return; const auto& p = r.s.p(); bool any = false; for (auto& x : p.channels) any |= x.solo;
    const float alpha = !c.mute && (!any || c.solo) ? 1.f : .45f, sw = r.sw; const float x0 = (float)r.lw - r.off, px = sw / tk::kStep; const double total = r.nSteps * (double)tk::kStep; const int perBar = std::max(1, (int)(p.barTicks() / tk::kStep));
    const juce::Rectangle<float> back(x0 + 1, 3, (float)r.nSteps * sw - 3, kRowH - 6); g.setColour(juce::Colour(0xff19161a).withMultipliedAlpha(alpha)); g.fillRoundedRectangle(back, 4);
    for (int i = 4; i < r.nSteps; i += 4) { g.setColour(juce::Colours::white.withAlpha(i % perBar ? .06f : .14f)); g.fillRect(x0 + (float)i * sw, 3.f, i % perBar ? 1.f : 2.f, kRowH - 6.f); }
    float lo = 127, hi = 0; for (auto& n : *ns) { lo = std::min(lo, n.key); hi = std::max(hi, n.key); }
    const float range = std::max(9.f, hi - lo + 1), mid = (lo + hi) / 2, top = 5, hh = kRowH - 11; const auto colour = hex(c.color); const auto clip = g.getClipBounds().toFloat();
    for (auto& n : *ns) {
        const float x = x0 + (float)n.t * px, w = std::max(2.f, (float)n.d * px - 1); if (n.t >= total || x > clip.getRight() || x + w < clip.getX()) continue;
        const bool on = r.playTick >= n.t && r.playTick < n.t + n.d;
        g.setColour((on ? juce::Colours::white : n.mute ? juce::Colour(0xff4c464f) : ramp(colour, n.vel)).withMultipliedAlpha(alpha)); g.fillRect(x, top + hh * (1 - (n.key - mid + range / 2 + .5f) / range) - 1, w, std::max(3.f, std::min(5.f, hh / range)));
    }
    if (r.playTick >= 0) { g.setColour(col::acc); g.fillRect(x0 + (float)r.playTick * px, 3.f, 1.5f, kRowH - 6.f); }
}

void Row::light(float v) { v = std::round(v * 20) / 20; if (v == lit) return; lit = v; repaint(zone(Act).expanded(2)); }
void Row::stepChanged(int a, int b) { if (roll) return; for (int i : { a, b }) if (i >= 0) repaint(juce::Rectangle<int>((int)((float)r.lw + (float)i * r.sw - r.off) - 3, 0, (int)r.sw + 7, kRowH).getIntersection(zone(Steps))); }
void Row::headChanged(double a, double b) {
    if (!roll) return; const auto* ns = notes(); const float px = r.sw / tk::kStep;
    for (double t : { a, b }) { if (t < 0) continue; repaint(juce::Rectangle<int>((int)((float)r.lw - r.off + (float)t * px) - 3, 0, 7, kRowH).getIntersection(zone(Steps)));
        if (ns) for (auto& n : *ns) if (t >= n.t && t < n.t + n.d) repaint(juce::Rectangle<int>((int)((float)r.lw - r.off + (float)n.t * px) - 1, 0, (int)((float)n.d * px) + 3, kRowH).getIntersection(zone(Steps))); }
}

juce::String Row::getTooltip() {
    switch (zoneAt(getMouseXYRelative())) {
        case Led: return "Stummschalten (Rechtsklick: Solo)"; case Ins: return "Mixer-Insert (ziehen, Mausrad oder klicken)"; case Act: return "Channel auswählen"_u;
        case Name: { const int i = r.s.channel(id); return i < 0 ? juce::String() : str(r.s.p().channels[(size_t)i].name) + " (Klick: Plug-in, Rechtsklick: Menü, ziehen: verschieben)"_u; }
        default: return {};
    }
}

void Row::mouseMove(const juce::MouseEvent& e) {
    const auto z = zoneAt(e.getPosition()); if (z != hover) { const auto old = hover; hover = z; if (old == Name || old == Ins) repaint(zone(old)); if (z == Name || z == Ins) repaint(zone(z)); }
    setMouseCursor(z == Ins ? juce::MouseCursor::UpDownResizeCursor : z == None ? juce::MouseCursor::NormalCursor : juce::MouseCursor::PointingHandCursor);
    const int ci = r.s.channel(id); if (ci < 0) return; const auto& c = r.s.p().channels[(size_t)ci];
    if (z == Steps) {
        const auto* ns = notes(); if (!ns) return;
        if (roll) return r.s.hint(str(c.name) + ": " + juce::String((int)ns->size()) + " Noten, Klick öffnet das Piano Roll"_u);
        const int i = stepAt(e.position.x); juce::String t = str(c.name) + " · Step "_u + juce::String(i + 1); for (auto& n : *ns) if (nt::stepIndex(n) == i) { t << " · "_u << juce::roundToInt(n.vel * 100) << " % · "_u << str(nt::noteName((int)n.key)); break; } r.s.hint(t);
    } else if (z == Name) { r.s.hint(str(c.name) + " · "_u + vst::moduleName(c) + (c.insert >= 0 && c.insert < (int)r.s.p().inserts.size() ? " · "_u + str(r.s.p().inserts[(size_t)c.insert].name) : juce::String())); }
}
void Row::mouseExit(const juce::MouseEvent&) { const auto old = hover; hover = None; if (old == Name || old == Ins) repaint(zone(old)); }

void Row::mouseDown(const juce::MouseEvent& e) {
    down = zoneAt(e.getPosition()); dragged = false; const int ci = r.s.channel(id); if (ci < 0) return; const bool right = e.mods.isPopupMenu();
    const auto channel = id; auto& view = r;       // some commands rebuild the rows
    if (e.mods.isMiddleButtonDown()) { down = None; panFrom = r.off; return; }
    switch (down) {
        case Led: down = None; if (right) view.solo(channel); else view.toggleMute(channel); return;
        case Ins: if (right) { down = None; view.insertMenu(channel).show(this); return; } insert0 = r.s.p().channels[(size_t)ci].insert; g = r.s.gesture("Mixer-Insert"); return;
        case Name: if (right) { down = None; view.select(channel); view.channelMenu(channel).show(); } return;
        case Act: view.select(channel); return;
        case Steps: {
            r.cursor = -1; r.select(channel); const auto* ns = notes(); if (!ns) return;
            if (roll) { if (right) { down = None; r.channelMenu(channel).show(); } return; }
            const int i = lastStep = stepAt(e.position.x); r.hold = r.nSteps; g = r.s.gesture(right ? "Steps löschen"_u : "Steps"_u); paintOn = !right && !steps::has(*ns, i);
            const int q = r.s.curPattern(); if (q >= 0 && steps::has(*ns, i) != paintOn) g->add(Notes, [&](tk::Project& p) { steps::put(p.patterns[(size_t)q].notes[(size_t)ci], i, paintOn); }); return;   // no change, no undo step
        }
        default: if (right) { view.select(channel); view.channelMenu(channel).show(); } return;
    }
}
void Row::mouseDrag(const juce::MouseEvent& e) {
    if (e.getDistanceFromDragStart() > 3) dragged = true;
    if (e.mods.isMiddleButtonDown()) return r.setScrollX(panFrom - (float)e.getDistanceFromDragStartX());
    const int ci = r.s.channel(id); if (ci < 0) return;
    if (down == Ins && g) {
        const int v = juce::jlimit(0, (int)r.s.p().inserts.size() - 1, insert0 - juce::roundToInt((float)e.getDistanceFromDragStartY() / 9.f));
        g->fromStart(Channels | Mixer, [&](tk::Project& p) { p.channels[(size_t)ci].insert = v; }); r.s.hint(str(r.s.p().channels[(size_t)ci].name + " → " + r.s.p().inserts[(size_t)v].name));
    } else if (down == Name && e.getDistanceFromDragStart() > 6) {
        if (auto* dc = juce::DragAndDropContainer::findParentDragContainerFor(this); dc && !dc->isDragAndDropActive()) dc->startDragging(dnd::make("channel", str(id)), this, juce::ScaledImage(createComponentSnapshot(zone(Name), true, 1.f)));
    } else if (down == Steps && g && !roll && e.position.x >= (float)r.lw) {
        const int i = stepAt(e.position.x), q = r.s.curPattern(); if (q < 0 || i == lastStep) return; const int d = i > lastStep ? 1 : -1, from = lastStep; lastStep = i;
        bool change = false; if (const auto* ns = notes()) for (int k = from; k != i;) { k += d; change |= steps::has(*ns, k) != paintOn; } if (!change) return;
        g->add(Notes, [&](tk::Project& p) { for (int k = from; k != i;) { k += d; steps::put(p.patterns[(size_t)q].notes[(size_t)ci], k, paintOn); } });
    }
}
void Row::mouseUp(const juce::MouseEvent& e) {
    const auto z = down; down = None; const bool gesture = g != nullptr; g.reset(); if (z == Steps && gesture) { r.hold = 0; r.layout(); }
    if (e.mods.isPopupMenu() || r.s.channel(id) < 0) return; const auto channel = id; auto& view = r;
    if (z == Ins && !dragged) view.insertMenu(channel).show(this);
    else if (z == Name && !dragged) { view.select(channel); view.s.openPlugin({ channel }); }
    else if (z == Steps && !gesture && roll && !dragged) view.s.openView("pianoroll");
}
void Row::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) {
    const auto z = zoneAt(e.getPosition()); const float d = std::abs(w.deltaY) >= std::abs(w.deltaX) ? w.deltaY : w.deltaX;
    if (z == Ins) { const int i = r.s.channel(id); if (i >= 0 && d != 0) r.setInsert(id, r.s.p().channels[(size_t)i].insert + ((d > 0) != w.isReversed ? 1 : -1)); return; }
    if (e.mods.isCommandDown()) return r.zoomAt(e.position.x - (float)r.lw, d > 0 ? 1.15f : 1 / 1.15f);
    if (z == Steps && (e.mods.isShiftDown() || std::abs(w.deltaX) > std::abs(w.deltaY))) return r.setScrollX(r.off - d * 200);
    juce::Component::mouseWheelMove(e, w);
}
} // namespace ui::rack
