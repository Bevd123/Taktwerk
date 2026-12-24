// Mixer: master pinned left, scrolling insert strips with meters and sends, effect pane for the selected insert. Web: js/views/mixer.js
#include "Mixer.h"
namespace ui::mix {
namespace {
constexpr int kStripW = 67, kMasterW = 78, kStep = kStripW + 1, kAddW = 44, kPaneW = 252;
constexpr float kLo = -60, kHi = 6;
float toDb(float v) { return v > 1e-6f ? 20 * std::log10(v) : -120.f; }
float meterY(float db, int h) { return 8 + (kHi - juce::jlimit(kLo, kHi, db)) / (kHi - kLo) * (float)(h - 10); }
/** dB scale and empty bars; part of the strip's cached picture */
void meterBack(juce::Graphics& g, int h) {
    g.setFont(cond(11)); float last = -99; for (int d : { 0, -6, -12, -20, -30, -40, -50 }) { const float y = meterY((float)d, h); if (std::abs(y - last) < 13) continue; last = y; g.setColour(d ? col::ink3 : col::ink2); g.drawText(juce::String(-d), 0, (int)std::lround(juce::jlimit(7.f, (float)h - 6, y)) - 7, 15, 14, juce::Justification::centredRight, false); }
    for (int x : { 18, 26 }) { g.setColour(col::well); g.fillRect(x, 0, 7, h); g.setColour(col::line2); g.fillRect((float)x, std::round(meterY(0, h)), 7.f, 1.f); }
    g.setColour(col::panel); g.fillRect(18, 0, 15, 5);
}
/** only the moving part of the peak meter */
struct MeterBar : juce::Component {
    float lin[4] = {}, drawn[4] = {}; bool clip = false, dim = false;
    MeterBar() { setInterceptsMouseClicks(false, false); }
    float pixel(float v) const { return std::round(meterY(toDb(v), getHeight()) * 2) / 2; }
    void set(float a, float b, float c, float d, bool cl) { const float in[4] = { a, b, c, d }; bool moved = cl != clip; for (int k = 0; k < 4; k++) { lin[k] = in[k]; moved |= pixel(in[k]) != drawn[k]; } clip = cl; if (moved) repaint(); }
    void paint(juce::Graphics& g) override {
        const int h = getHeight(); for (int k = 0; k < 4; k++) drawn[k] = pixel(lin[k]); const float l = drawn[0], r = drawn[1], pl = drawn[2], pr = drawn[3], bot = meterY(kLo, h); const float op = dim ? .5f : 1.f;
        if (l < bot || r < bot) { juce::ColourGradient grad(juce::Colour(0xff5f9ea3), 0, (float)h, col::acc, 0, 0, false); const auto at = [h](float d) { return (double)juce::jlimit(0.f, 1.f, 1 - meterY(d, h) / (float)h); }; grad.addColour(at(-12), col::cool); grad.addColour(at(-5), col::warn); grad.addColour(at(0), col::acc); grad.multiplyOpacity(op); g.setGradientFill(grad); if (l < bot) g.fillRect(18.f, l, 7.f, (float)h - l); if (r < bot) g.fillRect(26.f, r, 7.f, (float)h - r); }
        g.setColour(col::ink.withMultipliedAlpha(op)); if (pl < bot - 1) g.fillRect(18.f, pl, 7.f, 1.5f); if (pr < bot - 1) g.fillRect(26.f, pr, 7.f, 1.5f); if (clip) { g.setColour(col::acc); g.fillRect(18, 0, 15, 5); }
    }
};
/** knob from a shared picture; drawn by Kit once per position */
struct StampKnob : Knob {
    Stamps& st; StampKnob(Stamps& x, Session& s, const std::string& path) : Knob(s, path, ""), st(x) {}
    void paint(juce::Graphics& g) override { if (!valid) return; const int64_t zero = def.min < 0 && def.max > 0 ? std::llround(def.norm(0) * 100) : 0; st.draw(g, 1, std::llround(n * 200) * 1000 + zero * 2 + (automated ? 1 : 0), colour.getARGB(), getWidth(), getHeight(), [this](juce::Graphics& q) { Knob::paint(q); }); }
};
/** fader cap from a shared picture; the track is part of the strip */
struct StampFader : Fader {
    Stamps& st; bool dim = false; StampFader(Stamps& x, Session& s, const std::string& path) : Fader(s, path), st(x) {}
    void paint(juce::Graphics& g) override {
        if (!valid) return; const int w = getWidth(), h = getHeight(); travel = std::max(40.f, (float)h - 26); const int y = juce::roundToInt((float)h - 26 - n * ((float)h - 26)); g.saveState(); g.setOrigin(0, y);
        st.draw(g, 2, automated ? 1 : 0, 0, w, 26, [this, w](juce::Graphics& q) { const juce::Rectangle<float> cap(0, 0, (float)std::min(w, 24), 26); q.setGradientFill(juce::ColourGradient(juce::Colour(0xff6a626d), cap.getTopLeft(), juce::Colour(0xff3d3840), cap.getBottomLeft(), false)); q.fillRoundedRectangle(cap, 3); q.setColour(automated ? col::acc : col::ink); q.fillRect(2.f, 12.25f, cap.getWidth() - 4, 1.5f); }, dim ? .5f : 1.f);
        g.restoreState();
    }
};
}
void Stamps::draw(juce::Graphics& g, int kind, int64_t look, uint32_t colour, int w, int h, const std::function<void(juce::Graphics&)>& paint, float opacity) {
    if (w <= 0 || h <= 0) return; const float z = g.getInternalContext().getPhysicalPixelScaleFactor(); if (images.size() > 3000) images.clear();
    auto& im = images[{ kind, look, colour, w, h, (int)std::lround(z * 100) }];
    if (!im.isValid()) { im = juce::Image(juce::Image::ARGB, (int)std::ceil((float)w * z), (int)std::ceil((float)h * z), true); juce::Graphics q(im); q.addTransform(juce::AffineTransform::scale(z)); paint(q); }
    g.setOpacity(opacity); if (std::abs(z - 1) < .001f) g.drawImageAt(im, 0, 0); else g.drawImageTransformed(im, juce::AffineTransform::scale(1 / z));
}
/* ---- crossfader ---- */
CrossFader::CrossFader(Session& x) : s(x) { setTitle("Crossfader"); setMouseCursor(juce::MouseCursor::LeftRightResizeCursor); }
float CrossFader::travel() const { return std::max(20.f, (float)getWidth() - 2 * 70 - 18); }
void CrossFader::sync() {
    const auto& p = s.p(); juce::StringArray l, r; for (auto& m : p.inserts) if (m.xside) (m.xside == 1 ? l : r).add(str(m.name));
    const float v = s.shown("xfade"); const bool au = std::abs(v - s.value("xfade")) > 1e-6f; const auto na = l.isEmpty() ? juce::String() : l.joinIntoString(", "), nb = r.isEmpty() ? juce::String() : r.joinIntoString(", ");
    if (std::abs(v - shown) < 1e-4f && au == automated && na == a && nb == b) return; shown = v; automated = au; a = na; b = nb; repaint();
}
void CrossFader::paint(juce::Graphics& g) {
    const float w = (float)getWidth(), h = (float)getHeight(), x0 = 79, len = travel(), cy = h / 2; g.fillAll(col::panel);
    g.setFont(cond(13, true)); g.setColour(col::cool); g.drawText("A", 4, 0, 12, (int)h, juce::Justification::centred); g.setColour(col::warn); g.drawText("B", (int)w - 16, 0, 12, (int)h, juce::Justification::centred);
    g.setFont(cond(12)); g.setColour(a.isEmpty() ? col::ink3 : col::ink2); g.drawText(a.isEmpty() ? juce::String::fromUTF8("–") : a, 18, 0, 50, (int)h, juce::Justification::centredLeft, true); g.setColour(b.isEmpty() ? col::ink3 : col::ink2); g.drawText(b.isEmpty() ? juce::String::fromUTF8("–") : b, (int)w - 68, 0, 50, (int)h, juce::Justification::centredRight, true);
    g.setColour(col::well); g.fillRoundedRectangle(x0 - 9, cy - 3, len + 18, 6, 3); g.setColour(col::ink3); g.fillRect(x0 + len / 2 - .5f, cy - 11, 1.f, 22.f);
    const juce::Rectangle<float> cap(x0 + shown * len - 9, cy - 13, 18, 26); g.setGradientFill(juce::ColourGradient(juce::Colour(0xff6a626d), cap.getTopLeft(), juce::Colour(0xff3d3840), cap.getTopRight(), false)); g.fillRoundedRectangle(cap, 3); g.setColour(automated ? col::acc : col::ink); g.fillRect(cap.getCentreX() - .75f, cap.getY() + 3, 1.5f, cap.getHeight() - 6);
}
void CrossFader::put(float v, Session::Gesture* gesture) { v = juce::jlimit(0.f, 1.f, v); if (std::abs(v - .5f) < .025f) v = .5f; if (v != s.value("xfade")) s.setValue("xfade", v, gesture); sync(); const float u = s.value("xfade"); s.hint(u == .5f ? juce::String("Crossfader: Mitte") : "Crossfader: " + juce::String(juce::roundToInt(std::abs(u - .5f) * 200)) + " % " + (u < .5f ? "A" : "B")); }
juce::PopupMenu CrossFader::menu() { Menu m; m.head("Crossfader").item("Mitte", [this] { put(.5f, nullptr); }, true, false, "Doppelklick").sep(); paramMenu(m.m, s, "xfade"); return m.m; }
void CrossFader::mouseDown(const juce::MouseEvent& e) { if (e.mods.isPopupMenu()) { menu().showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this)); return; } g = s.gesture("Crossfader"); drag = s.value("xfade"); lastX = e.position.x; }
void CrossFader::mouseDrag(const juce::MouseEvent& e) { if (!g) return; drag = juce::jlimit(0.f, 1.f, drag + (e.position.x - lastX) / travel() * (e.mods.isShiftDown() ? .12f : 1.f)); lastX = e.position.x; put(drag, g.get()); }
void CrossFader::mouseUp(const juce::MouseEvent&) { g.reset(); }
void CrossFader::mouseDoubleClick(const juce::MouseEvent& e) { if (e.mods.isPopupMenu()) return; g.reset(); put(.5f, nullptr); }
void CrossFader::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) { const float d = (std::abs(w.deltaX) > std::abs(w.deltaY) ? w.deltaX : w.deltaY) > 0 ? 1.f : -1.f; const float v = s.value("xfade"), step = e.mods.isShiftDown() ? .01f : .06f; put(v + d * step, nullptr); }
/* ---- one insert ---- */
struct MixerView::Strip : juce::Component, juce::DragAndDropTarget, juce::SettableTooltipClient {
    MixerView& v; Session& s; const int i;
    Led led; Tile solo, route, read, side; MeterBar meter; std::unique_ptr<StampFader> vol; std::unique_ptr<Knob> pan, width, send; std::vector<std::unique_ptr<Knob>> eq; juce::Image layer; float layerZ = 0; int xside = 0; std::unique_ptr<juce::TextEditor> edit;
    struct Picker : juce::MouseListener { Strip& t; explicit Picker(Strip& x) : t(x) {} void mouseDown(const juce::MouseEvent& e) override { auto* c = e.eventComponent; if (c != &t && c != &t.route && c != &t.side && c != t.send.get()) select(t.s, t.i); } } picker { *this };
    juce::String sig, name, dbText; juce::Colour colour, bg = col::panel; std::string onp; int slots[kSlots] = {}; bool sendRow = false, led_ = true, cur = false, off = false, dest = false, on = false, bad = false, isSolo = false, over = false, stale = true; int sendFrom = -1; float readMax = -1; bool compact = false, sends = true; juce::String editFor; /* the insert list the name field was opened on */
    Strip(MixerView& view, int n) : v(view), s(view.s), i(n) {
        setOpaque(true); onp = onPath(n); setTitle(n ? "Insert " + juce::String(n) : juce::String("Master"));
        const auto p = [n](const char* k) { return "mx/" + std::to_string(n) + "/" + k; };
        vol = std::make_unique<StampFader>(v.stamps, s, p("vol")); pan = std::make_unique<StampKnob>(v.stamps, s, p("pan")); width = std::make_unique<StampKnob>(v.stamps, s, p("width")); width->colour = hex(tk::ops::kPalette[7]);
        for (const char* k : { "eqL", "eqM", "eqH" }) { eq.push_back(std::make_unique<StampKnob>(v.stamps, s, p(k))); eq.back()->colour = hex(tk::ops::kPalette[1]); addAndMakeVisible(*eq.back()); }
        led.setTooltip("Stumm (Rechtsklick: nur diesen hören)"_u); led.click = [this] { mute(s, i); }; led.alt = [this] { mix::solo(s, i, true); };
        solo.setTooltip("Solo"); solo.click = [this] { mix::solo(s, i); }; solo.alt = [this] { mix::solo(s, i, true); };
        solo.draw = [this](juce::Graphics& g, juce::Rectangle<float> r, bool over_) { v.stamps.draw(g, 3, (isSolo ? 2 : 0) + (over_ ? 1 : 0), 0, (int)r.getWidth(), (int)r.getHeight(), [this, r, over_](juce::Graphics& q) { const auto a = r.reduced(0, 1); q.setColour(isSolo ? col::warn : over_ ? col::btnHi : col::btn); q.fillRoundedRectangle(a, 3); q.setColour(isSolo ? col::accInk : col::ink2); q.setFont(cond(12, true)); q.drawText("S", a, juce::Justification::centred); }); };
        side.click = [this] { cycleSide(s, i); };
        side.draw = [this](juce::Graphics& g, juce::Rectangle<float> r, bool over_) { v.stamps.draw(g, 6, xside * 2 + (over_ ? 1 : 0), 0, (int)r.getWidth(), (int)r.getHeight(), [this, r, over_](juce::Graphics& q) { q.setColour(xside == 1 ? col::cool : xside == 2 ? col::warn : over_ ? col::btnHi : col::well); q.fillRoundedRectangle(r, 3); q.setColour(xside ? col::accInk : over_ ? col::ink : col::ink3); q.setFont(cond(xside ? 12 : 11, true)); q.drawText(xside == 1 ? "A" : xside == 2 ? "B" : "AB", r, juce::Justification::centred, false); }); };
        read.setTooltip("Spitzenpegel – Klick setzt zurück"_u); read.click = [this] { v.resetPeaks(); };
        read.draw = [this](juce::Graphics& g, juce::Rectangle<float> r, bool) { const auto c = readMax > 1.0058f ? col::acc : col::ink3; v.stamps.draw(g, 4, dbText.hashCode64(), c.getARGB(), (int)r.getWidth(), (int)r.getHeight(), [this, r, c](juce::Graphics& q) { q.setColour(c); q.setFont(cond(12)); q.drawText(dbText, r, juce::Justification::centredRight, false); }); };
        route.click = [this] { toggleRoute(s, s.ui.insert, i); };
        route.draw = [this](juce::Graphics& g, juce::Rectangle<float> r, bool over_) { v.stamps.draw(g, 5, (on ? 4 : 0) + (bad ? 2 : 0) + (over_ ? 1 : 0), 0, (int)r.getWidth(), (int)r.getHeight(), [this, r, over_](juce::Graphics& q) { q.setColour(on ? col::green : over_ ? col::btnHi : col::well); q.fillRoundedRectangle(r, 3); icon(q, "up", r.withSizeKeepingCentre(14, 14), on ? col::accInk : (over_ ? col::ink : col::ink3).withMultipliedAlpha(bad ? .35f : 1.f)); }); };
        for (juce::Component* c : std::initializer_list<juce::Component*> { pan.get(), width.get(), &led, &solo, &read, &meter, vol.get() }) addAndMakeVisible(c); addChildComponent(route); if (n) addChildComponent(side);
        addMouseListener(&picker, true); setMeter({}); 
    }
    ~Strip() override { removeMouseListener(&picker); }
    std::string sendPath() const { return "mx/" + std::to_string(sendFrom) + "/send/" + std::to_string(i); }
    void setMeter(const Meter& m) {
        meter.set(m.l, m.r, m.pl, m.pr, m.clip);
        const float x = m.max; if (x == readMax) return; readMax = x; const float d = toDb(x); const auto t = d < -59 ? juce::String::fromUTF8("–∞") : (d > 0 ? "+" : "") + juce::String(d, d <= -10 ? 0 : 1).replaceCharacter('.', ','); dbText = t; read.repaint();
    }
    /** structure and looks; cheap if nothing changed */
    void sync() {
        const auto& q = s.p(); const auto& m = q.inserts[(size_t)i]; const int sel = juce::jlimit(0, (int)q.inserts.size() - 1, s.ui.insert); const auto& src = q.inserts[(size_t)sel];
        const bool rt = sel != i && sel > 0, non = rt && src.sends.count(i), nbad = rt && !non && !tk::ops::canRoute(q, sel, i), anySolo = std::any_of(q.inserts.begin(), q.inserts.end(), [](const tk::PInsert& x) { return x.solo; });
        const bool heard = s.shown(onp) >= .5f, ncur = sel == i, noff = i > 0 && (!heard || (anySolo && !m.solo)), isDest = src.sends.count(i) > 0;
        juce::String n; n << str(m.name) << '|' << str(m.color) << '|' << m.xside << (int)heard << (int)m.solo << (int)noff << (int)ncur << (int)isDest << '|' << (rt ? sel : -1) << (int)non << (int)nbad; juce::StringArray names; int st[kSlots] = {};
        for (int k = 0; k < kSlots && k < (int)m.fx.size(); k++) if (const auto& f = m.fx[(size_t)k]; !f.type.empty()) { st[k] = f.on ? 2 : 1; const auto* d = s.effect(f.type); names.add(d ? str(d->name) : str(f.type)); }
        for (int k = 0; k < kSlots; k++) n << st[k];
        if (n != sig) {
            sig = n; name = str(m.name); colour = hex(m.color); cur = ncur; off = noff; dest = isDest; on = non; bad = nbad; isSolo = m.solo; std::copy(st, st + kSlots, slots);
            bg = cur ? col::btn : i ? col::panel : col::panel2; layer = {}; led.set(heard); led_ = heard; meter.dim = vol->dim = off; meter.repaint(); vol->repaint(); xside = m.xside; side.repaint(); side.setTooltip(xside == 1 ? "Crossfader: Seite A (Klick: B)"_u : xside == 2 ? "Crossfader: Seite B (Klick: keine)"_u : "Crossfader: keine Seite (Klick: A)"_u);
            setTooltip(insertName(q, i) + "\n" + (names.isEmpty() ? juce::String("Keine Effekte") : names.joinIntoString(", ")));
            route.setTooltip(non ? "Routing "_u + str(src.name) + " → "_u + name + " trennen"_u : str(src.name) + " hierher leiten"_u); sendRow = rt; route.setVisible(sends && rt); solo.repaint(); route.repaint(); repaint();
        }
        sendFrom = rt && non ? sel : -1;
        if (sendFrom < 0) { if (send) { send.reset(); resized(); } }
        else if (!send || send->path() != sendPath()) { send = std::make_unique<StampKnob>(v.stamps, s, sendPath()); send->colour = col::green; addAndMakeVisible(*send); resized(); }
        refresh(); stale = false;
    }
    void refresh() { vol->refresh(); pan->refresh(); width->refresh(); if (send) send->refresh(); for (auto& k : eq) k->refresh(); }
    void frame(const std::set<std::string>& a) { if (a.count(onp) && (s.shown(onp) >= .5f) != led_) sync(); auto one = [&a](Knob* k) { if (k && a.count(k->path())) k->refresh(); }; if (a.count(vol->path())) vol->refresh(); one(pan.get()); one(width.get()); one(send.get()); for (auto& k : eq) one(k.get()); }
    juce::Rectangle<int> nameArea() const { return { 3, compact ? 7 : 21, getWidth() - 6, 20 }; }
    /** which inserts there are and in which order, as far as it can be told: inserts have no id */
    juce::String listKey() const { const auto& q = s.p(); juce::String k; for (auto& m : q.inserts) { k << str(m.name) << '|' << str(m.color); for (auto& f : m.fx) k << str(f.id); for (auto& x : m.sends) k << '>' << x.first; k << '\n'; } for (auto& c : q.channels) k << c.insert << ','; return k; }
    void dropStaleRename() { if (edit && listKey() != editFor) edit.reset(); }
    void resized() override {
        const int w = getWidth(), h = getHeight(), c = w / 2;
        // as the strip gets lower: EQ knobs go first, then pan and width, sends, the number row, at last mute and solo. The fader stays usable
        const bool tall = h > 455, knobs = h >= 190, buttons = h >= 112; sends = h >= 162; compact = h < 136; int y = compact ? 29 : 45;
        for (int k = 0; k < 3; k++) { eq[(size_t)k]->setVisible(tall); eq[(size_t)k]->setBounds(c - 31 + k * 21, y, 20, 22); } if (tall) y += 26;
        pan->setVisible(knobs); width->setVisible(knobs); pan->setBounds(c - 28, y, 24, 24); width->setBounds(c + 4, y, 24, 24); if (knobs) y += 28;
        for (juce::Component* b : std::initializer_list<juce::Component*> { &led, &solo, &read }) b->setVisible(buttons);
        led.setBounds(3, y, 18, 18); solo.setBounds(22, y, 17, 18); read.setBounds(39, y, w - 42, 18); if (buttons) y += 22;
        const int foot = sends ? 31 : 5, fh = std::max(20, h - y - foot); const int x = c - (22 + 3 + 34) / 2; vol->setBounds(x, y, 22, fh); meter.setBounds(x + 25, y, 34, fh);
        const int sy = h - 31; side.setVisible(i > 0 && sends); side.setBounds(3, sy + 4, 18, 18); route.setBounds(!i ? (send ? c - 26 : c - 12) : 23, sy + 2, 22, 22); if (send) { send->setVisible(sends); send->setBounds(i ? w - 22 : c + 3, sy + 2, 22, 22); } route.setVisible(sends && sendRow); layer = {};
        if (edit) edit->setBounds(nameArea());
    }
    /** everything that only changes with the insert itself */
    void still(juce::Graphics& g) {
        const int w = getWidth(), h = getHeight(); g.fillAll(bg); g.setColour(colour); g.fillRect(0, 0, w, 4);
        g.setColour(cur ? col::ink : col::ink3); g.setFont(cond(12, true)); if (!compact) g.drawText(i ? juce::String(i) : juce::String("M"), 5, 5, 24, 14, juce::Justification::centredLeft);
        for (int k = 0; k < kSlots && !compact; k++) { g.setColour(slots[k] == 2 ? col::cool : slots[k] == 1 ? col::ink3 : col::well); g.fillRect(w - 5 - 26 + (k % 4) * 7, 6 + (k / 4) * 7, 5, 5); }
        const auto n = nameArea().toFloat(); g.setColour(col::well.interpolatedWith(colour, .28f)); g.fillRoundedRectangle(n, 3); g.setColour(col::ink.withMultipliedAlpha(off ? .5f : 1.f)); g.setFont(cond(12, cur)); g.drawFittedText(name, nameArea().reduced(3, 0), juce::Justification::centred, 1, .85f);
        if (!sendRow && sends && (cur || !i)) { g.setColour(cur ? col::ink2 : col::ink3); g.setFont(cond(12)); g.drawText(!i ? "Ausgang" : "gewählt"_u, i ? 20 : 0, h - 29, i ? w - 20 : w, 22, juce::Justification::centred); }
        if (dest) { g.setColour(col::green.withAlpha(.8f)); g.fillRect(3, h - 3, w - 6, 3); }
        const auto f = vol->getBounds().toFloat(); g.setColour(col::well); g.fillRoundedRectangle(f.getCentreX() - 2, f.getY() + 4, 4, f.getHeight() - 8, 2);
        g.saveState(); g.setOrigin(meter.getPosition()); meterBack(g, meter.getHeight()); g.restoreState();
    }
    void paint(juce::Graphics& g) override {
        const float z = g.getInternalContext().getPhysicalPixelScaleFactor();
        if (!layer.isValid() || z != layerZ) { layerZ = z; layer = juce::Image(juce::Image::RGB, std::max(1, (int)std::ceil((float)getWidth() * z)), std::max(1, (int)std::ceil((float)getHeight() * z)), false); juce::Graphics q(layer); q.addTransform(juce::AffineTransform::scale(z)); still(q); }
        if (std::abs(z - 1) < .001f) g.drawImageAt(layer, 0, 0); else g.drawImageTransformed(layer, juce::AffineTransform::scale(1 / z));
        if (over) { g.setColour(col::acc); g.drawRect(getLocalBounds(), 2); }
    }
    void showMenu() { select(s, i); stripMenu(s, i, [safe = juce::Component::SafePointer<Strip>(this)] { if (safe) safe->startRename(); }).showMenuAsync(juce::PopupMenu::Options()); }
    void mouseDown(const juce::MouseEvent& e) override { select(s, i); if (e.mods.isPopupMenu()) showMenu(); }
    void mouseDoubleClick(const juce::MouseEvent& e) override { if (!e.mods.isPopupMenu() && e.y < 45) startRename(); }
    void mouseDrag(const juce::MouseEvent& e) override { if (e.mods.isMiddleButtonDown()) v.pan(e); }
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& w) override { v.wheel(w); }
    void startRename() {
        editFor = listKey();
        edit = std::make_unique<juce::TextEditor>(); edit->setFont(cond(12)); edit->setIndents(2, 1); edit->setJustification(juce::Justification::centred); edit->setText(name, false); edit->setInputRestrictions(40); addAndMakeVisible(*edit); edit->setBounds(nameArea()); edit->selectAll();
        const auto end = [safe = juce::Component::SafePointer<Strip>(this)](bool ok) { juce::MessageManager::callAsync([safe, ok] { if (!safe || !safe->edit) return; const auto t = safe->edit->getText(); safe->edit.reset(); if (ok) rename(safe->s, safe->i, t); }); };
        edit->onReturnKey = [end] { end(true); }; edit->onFocusLost = [end] { end(true); }; edit->onEscapeKey = [end] { end(false); }; if (isShowing()) edit->grabKeyboardFocus();
    }
    bool isInterestedInDragSource(const SourceDetails& d) override { return wantsDrop(d.description, false); }
    void itemDragEnter(const SourceDetails&) override { over = true; repaint(); } void itemDragExit(const SourceDetails&) override { over = false; repaint(); }
    void itemDropped(const SourceDetails& d) override { over = false; repaint(); const auto m = juce::ModifierKeys::getCurrentModifiers(); drop(s, d.description, i, -1, m.isCtrlDown() || m.isAltDown()); }
};
struct MixerView::Content : juce::Component {
    MixerView& v; std::vector<std::unique_ptr<Strip>> list; Btn add;
    explicit Content(MixerView& x) : v(x), add("plus", "", "Insert hinzufügen"_u, [&s = x.s] { addInsert(s); }) { add.ghost = true; addAndMakeVisible(add); }
    void paint(juce::Graphics& g) override { g.fillAll(col::well); }
    void mouseDrag(const juce::MouseEvent& e) override { if (e.mods.isMiddleButtonDown()) v.pan(e); }
    void mouseDown(const juce::MouseEvent&) override {}
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& w) override { v.wheel(w); }
};
struct MixerView::Scroller : juce::Viewport {
    std::function<void()> moved; void visibleAreaChanged(const juce::Rectangle<int>&) override { if (moved) moved(); }
};
struct MixerView::Head : juce::Component {
    Btn add, fx, ab;
    Head(Session& s, std::function<void()> toggle, std::function<void()> fader) : add("plus", "Insert", "Insert hinzufügen"_u, [&s] { addInsert(s); }), fx("fx", "Effekte", "Effekte und Routing zeigen", std::move(toggle)), ab(nullptr, "A/B", "Crossfader zeigen", std::move(fader)) { add.ghost = true; addAndMakeVisible(add); addChildComponent(fx); addChildComponent(ab); }
    void resized() override { auto r = getLocalBounds(); for (Btn* b : { &add, &fx, &ab }) if (b->isVisible()) { b->setBounds(r.removeFromRight(std::min(b->idealWidth(), r.getWidth()))); r.removeFromRight(4); } }
};
MixerView::MixerView(Session& x) : View(x) {
    setName("Mixer"); setOpaque(true);
    head = std::make_unique<Head>(s, [this] { showPane = !showPane; head->fx.setToggleState(showPane, juce::dontSendNotification); resized(); }, [this] { showFader = !showFader; head->ab.setToggleState(showFader, juce::dontSendNotification); resized(); });
    xfader = std::make_unique<CrossFader>(s); addAndMakeVisible(*xfader); xfader->setOpaque(true);
    content = std::make_unique<Content>(*this); scroll = std::make_unique<Scroller>(); scroll->setViewedComponent(content.get(), false); scroll->setScrollBarsShown(false, true); scroll->setScrollBarThickness(10); scroll->setOpaque(true); scroll->moved = [this] { showVisible(); }; addAndMakeVisible(*scroll);
    pane = std::make_unique<Pane>(s); pane->setOpaque(true); pane->setBufferedToImage(true); paneScroll.setOpaque(true); paneScroll.setViewedComponent(pane.get(), false); paneScroll.setScrollBarsShown(true, false); paneScroll.setScrollBarThickness(9); addAndMakeVisible(paneScroll);
    sync();
}
void MixerView::dropPictures() { stamps.clear(); master->layer = {}; for (auto& x : content->list) x->layer = {}; pane->setBufferedToImage(false); pane->setBufferedToImage(true); }
MixerView::~MixerView() { scroll->moved = nullptr; }
juce::Component* MixerView::header() { return head.get(); }
juce::Component& MixerView::strip(int i) { return i ? *content->list[(size_t)i - 1] : *master; }
juce::Viewport& MixerView::scroller() { return *scroll; }
int MixerView::strips() const { return (int)content->list.size() + (master ? 1 : 0); }
float MixerView::level(int i) const { return i < (int)meters.size() ? std::max(meters[(size_t)i].l, meters[(size_t)i].r) : 0; }
float MixerView::held(int i) const { return i < (int)meters.size() ? std::max(meters[(size_t)i].pl, meters[(size_t)i].pr) : 0; }
bool MixerView::clipped(int i) const { return i < (int)meters.size() && meters[(size_t)i].clip; }
void MixerView::renameUi(int i) { static_cast<Strip&>(strip(i)).startRename(); }
void MixerView::resetPeaks() { for (size_t i = 0; i < meters.size(); i++) { meters[i].max = 0; meters[i].clip = false; } if (master) master->setMeter(meters[0]); for (auto& t : content->list) t->setMeter(meters[(size_t)t->i]); }
void MixerView::pan(const juce::MouseEvent& e) { const auto p = e.getEventRelativeTo(this); if (!panning || e.mouseDownTime != panTime) { panning = true; panTime = e.mouseDownTime; panFrom = scroll->getViewPositionX() + p.getDistanceFromDragStartX(); } scroll->setViewPosition(panFrom - p.getDistanceFromDragStartX(), 0); }
void MixerView::wheel(const juce::MouseWheelDetails& w) { const float d = std::abs(w.deltaX) > std::abs(w.deltaY) ? w.deltaX : w.deltaY; scroll->setViewPosition(scroll->getViewPositionX() - juce::roundToInt(d * 300), 0); }
void MixerView::rebuild() {
    const int n = (int)s.p().inserts.size(); meters.resize((size_t)n); if (!master) { master = std::make_unique<Strip>(*this, 0); addAndMakeVisible(*master); }
    bool changed_ = false; while ((int)content->list.size() > n - 1) { content->list.pop_back(); changed_ = true; } while ((int)content->list.size() < n - 1) { content->list.push_back(std::make_unique<Strip>(*this, (int)content->list.size() + 1)); content->addAndMakeVisible(*content->list.back()); changed_ = true; }
    if (changed_ || content->getWidth() == 0) layoutStrips();
}
void MixerView::layoutStrips() {
    const int n = (int)content->list.size(), w = n * kStep + kAddW, h = std::max(0, scroll->getHeight() - (w > scroll->getWidth() ? scroll->getScrollBarThickness() : 0));
    content->setSize(std::max(w, scroll->getWidth()), h); content->setOpaque(true); for (int k = 0; k < n; k++) content->list[(size_t)k]->setBounds(k * kStep, 0, kStripW, h); content->add.setBounds(n * kStep + 6, h / 2 - 16, 32, 32);
    if (master) master->setBounds(0, scroll->getY(), kMasterW, h);
}
/** update the strips that can be seen; the others when they scroll in */
void MixerView::showVisible() {
    if (!master) return; const auto a = scroll->getViewArea();
    for (auto& t : content->list) if (t->getRight() > a.getX() && t->getX() < a.getRight() && t->stale) { t->sync(); t->setMeter(meters[(size_t)t->i]); }
}
void MixerView::sync() {
    rebuild(); const int sel = juce::jlimit(0, (int)s.p().inserts.size() - 1, s.ui.insert);
    for (auto& t : content->list) t->stale = true; master->sync(); showVisible(); xfader->sync();
    pane->sync(); if (paneScroll.getWidth() > 0) pane->setSize(paneScroll.getWidth() - (pane->contentHeight() > paneScroll.getHeight() ? paneScroll.getScrollBarThickness() : 0), std::max(pane->contentHeight(), paneScroll.getHeight()));
    if (sel != lastSel) { lastSel = sel; pane->setSlot(0); reveal(sel); }
}
void MixerView::reveal(int i) {
    if (i <= 0 || i > (int)content->list.size()) return; const int x = (i - 1) * kStep, w = scroll->getViewWidth(), at = scroll->getViewPositionX(); if (w <= 0) return;
    if (x < at) scroll->setViewPosition(x, 0); else if (x + kStripW > at + w) scroll->setViewPosition(x + kStripW - w, 0);
}
void MixerView::changed(uint32_t what) {
    if (master) { master->dropStaleRename(); for (auto& t : content->list) t->dropStaleRename(); }
    if (what & (Playlist | Autos | Whole)) { automated.clear(); const auto& q = s.p(); for (auto& c : q.clips) if (c.type == tk::PClip::Auto && !c.mute && c.ref >= 0 && c.ref < (int)q.autos.size()) automated.insert(q.autos[(size_t)c.ref].target); }
    if (!isVisible()) return;
    if (what & (Mixer | Channels | Params | Whole | State | Transport | Samples)) sync();
    else if (what & (Playlist | Autos)) { if (master) { master->refresh(); for (auto& t : content->list) t->stale = true; showVisible(); } pane->sync(); }
}
void MixerView::visibilityChanged() { if (isVisible() && master) changed(~0u); }
void MixerView::frame(double, bool playing) {
    const double now = juce::Time::getMillisecondCounterHiRes(), gap = now - lastFrame; lastFrame = now; const bool fresh = gap > 500; const float dt = (float)std::min(200.0, gap);
    if (auto* e = s.engine()) {
        const float fall = std::pow(.1f, dt / 550), drop = std::pow(.1f, dt / 900);
        for (size_t i = 0; i < meters.size(); i++) {
            auto p = e->peak((int)i); auto& m = meters[i]; if (fresh) { p = { 0, 0 }; m.l = m.r = m.pl = m.pr = 0; }   // what piled up while hidden is not "now"
            auto side = [&](float in, float& level, float& hold, double& since) { level = std::max(in, level * fall); if (level < 1e-5f) level = 0; if (in >= hold) { hold = in; since = now; } else if (now - since > 1200) hold *= drop; if (hold < 1e-5f) hold = 0; };
            side(p.l, m.l, m.pl, m.hl); side(p.r, m.r, m.pr, m.hr); const float a = std::max(p.l, p.r); if (a > m.max) m.max = a; if (a > 1.0058f) m.clip = true;   // +0.05 dB
        }
    }
    if (!master || meters.empty()) return; master->setMeter(meters[0]); const auto a = scroll->getViewArea();
    const int from = std::max(0, a.getX() / kStep), to = std::min((int)content->list.size(), a.getRight() / kStep + 1);
    for (int k = from; k < to; k++) content->list[(size_t)k]->setMeter(meters[(size_t)k + 1]);
    if (paneScroll.isVisible() && paneScroll.getViewArea().intersects(pane->eqGraph().getBounds())) pane->analyse(fresh ? 16.f : dt);
    if (playing && s.ui.song && !automated.empty()) { if (automated.count("xfade")) xfader->sync(); master->frame(automated); for (int k = from; k < to; k++) content->list[(size_t)k]->frame(automated); pane->frame(automated); }
}
void MixerView::resized() {
    auto r = getLocalBounds(); narrow = r.getWidth() < 600; head->fx.setVisible(narrow); const bool low = r.getHeight() < 430, shown = !narrow || showPane; paneScroll.setVisible(shown);
    juce::Rectangle<int> side;
    if (!narrow) side = r.removeFromRight(kPaneW); else if (shown) side = low ? r.removeFromRight(std::min(240, r.getWidth() * 62 / 100)) : r.removeFromBottom(std::min(r.getHeight() * 56 / 100, std::max(0, r.getHeight() - 236)));
    if (shown) { if (narrow && !low) side.removeFromTop(2); else side.removeFromLeft(2); paneScroll.setBounds(side); }
    const bool shortH = getHeight() < 330; head->ab.setVisible(shortH); head->resized(); const bool xr = !shortH || showFader; xfader->setVisible(xr); if (xr) { xfader->setBounds(r.removeFromBottom(34)); r.removeFromBottom(2); }
    const bool mr = r.getWidth() > kMasterW + 40; r.removeFromLeft(mr ? kMasterW + 3 : 0); scroll->setBounds(r); if (master) master->setVisible(mr);
    layoutStrips(); sync(); layoutStrips(); reveal(s.ui.insert); showVisible();
}
void MixerView::paint(juce::Graphics& g) { g.fillAll(juce::Colour(col::well)); }
bool MixerView::key(const juce::KeyPress& k) {
    const auto m = k.getModifiers(); if (m.isCommandDown() || m.isCtrlDown() || m.isAltDown()) return false; const int c = k.getKeyCode(), n = (int)s.p().inserts.size(), sel = juce::jlimit(0, n - 1, s.ui.insert);
    if (c == juce::KeyPress::leftKey || c == juce::KeyPress::rightKey) { const int t = juce::jlimit(0, n - 1, sel + (c == juce::KeyPress::leftKey ? -1 : 1)); select(s, t); reveal(t); }
    else if (c == juce::KeyPress::upKey || c == juce::KeyPress::downKey) pane->setSlot(pane->slot + (c == juce::KeyPress::upKey ? -1 : 1));
    else if (c == juce::KeyPress::returnKey) { const auto& f = s.p().inserts[(size_t)sel].fx; if (pane->slot < (int)f.size() && !f[(size_t)pane->slot].type.empty()) openFx(s, sel, pane->slot); else slotMenu(s, sel, pane->slot).showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&pane->row(pane->slot))); }
    else if (c == juce::KeyPress::deleteKey || c == juce::KeyPress::backspaceKey) removeSlot(s, sel, pane->slot);
    else if (c == 'M') mute(s, sel); else if (c == 'S') solo(s, sel); else return false;
    return true;
}
} // namespace ui::mix
namespace ui { std::unique_ptr<View> makeMixer(Session& s) { return std::make_unique<mix::MixerView>(s); } }
