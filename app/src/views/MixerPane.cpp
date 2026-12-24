#include "Mixer.h"
namespace ui::mix {
namespace {
juce::Colour bandColour(int k) { return hex(tk::ops::kPalette[k == 0 ? 0 : k == 1 ? 3 : 5]); }
const char* const kBandPath[3] = { "eqL", "eqM", "eqH" }; const char* const kBandName[3] = { "Tief", "Mitte", "Hoch" }; constexpr double kBandFreq[3] = { 90, 1200, 9000 };   // where the dots sit
constexpr int kRowH = 26, kTopH = 30;
}
/* ---- one FX slot ---- */
struct Pane::Row : juce::Component, juce::DragAndDropTarget, juce::SettableTooltipClient {
    Pane& pane; const int k; int ins = 0; std::string id, onp; juce::String name; bool used = false, on = false, over = false;
    Led power; Btn more { "down", "", "Slot-Menü"_u, nullptr }; std::unique_ptr<Knob> mix;
    Row(Pane& p, int n) : pane(p), k(n) { more.ghost = true; more.onClick = [this] { showMenu(&more); }; power.setTooltip("Effekt an/aus"); power.click = [this] { togglePower(pane.s, ins, k); }; power.alt = [this] { showMenu(&more); }; addChildComponent(power); addAndMakeVisible(more); }
    void showMenu(juce::Component* at) { pane.setSlot(k); slotMenu(pane.s, ins, k).showMenuAsync(juce::PopupMenu::Options().withTargetComponent(at)); }
    void sync(int i) {
        ins = i; const auto& v = pane.s.p().inserts[(size_t)i].fx; const tk::PFx* f = k < (int)v.size() && !v[(size_t)k].type.empty() ? &v[(size_t)k] : nullptr;
        onp = f ? fxOnPath(i, f->id) : std::string();
        const std::string nid = f ? f->id : std::string(); const bool non = f && pane.s.shown(onp) >= .5f; const auto* d = f ? pane.s.effect(f->type) : nullptr; const auto nn = f ? (d ? str(d->name) : str(f->type) + " (fehlt)") : juce::String("Leer");
        const auto path = f ? "mx/" + std::to_string(i) + "/fx/" + f->id + "/~mix" : std::string();
        if (!f) mix.reset(); else if (!mix || mix->path() != path) { mix = std::make_unique<Knob>(pane.s, path, ""); addAndMakeVisible(*mix); resized(); } else mix->refresh();
        if (nid == id && non == on && nn == name && used == (f != nullptr)) return; id = nid; on = non; name = nn; used = f != nullptr; power.setVisible(used); power.set(on); setTooltip(used ? "Öffnen (ziehen zum Verschieben)"_u : "Effekt wählen"_u); repaint();
    }
    void resized() override { auto r = getLocalBounds().withTrimmedLeft(4); power.setBounds(r.removeFromLeft(20)); more.setBounds(r.removeFromRight(24).reduced(1, 3)); if (mix) mix->setBounds(r.removeFromRight(26).reduced(1)); }
    void paint(juce::Graphics& g) override {
        g.fillAll(pane.slot == k ? col::btn : used ? col::panel2 : col::panel2.interpolatedWith(col::panel, .6f));
        if (!used) { g.setColour(col::ink3); g.setFont(cond(12)); g.drawText(juce::String(k + 1), 4, 0, 20, getHeight(), juce::Justification::centred); }
        g.setColour(used && on ? col::ink : col::ink3); g.setFont(font(13)); g.drawText(name, 29, 0, getWidth() - 29 - (used ? 54 : 26), getHeight(), juce::Justification::centredLeft, true);
        if (over) { g.setColour(col::acc); g.drawRect(getLocalBounds(), 2); }
    }
    void mouseDown(const juce::MouseEvent& e) override { pane.setSlot(k); if (e.mods.isPopupMenu()) showMenu(this); }
    void mouseUp(const juce::MouseEvent& e) override { if (e.mods.isPopupMenu() || e.mouseWasDraggedSinceMouseDown()) return; if (used) openFx(pane.s, ins, k); else showMenu(this); }
    void mouseDrag(const juce::MouseEvent& e) override { if (used && !e.mods.isPopupMenu() && e.getDistanceFromDragStart() > 5) if (auto* c = juce::DragAndDropContainer::findParentDragContainerFor(this); c && !c->isDragAndDropActive()) c->startDragging(dnd::make("fxslot", str(id)), this); }
    bool isInterestedInDragSource(const SourceDetails& d) override { return wantsDrop(d.description, true); }
    void itemDragEnter(const SourceDetails&) override { over = true; repaint(); } void itemDragExit(const SourceDetails&) override { over = false; repaint(); }
    void itemDropped(const SourceDetails& d) override { over = false; repaint(); pane.setSlot(k); const auto m = juce::ModifierKeys::getCurrentModifiers(); drop(pane.s, d.description, ins, k, m.isCtrlDown() || m.isAltDown()); }
};
/* ---- insert EQ ---- */
struct Pane::Eq : juce::Component, juce::SettableTooltipClient {
    Pane& pane; int hot = -1, act = -1; float v0 = 0, shownV[3] = {}; std::unique_ptr<Session::Gesture> g;
    static constexpr int kN = 2048, kCols = 110; std::vector<float> l, r, re, im, win, cosT, sinT; float col_[kCols]; bool silent = true; int of = -1;
    static double colFreq(double c) { return 20 * std::pow(1000.0, juce::jlimit(0.0, 1.0, c / (kCols - 1))); }
    void clearSpectrum() { std::fill(col_, col_ + kCols, -120.f); if (!silent) { silent = true; repaint(); } }
    void analyse(float dt) {
        auto* e = pane.s.engine(); if (!e) return; if (of != pane.ins) { of = pane.ins; clearSpectrum(); }
        const int got = e->readScope(pane.ins, -1, l.data(), r.data(), kN); const double sr = e->sampleRate();
        if (got < kN) return;
        for (int k = 0; k < kN; k++) { re[(size_t)k] = (l[(size_t)k] + r[(size_t)k]) * .5f * win[(size_t)k]; im[(size_t)k] = 0; }
        for (int i = 1, j = 0; i < kN; i++) { int bit = kN >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) { std::swap(re[(size_t)i], re[(size_t)j]); std::swap(im[(size_t)i], im[(size_t)j]); } }
        for (int len = 2; len <= kN; len <<= 1) for (int i = 0; i < kN; i += len) for (int k = 0, t = 0; k < len / 2; k++, t += kN / len) {
            const size_t a = (size_t)(i + k), b = a + (size_t)len / 2; const float wr = cosT[(size_t)t], wi = sinT[(size_t)t], vr = re[b] * wr - im[b] * wi, vi = re[b] * wi + im[b] * wr; re[b] = re[a] - vr; im[b] = im[a] - vi; re[a] += vr; im[a] += vi; }
        for (int k = 0; k <= kN / 2; k++) re[(size_t)k] = 20 * std::log10(std::sqrt(re[(size_t)k] * re[(size_t)k] + im[(size_t)k] * im[(size_t)k]) / kN + 1e-10f);
        bool moved = false, any = false; const float fall = dt * .045f;   // 45 dB per second
        for (int c = 0; c < kCols; c++) {
            const double f1 = colFreq(c - .5), f2 = colFreq(c + .5), i0 = f1 / sr * kN, i1 = f2 / sr * kN; float m = -200;
            if (i1 - i0 < 1.5) { const double x = (i0 + i1) / 2; const int i = (int)x; const float t = (float)(x - i); m = re[(size_t)i] * (1 - t) + re[(size_t)i + 1] * t; } else for (int i = (int)i0; i <= (int)i1 && i <= kN / 2; i++) m = std::max(m, re[(size_t)i]);
            const float v = std::max(-120.f, std::max(m + 3 * (float)std::log2(std::sqrt(f1 * f2) / 1000), col_[c] - fall)); moved |= std::abs(v - col_[c]) > .3f && std::max(v, col_[c]) > -96; if (std::abs(v - col_[c]) > .3f) col_[c] = v; any |= v > -96;
        }
        silent = !any; if (moved) repaint();
    }
    explicit Eq(Pane& p) : pane(p), l(kN), r(kN), re(kN), im(kN), win(kN), cosT(kN / 2), sinT(kN / 2) {
        setTitle("Insert-EQ"); setOpaque(true); std::fill(col_, col_ + kCols, -120.f); const double tau = juce::MathConstants<double>::twoPi;
        for (int k = 0; k < kN; k++) win[(size_t)k] = (float)(.42 - .5 * std::cos(tau * k / kN) + .08 * std::cos(2 * tau * k / kN));   // Blackman, as WebAudio
        for (int k = 0; k < kN / 2; k++) { cosT[(size_t)k] = (float)std::cos(tau * k / kN); sinT[(size_t)k] = (float)-std::sin(tau * k / kN); }
    }
    std::string path(int k) const { return "mx/" + std::to_string(pane.ins) + "/" + kBandPath[k]; }
    float x(double f) const { return (float)(std::log(f / 20) / std::log(1000.0) * getWidth()); } float y(double db) const { return (float)(getHeight() * (20 - db) / 40); }
    int pick(float px) const { return px < (float)getWidth() * .36f ? 0 : px < (float)getWidth() * .74f ? 1 : 2; }
    void sync() { bool moved = false; for (int k = 0; k < 3; k++) { const float v = pane.s.shown(path(k)); moved |= v != shownV[k]; shownV[k] = v; } if (moved) repaint(); }
    void paint(juce::Graphics& gr) override {
        gr.fillAll(col::well); const float w = (float)getWidth(), h = (float)getHeight(); gr.setColour(col::line2.withAlpha(.6f)); for (double f : { 50, 100, 200, 500, 1000, 2000, 5000, 10000 }) gr.fillRect(std::round(x(f)), 0.f, 1.f, h); gr.setColour(col::line2); gr.fillRect(0.f, std::round(h / 2), w, 1.f);
        if (!silent) { juce::Path sp; sp.startNewSubPath(0, h); for (int k = 0; k < kCols; k++) sp.lineTo(w * (float)k / (kCols - 1), juce::jlimit(0.f, h, h * (-6 - col_[k]) / 90)); sp.lineTo(w, h); sp.closeSubPath(); gr.setColour(col::cool.withAlpha(.16f)); gr.fillPath(sp); gr.setColour(col::cool.withAlpha(.35f)); gr.strokePath(sp, juce::PathStrokeType(1)); }
        juce::Path c; for (int px = 0; px <= getWidth() + 2; px += 2) { const float yy = y(eqDb(shownV[0], shownV[1], shownV[2], 20 * std::pow(1000.0, juce::jlimit(0.0, 1.0, px / (double)w)))); if (px) c.lineTo((float)px, yy); else c.startNewSubPath(0, yy); }
        auto f = c; f.lineTo(w + 2, h / 2); f.lineTo(0, h / 2); f.closeSubPath(); gr.setColour(col::cool.withAlpha(.12f)); gr.fillPath(f); gr.setColour(col::ink); gr.strokePath(c, juce::PathStrokeType(2));
        for (int k = 0; k < 3; k++) { const float cx = x(kBandFreq[k]), cy = juce::jlimit(6.f, h - 6, y(shownV[k])); if (hot == k || act == k) { gr.setColour(bandColour(k).withAlpha(.25f)); gr.fillEllipse(cx - 11, cy - 11, 22, 22); } gr.setColour(bandColour(k)); gr.fillEllipse(cx - 6, cy - 6, 12, 12); gr.setColour(col::well); gr.drawEllipse(cx - 6, cy - 6, 12, 12, 2); }
    }
    void say(int k) { pane.s.hint(juce::String(kBandName[k]) + " " + str(tk::ops::format(pane.s.p().resolve(path(k)).def, pane.s.value(path(k))))); }
    void mouseMove(const juce::MouseEvent& e) override { const int k = pick(e.position.x); setMouseCursor(juce::MouseCursor::UpDownResizeCursor); if (k != hot) { hot = k; say(k); repaint(); } }
    void mouseExit(const juce::MouseEvent&) override { hot = -1; repaint(); }
    void mouseDown(const juce::MouseEvent& e) override {
        const int k = pick(e.position.x); if (e.mods.isPopupMenu()) { Menu m; m.head(kBandName[k]).item("Zurücksetzen"_u, [this, k] { pane.s.setValue(path(k), 0); }); m.sep(); paramMenu(m.m, pane.s, path(k)); m.show(this); return; }
        act = k; v0 = pane.s.value(path(k)); g = pane.s.gesture("Insert-EQ"); say(k); repaint();
    }
    void mouseDrag(const juce::MouseEvent& e) override { if (!g) return; float v = juce::jlimit(-18.f, 18.f, v0 - (float)e.getDistanceFromDragStartY() / (float)std::max(1, getHeight()) * 40 * (e.mods.isShiftDown() ? .15f : 1.f)); if (std::abs(v) < .4f) v = 0; pane.s.setValue(path(act), v, g.get()); sync(); say(act); }
    void mouseUp(const juce::MouseEvent&) override { g.reset(); act = -1; repaint(); }
    void mouseDoubleClick(const juce::MouseEvent& e) override { g.reset(); pane.s.setValue(path(pick(e.position.x)), 0); sync(); }
};
/* ---- inputs ---- */
struct Pane::Chip : juce::Button {
    juce::Colour c; bool in;
    Chip(const juce::String& t, juce::Colour col_, bool insert) : Button(t), c(col_), in(insert) { setWantsKeyboardFocus(false); }
    int ideal() const { return (int)std::ceil(juce::GlyphArrangement::getStringWidth(cond(12), getButtonText())) + 20; }
    void paintButton(juce::Graphics& g, bool over, bool) override { g.setColour(over ? col::btnHi : col::btn); g.fillRoundedRectangle(getLocalBounds().toFloat(), 3); g.setColour(c); g.fillRect(0, 2, 4, getHeight() - 4); g.setColour(col::ink); g.setFont(cond(12)); g.drawText(getButtonText(), 9, 0, getWidth() - 13, getHeight(), juce::Justification::centredLeft, true); }
};
/* ---- outputs ---- */
struct Pane::Out : juce::Component {
    Knob level; Btn remove; juce::String name; juce::Colour c;
    Out(Session& s, int from, int to) : level(s, "mx/" + std::to_string(from) + "/send/" + std::to_string(to), ""), remove("close", "", "Routing trennen", nullptr) {
        name = insertName(s.p(), to); c = hex(s.p().inserts[(size_t)to].color); level.colour = col::green; remove.ghost = true;
        remove.onClick = [&s, from, to] { juce::MessageManager::callAsync([&s, from, to] { toggleRoute(s, from, to); }); }; addAndMakeVisible(level); addAndMakeVisible(remove);
    }
    void resized() override { auto r = getLocalBounds(); remove.setBounds(r.removeFromRight(24).reduced(1, 2)); level.setBounds(r.removeFromRight(28).reduced(1)); }
    void paint(juce::Graphics& g) override { g.setColour(c); g.fillRoundedRectangle(1, (float)getHeight() / 2 - 4, 8, 8, 2); g.setColour(col::ink); g.setFont(font(12.5f)); g.drawText(name, 15, 0, getWidth() - 70, getHeight(), juce::Justification::centredLeft, true); }
};

Pane::Pane(Session& x) : s(x), menu("dots", "", "Insert-Menü", nullptr), addOut("plus", "Ziel hinzufügen"_u, "Routing zu einem weiteren Insert"_u, nullptr) {
    for (int k = 0; k < kSlots; k++) { rows.push_back(std::make_unique<Row>(*this, k)); addAndMakeVisible(*rows.back()); }
    eq = std::make_unique<Eq>(*this); addAndMakeVisible(*eq); menu.ghost = true; addAndMakeVisible(menu); addChildComponent(addOut);
    menu.onClick = [this] { stripMenu(s, ins, [this] { ask("Insert umbenennen", str(s.p().inserts[(size_t)ins].name), [this, i = ins](juce::String t) { rename(s, i, t); }); }).showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&menu)); };
    addOut.onClick = [this] {
        juce::PopupMenu m; const auto& q = s.p(); for (int t = 0; t < (int)q.inserts.size(); t++) if (t != ins && !q.inserts[(size_t)ins].sends.count(t)) m.addItem(insertName(q, t), tk::ops::canRoute(q, ins, t), false, [this, t] { toggleRoute(s, ins, t); });
        m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&addOut));
    };
}
Pane::~Pane() = default;
juce::Component& Pane::row(int k) { return *rows[(size_t)k]; }
juce::Component& Pane::eqGraph() { return *eq; }
void Pane::setSlot(int k) { k = juce::jlimit(0, kSlots - 1, k); if (k == slot) return; rows[(size_t)slot]->repaint(); slot = k; rows[(size_t)slot]->repaint(); }
void Pane::sync(bool force) {
    const auto& q = s.p(); const int i = juce::jlimit(0, (int)q.inserts.size() - 1, s.ui.insert); const bool moved = i != ins; ins = i; const auto& m = q.inserts[(size_t)i];
    struct In { juce::String text; std::string colour, id; int kind, insert; };
    std::vector<In> in; for (auto& c : q.channels) if (c.insert == i) in.push_back({ str(c.name), c.color, c.id, 0, 0 });
    // audio clips that play through this insert, one chip per sample
    std::vector<std::pair<std::string, int>> clips; std::map<std::string, size_t> seen; for (auto& c : q.clips) if (c.type == tk::PClip::Audio && c.insert == i) { auto [it, fresh] = seen.emplace(c.sample, clips.size()); if (fresh) clips.push_back({ c.sample, 0 }); clips[it->second].second++; }
    for (auto& [id, n] : clips) { const auto sm = q.sample(id); in.push_back({ (sm ? str(sm->name) : str(id)) + (n > 1 ? " ×"_u + juce::String(n) : juce::String()), "#62a5c4", id, 1, 0 }); }
    for (int k = 0; k < (int)q.inserts.size(); k++) if (k != i && q.inserts[(size_t)k].sends.count(i)) in.push_back({ insertName(q, k), q.inserts[(size_t)k].color, {}, 2, k });
    juce::String n; n << i << '|' << str(m.name) << '|' << str(m.color) << '|' << (int)q.inserts.size(); for (auto& x : in) n << '|' << x.text << str(x.colour) << str(x.id); for (auto& [t, v] : m.sends) n << '>' << t << str(q.inserts[(size_t)t].name) << str(q.inserts[(size_t)t].color);
    for (auto& r : rows) r->sync(i);
    if (n != sig || force) {
        sig = n; chips.clear(); outs.clear(); eqKnobs.clear();
        for (int k = 0; k < 3; k++) { eqKnobs.push_back(std::make_unique<Knob>(s, eq->path(k), kBandName[k])); eqKnobs.back()->colour = bandColour(k); addAndMakeVisible(*eqKnobs.back()); }
        for (auto& x : in) {
            auto c = std::make_unique<Chip>(x.text, hex(x.colour), x.kind == 2); c->setTooltip(x.kind == 0 ? "Kanal auswählen"_u : x.kind == 1 ? "Audio-Clip als Quelle wählen"_u : "Insert auswählen"_u);
            c->onClick = [this, x] { juce::MessageManager::callAsync([&sn = s, x] { if (x.kind == 0) { sn.ui.channel = x.id; sn.uiChanged(); } else if (x.kind == 1) { sn.ui.source = { tk::PClip::Audio, x.id }; sn.uiChanged(); sn.openView("playlist"); } else select(sn, x.insert); }); };
            addAndMakeVisible(*c); chips.push_back(std::move(c));
        }
        if (i) for (auto& [t, v] : m.sends) { outs.push_back(std::make_unique<Out>(s, i, t)); addAndMakeVisible(*outs.back()); }
        addOut.setVisible(i > 0); layout(); repaint();
    } else { for (auto& k : eqKnobs) k->refresh(); for (auto& o : outs) o->level.refresh(); }
    if (moved) eq->repaint(); eq->sync();
}
void Pane::frame(const std::set<std::string>& automated) {
    for (auto& r : rows) { if (r->mix && automated.count(r->mix->path())) r->mix->refresh(); if (r->used && automated.count(r->onp)) r->sync(ins); }
    for (auto& k : eqKnobs) if (automated.count(k->path())) k->refresh(); for (auto& o : outs) if (automated.count(o->level.path())) o->level.refresh();
    for (int k = 0; k < 3; k++) if (automated.count(eq->path(k))) { eq->sync(); break; }
}
void Pane::analyse(float dt) { eq->analyse(dt); }
float Pane::spectrumDb(double hz) const { const int k = juce::jlimit(0, Eq::kCols - 1, (int)std::lround(std::log(hz / 20) / std::log(1000.0) * (Eq::kCols - 1))); return eq->col_[k]; }
void Pane::layout() {
    const int w = std::max(160, getWidth()); int y = kTopH; menu.setBounds(w - 30, 3, 26, 24);
    for (auto& r : rows) { r->setBounds(0, y, w, kRowH - 1); y += kRowH; } y += 8;
    eq->setBounds(9, y, w - 18, 84); y += 88; for (size_t k = 0; k < eqKnobs.size(); k++) eqKnobs[k]->setBounds(9 + (int)k * (w - 18) / 3, y, (w - 18) / 3, 44); y += 50;
    y += 20; int x = 9; if (chips.empty()) y += 22; else { for (auto& c : chips) { const int cw = std::min(w - 18, c->ideal()); if (x + cw > w - 9) { x = 9; y += 26; } c->setBounds(x, y, cw, 22); x += cw + 4; } y += 26; }
    y += 24; if (!ins) y += 22; else { if (outs.empty()) y += 36; for (auto& o : outs) { o->setBounds(9, y, w - 14, 28); y += 28; } addOut.setBounds(9, y + 3, std::min(w - 18, addOut.idealWidth()), 24); y += 30; }
    height = y + 8;
}
void Pane::resized() { layout(); }
void Pane::paint(juce::Graphics& g) {
    g.fillAll(col::panel); const auto& q = s.p(); if (ins >= (int)q.inserts.size()) return; const auto& m = q.inserts[(size_t)ins];
    g.setColour(hex(m.color)); g.fillRoundedRectangle(9, 10, 10, 10, 3); g.setColour(col::ink); g.setFont(font(13, true)); g.drawText(insertName(q, ins), 26, 0, getWidth() - 58, kTopH, juce::Justification::centredLeft, true);
    int y = eq->getBottom() + 54; g.setColour(col::ink2); g.setFont(font(12, true)); g.drawText("Eingänge"_u, 9, y, 120, 16, juce::Justification::centredLeft);
    if (chips.empty()) { g.setColour(col::ink3); g.setFont(font(12)); g.drawText("Kein Kanal geht hierher.", 9, y + 19, getWidth() - 18, 18, juce::Justification::centredLeft, true); }
    y = (chips.empty() ? y + 20 + 22 : chips.back()->getBottom() + 4) + 4; g.setColour(col::ink2); g.setFont(font(12, true)); g.drawText("Ausgänge"_u, 9, y, 120, 16, juce::Justification::centredLeft);
    g.setColour(col::ink3); g.setFont(font(12)); if (!ins) g.drawText("Direkt zum Audioausgang.", 9, y + 19, getWidth() - 18, 18, juce::Justification::centredLeft, true); else if (outs.empty()) g.drawFittedText("Kein Ziel – dieser Insert ist nicht zu hören (nur als Sidechain)."_u, 9, y + 19, getWidth() - 18, 32, juce::Justification::topLeft, 2);
}
} // namespace ui::mix
