#include "RackParts.h"
namespace ui::rack {
// ---------- graph editor ----------
const Graph::Prop Graph::kProps[4] = { { "Velocity", 0, 1, .8f }, { "Pan", -1, 1, 0 }, { "Pitch", 48, 72, 60 }, { "Shift", 0, 23, 0 } };
Graph::Graph(RackView& view) : r(view) {
    for (int i = 0; i < 4; i++) { tabs[i] = std::make_unique<Btn>(nullptr, kProps[i].name, juce::String(kProps[i].name) + " je Step bearbeiten", [this, i] { r.setGraphProperty(i); }); addAndMakeVisible(*tabs[i]); }
    setTitle("Graph-Editor");
}
void Graph::resized() {
    const int w = r.lw - 16, half = (w - 4) / 2;
    for (int i = 0; i < 4; i++) { tabs[i]->setButtonText(half < 70 && i == 0 ? "Vel" : kProps[i].name); } for (int i = 0; i < 4; i++) tabs[i]->setBounds(8 + (i % 2) * (half + 4), 32 + (i / 2) * 28, half, 24);
}
void Graph::sync() { for (int i = 0; i < 4; i++) tabs[i]->setToggleState(r.prop == i, juce::dontSendNotification); repaint(); }
float Graph::read(const tk::PNote& n) const { return r.prop == 0 ? n.vel : r.prop == 1 ? n.pan : r.prop == 2 ? n.key : (float)std::fmod(n.t, (double)tk::kStep); }
float Graph::valueAt(float y) const { const auto& k = kProps[r.prop]; float v = k.lo + juce::jlimit(0.f, 1.f, 1 - (y - 4) / (float)(getHeight() - 8)) * (k.hi - k.lo); if (r.prop >= 2) v = std::round(v); else if (r.prop == 1 && std::abs(v) < .06f) v = 0; return v; }
float Graph::yOf(float v) const { const auto& k = kProps[r.prop]; return 4 + (float)(getHeight() - 8) * (1 - juce::jlimit(0.f, 1.f, (v - k.lo) / (k.hi - k.lo))); }
juce::String Graph::describe(float v) const {
    if (r.prop == 0) return juce::String(juce::roundToInt(v * 100)) + " %";
    if (r.prop == 1) return std::abs(v) < .01f ? juce::String("Mitte") : juce::String(juce::roundToInt(std::abs(v) * 100)) + " % " + (v < 0 ? "L" : "R");
    if (r.prop == 2) return str(nt::noteName((int)v)) + ((int)v == 60 ? juce::String() : " (" + juce::String(v > 60 ? "+" : "") + juce::String((int)v - 60) + ")");
    return juce::String(juce::roundToInt(v / tk::kStep * 100)) + " % später"_u;
}
void Graph::paint(juce::Graphics& g) {
    g.fillAll(col::panel2); g.setColour(col::line); g.fillRect(0, 0, getWidth(), 1);
    const auto& p = r.s.p(); const int c = r.s.curChannel(), q = r.s.curPattern(); if (c < 0 || q < 0) return; const auto& ch = p.channels[(size_t)c];
    g.setColour(hex(ch.color).brighter(.15f)); g.setFont(font(13, true)); g.drawText(str(ch.name), 8, 8, r.lw - 16, 18, juce::Justification::centredLeft, true);
    juce::Graphics::ScopedSaveState state(g); if (!g.reduceClipRegion(r.lw, 1, getWidth() - r.lw, getHeight() - 1)) return;
    g.setColour(juce::Colour(0xff19161a)); g.fillRect(r.lw, 1, getWidth() - r.lw, getHeight() - 1); const bool bi = r.prop == 1 || r.prop == 2; const float H = (float)getHeight();
    if (bi) { g.setColour(col::line2); g.fillRect((float)r.lw, H / 2, (float)(getWidth() - r.lw), 1.f); }
    const auto& ns = p.patterns[(size_t)q].notes[(size_t)c]; std::vector<const tk::PNote*> at((size_t)r.nSteps, nullptr); for (auto& n : ns) { const int i = nt::stepIndex(n); if (i >= 0 && i < r.nSteps && !at[(size_t)i]) at[(size_t)i] = &n; }
    const float sw = r.sw, bw = sw - (sw > 22 ? 4.f : 3.f); const auto colour = hex(ch.color);
    for (int i = std::max(0, (int)(r.off / sw)); i < r.nSteps && (float)i * sw - r.off < (float)(getWidth() - r.lw); i++) {
        const float x = (float)r.lw + (float)i * sw - r.off + 1; g.setColour(juce::Colour((i / 4) % 2 ? 0xff2a2427 : 0xff262228)); g.fillRect(x, 3.f, bw, H - 6); const auto* n = at[(size_t)i]; if (!n) continue;
        const float y = yOf(read(*n)), base = bi ? H / 2 : H - 4; g.setColour(i == r.playStep ? juce::Colour(0xfffff4ec) : ramp(colour, .7f)); g.fillRect(x, std::min(y, base), bw, std::max(2.f, std::abs(base - y)));
        g.setColour(col::ink); g.fillRect(x, juce::jlimit(3.f, H - 6, y - 1), bw, 2.f);
    }
    if (ns.empty()) { g.setColour(col::ink3); g.setFont(font(12)); g.drawText("Erst Steps setzen, dann hier ziehen", r.lw + 8, 0, getWidth() - r.lw - 8, getHeight(), juce::Justification::centredLeft, true); }
}
void Graph::write(int a, float ya, int b, float yb) {
    const int c = r.s.channel(channel), q = r.s.pattern(pattern); if (c < 0 || q < 0 || !g) return; const int n = std::abs(b - a); bool changed = false;
    auto ns = r.s.p().patterns[(size_t)q].notes[(size_t)c];
    for (int k = n ? 1 : 0; k <= n; k++) {                                   // every step the mouse passed, on the straight line
        const float f = n ? (float)k / (float)n : 1; const int i = a + (b > a ? k : -k); const float v = valueAt(ya + (yb - ya) * f);
        for (auto& x : ns) if (nt::stepIndex(x) == i) {
            const auto old = x;
            if (r.prop == 3) { x.t = (double)i * tk::kStep + v; x.step = true; } else if (r.prop == 2) { x.key = v; if (x.d <= tk::kStep) x.step = true; } else if (r.prop == 0) x.vel = std::max(.02f, std::round(v * 1000) / 1000); else x.pan = std::round(v * 1000) / 1000;
            changed |= x.t != old.t || x.key != old.key || x.vel != old.vel || x.pan != old.pan || x.step != old.step; if (i == b) r.s.hint("Step " + juce::String(i + 1) + " · "_u + kProps[r.prop].name + ": " + describe(v));
        }
    }
    if (!changed) return;                                                    // empty step or same value: no undo step
    if (r.prop == 3) nt::sortByTime(ns);
    g->add(Notes, [&](tk::Project& p) { p.patterns[(size_t)q].notes[(size_t)c] = ns; });
}
void Graph::mouseDown(const juce::MouseEvent& e) {
    const int c = r.s.curChannel(), q = r.s.curPattern(); if (c < 0 || q < 0 || e.x < r.lw || e.mods.isMiddleButtonDown()) return;
    channel = r.s.ui.channel; pattern = r.s.ui.pattern; g = r.s.gesture("Step-" + juce::String(kProps[r.prop].name)); len0 = r.s.p().patLen(r.s.p().patterns[(size_t)q]); r.hold = r.nSteps;
    fixY = e.mods.isPopupMenu() ? yOf(kProps[r.prop].def) : -1; prevStep = juce::jlimit(0, r.nSteps - 1, (int)std::floor(((float)(e.x - r.lw) + r.off) / r.sw)); prevY = fixY >= 0 ? fixY : e.position.y;
    write(prevStep, prevY, prevStep, prevY);
}
void Graph::mouseDrag(const juce::MouseEvent& e) {
    if (!g) return; const int i = juce::jlimit(0, r.nSteps - 1, (int)std::floor((e.position.x - (float)r.lw + r.off) / r.sw)); const float y = fixY >= 0 ? fixY : e.position.y;
    write(prevStep, prevY, i, y); prevStep = i; prevY = y;
}
void Graph::mouseUp(const juce::MouseEvent&) {
    if (!g) return;
    // a shifted last step must not make an automatic pattern one bar longer
    if (const int q = r.s.pattern(pattern); q >= 0) { const auto& pp = r.s.p().patterns[(size_t)q]; if (pp.len <= 0 && r.s.p().patLen(pp) > len0) g->add(Patterns, [&](tk::Project& p) { p.patterns[(size_t)q].len = len0; }); }
    g.reset(); r.hold = 0; r.layout();
}
void Graph::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) {
    const float d = std::abs(w.deltaY) >= std::abs(w.deltaX) ? w.deltaY : w.deltaX;
    if (e.mods.isCommandDown()) r.zoomAt(e.position.x - (float)r.lw, d > 0 ? 1.15f : 1 / 1.15f); else r.setScrollX(r.off - d * 200);
}

// ---------- arpeggiator and echo ----------
static const struct { const char *path, *label; } kArp[] = { { "arpMode", "Modus" }, { "arpRate", "Rate" }, { "arpOct", "Oktaven" }, { "arpGate", "Gate" }, { "echoN", "Anzahl" }, { "echoTime", "Abstand" }, { "echoFb", "Pegel" }, { "echoPitch", "Tonhöhe" }, { "pitch", "Tonhöhe" } };
ArpPanel::ArpPanel(RackView& view, std::string channel) : id(std::move(channel)), r(view), close("close", "", "Schließen"_u, [this] { juce::MessageManager::callAsync([v = juce::Component::SafePointer<RackView>(&r)] { if (v) v->closeArp(); }); }) {
    for (auto& a : kArp) {
        const auto path = "ch/" + id + "/" + a.path; std::unique_ptr<juce::Component> c;
        if (!r.s.p().resolve(path).def.options.empty()) c = std::make_unique<Picker>(r.s, path); else c = std::make_unique<Knob>(r.s, path, juce::String::fromUTF8(a.label));
        addAndMakeVisible(*c); controls.push_back(std::move(c));
    }
    close.ghost = true; addAndMakeVisible(close); setTitle("Arpeggio und Echo");
}
void ArpPanel::refresh() { for (auto& c : controls) refreshControl(*c); repaint(0, 0, getWidth(), 30); }
// one column; in a low rack two columns: arpeggio and channel left, echo right
void ArpPanel::resized() {
    close.setBounds(getWidth() - 30, 4, 24, 24);
    if (getHeight() >= kArpH) {
        const int w = (getWidth() - 24) / 4;
        controls[0]->setBounds(12, 68, w * 2 - 8, 26); controls[1]->setBounds(12 + w * 2, 68, w - 8, 26);
        controls[2]->setBounds(12, 104, w, 58); controls[3]->setBounds(12 + w, 104, w, 58);
        for (int i = 0; i < 4; i++) controls[(size_t)(4 + i)]->setBounds(12 + i * w, 190, w, 58);
        controls[8]->setBounds(12, 276, w, 58);
    } else {
        const int c = (getWidth() - 24) / 2, w = c / 2;
        controls[0]->setBounds(12, 68, c * 3 / 5 - 6, 26); controls[1]->setBounds(12 + c * 3 / 5, 68, c * 2 / 5 - 8, 26);
        controls[2]->setBounds(12, 104, w, 58); controls[3]->setBounds(12 + w, 104, w, 58);
        for (int i = 0; i < 4; i++) controls[(size_t)(4 + i)]->setBounds(12 + c + (i % 2) * w, 52 + (i / 2) * 64, w, 58);
        controls[8]->setBounds(12, 186, w, 58);
    }
}
void ArpPanel::paint(juce::Graphics& g) {
    g.setColour(col::panel2); g.fillRoundedRectangle(getLocalBounds().toFloat(), 6); g.setColour(col::line2); g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(.5f), 6, 1);
    const int i = r.s.channel(id); if (i < 0) return; const bool tall = getHeight() >= kArpH; const int c = (getWidth() - 24) / 2;
    g.setColour(col::ink); g.setFont(font(14, true)); g.drawText("Arpeggio und Echo: " + str(r.s.p().channels[(size_t)i].name), 12, 4, getWidth() - 48, 24, juce::Justification::centredLeft, true);
    g.setFont(font(13, true)); g.drawText("Arpeggio", 12, 32, 120, 18, juce::Justification::centredLeft); g.drawText("Echo", tall ? 12 : 12 + c, tall ? 170 : 32, 120, 18, juce::Justification::centredLeft); g.drawText("Channel", 12, tall ? 256 : 166, 120, 18, juce::Justification::centredLeft);
    g.setColour(col::ink2); g.setFont(cond(12)); g.drawText("Modus", 12, 52, 100, 14, juce::Justification::centredLeft); g.drawText("Rate", tall ? 12 + (getWidth() - 24) / 4 * 2 : 12 + c * 3 / 5, 52, 60, 14, juce::Justification::centredLeft);
}
} // namespace ui::rack
