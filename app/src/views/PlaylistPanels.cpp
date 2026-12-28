// The clip source picker and the small panels: audio clip properties, curve shapes, value range.
#include "views/PlaylistParts.h"
#include "tk/sampletools.h"
#include <cmath>

namespace ui {
using tk::PClip; using tk::Project;

/* ---------- source picker ---------- */
PlaylistView::Sources::Sources(PlaylistView& x) : v(x), add("plus", "", "Neu", [this] { addNew(); }) {
    const std::pair<const char*, const char*> t[] = { { "piano", "Patterns" }, { "wave", "Audio" }, { "auto", "Automation" } };
    for (int i = 0; i < 3; i++) { tabs.push_back(std::make_unique<Btn>(t[i].first, "", t[i].second, [this, i] { v.tab = i; scroll = 0; refresh(); })); tabs.back()->ghost = true; tabs.back()->onColour = col::btnHi; addAndMakeVisible(*tabs.back()); }
    add.ghost = true; addAndMakeVisible(add);
}
std::vector<PlaylistView::Sources::Item> PlaylistView::Sources::items() const {
    const auto& p = v.s.p(); std::vector<Item> out;
    if (v.tab == (int)PClip::Pattern) for (const auto& q : p.patterns) out.push_back({ PClip::Pattern, q.id, str(q.name), hex(q.color, col::ink3) });
    else if (v.tab == (int)PClip::Auto) for (const auto& a : p.autos) out.push_back({ PClip::Auto, a.id, str(a.name), hex(a.color, col::ink3) });
    else {
        std::set<std::string> ids; for (const auto& [id, q] : p.samples) ids.insert(id); for (const auto& c : p.clips) if (c.type == PClip::Audio) ids.insert(c.sample); if (v.s.ui.source.type == PClip::Audio) ids.insert(v.s.ui.source.id);
        for (const auto& id : ids) if (const auto q = p.sample(id)) out.push_back({ PClip::Audio, id, str(q->name), hex(kAudioColour) });
    }
    return out;
}
void PlaylistView::Sources::refresh() { for (int i = 0; i < 3; i++) tabs[(size_t)i]->setToggleState(v.tab == i, juce::dontSendNotification); scroll = juce::jlimit(0, std::max(0, (int)items().size() * kItem - getHeight() + kTabs), scroll); repaint(); }
void PlaylistView::Sources::resized() { auto r = getLocalBounds().removeFromTop(kTabs).reduced(3, 3); add.setBounds(r.removeFromRight(24)); for (auto& t : tabs) t->setBounds(r.removeFromLeft(std::min(32, getWidth() / 5))); }
void PlaylistView::Sources::paint(juce::Graphics& g) {
    g.fillAll(juce::Colour(0xff232025)); const auto l = items(); const auto& src = v.s.ui.source; const int w = getWidth();
    {
        juce::Graphics::ScopedSaveState save(g); g.reduceClipRegion(0, kTabs, w, getHeight() - kTabs);
        for (int i = 0; i < (int)l.size(); i++) {
            const int y = kTabs + i * kItem - scroll; if (y + kItem < kTabs || y > getHeight()) continue; const auto& it = l[(size_t)i];
            auto r = juce::Rectangle<float>(5, (float)y + 2, (float)w - 10, kItem - 5); const bool on = src.type == it.type && src.id == it.id;
            const auto body = mix(it.colour, .68f, 0xff1c1a1d), line = mix(it.colour, .38f, 0xffffffff);
            g.setColour(body); g.fillRoundedRectangle(r, 3); auto b = r; const auto head = b.removeFromTop(16);
            g.setColour(mix(it.colour, .12f, 0xff1c1a1d)); g.fillRoundedRectangle(head, 3);
            g.setColour(it.colour.getPerceivedBrightness() > .42f ? juce::Colour(0xff171418) : juce::Colour(0xfff4efea)); g.setFont(cond(12)); g.drawText(it.name, head.withTrimmedLeft(5), juce::Justification::centredLeft, true);
            b = b.reduced(3, 2); g.setColour(line);
            if (it.type == PClip::Pattern) {
                const int pi = v.s.pattern(it.id); if (pi >= 0) { const auto& info = v.patInfo(pi); if (info.len > 0) for (const auto& n : info.notes) { const float h = juce::jlimit(1.2f, 4.f, n.h * b.getHeight()); g.fillRect(b.getX() + (float)(n.t / info.len) * b.getWidth(), b.getY() + n.y * (b.getHeight() - h), std::max(1.f, (float)(n.d / info.len) * b.getWidth() - .5f), h); } }
            } else if (it.type == PClip::Audio) { if (const auto pk = v.s.peaks(it.id)) drawWave(g, *pk, b, 0, pk->frames / std::max(1.0, (double)b.getWidth()), 1, line); }
            else if (const int ai = v.s.autom(it.id); ai >= 0) {
                const auto& a = v.s.p().autos[(size_t)ai]; juce::Path path; for (int k = 0; k <= (int)b.getWidth(); k += 2) { const float y2 = b.getBottom() - (float)ct::curveValue(a.pts, a.len * k / b.getWidth()) * b.getHeight(); if (k) path.lineTo(b.getX() + (float)k, y2); else path.startNewSubPath(b.getX(), y2); } g.strokePath(path, juce::PathStrokeType(1.4f));
            }
            if (on) { g.setColour(col::ink); g.drawRoundedRectangle(r.expanded(.5f), 3, 1.6f); }
        }
        if (l.empty()) { g.setColour(col::ink3); g.setFont(font(13)); g.drawFittedText(v.tab == (int)PClip::Audio ? "Audiodateien aus dem Browser oder vom Computer hierher ziehen."_u : "Mit + eine Automation für einen Regler anlegen."_u, 8, kTabs + 8, w - 16, 90, juce::Justification::centredTop, 5); }
    }
    g.setColour(col::line); g.fillRect(w - 1, 0, 1, getHeight()); g.fillRect(0, kTabs - 1, w, 1);
}
int PlaylistView::Sources::indexAt(int y) const { if (y < kTabs) return -1; const int i = (y - kTabs + scroll) / kItem; return i < (int)items().size() ? i : -1; }
void PlaylistView::Sources::mouseDown(const juce::MouseEvent& e) {
    dragging = false; const int i = indexAt(e.y); if (i < 0) return; const auto it = items()[(size_t)i];
    if (e.mods.isPopupMenu()) return v.sourceMenu(it.type, it.id).show();
    v.setSource(it.type, it.id); repaint();
}
void PlaylistView::Sources::mouseDrag(const juce::MouseEvent& e) {
    const int i = indexAt(e.getMouseDownY()); if (dragging || i < 0 || e.mods.isPopupMenu() || e.getDistanceFromDragStart() < 5) return;
    if (auto* c = juce::DragAndDropContainer::findParentDragContainerFor(this)) { const auto it = items()[(size_t)i]; dragging = true; c->startDragging(dnd::make(it.type == PClip::Audio ? "sample" : it.type == PClip::Auto ? "auto" : "pattern", str(it.id)), this); }
}
void PlaylistView::Sources::mouseDoubleClick(const juce::MouseEvent& e) { const int i = indexAt(e.y); if (i >= 0) open(items()[(size_t)i]); }
void PlaylistView::Sources::mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& w) { scroll -= juce::roundToInt(w.deltaY * 240); refresh(); }
void PlaylistView::Sources::open(const Item& it) {
    v.setSource(it.type, it.id); if (it.type == PClip::Pattern) return v.s.openView("pianoroll");
    for (const auto& c : v.s.p().clips) if (c.type == it.type && v.sourceId(c) == it.id) { const auto u = c.uid; const int track = c.track; const double t = c.t; v.select({ u }); if (v.X(t) < v.headW || v.X(t) > v.canvas->getWidth()) { v.vx = std::max(0.0, t - 20 / v.px); v.clampView(); } if (it.type == PClip::Audio) v.openClip(u); else { v.tall.insert(track); v.layout(); v.vy = v.rows[(size_t)track]; v.clampView(); v.canvas->repaint(); } return; }
    v.s.hint("In die Playlist ziehen oder mit dem Zeichenwerkzeug setzen");
}
void PlaylistView::Sources::addNew() {
    if (v.tab == (int)PClip::Pattern) { std::string id; v.change("Neues Pattern", Patterns, [&](Project& x) { id = x.patterns[(size_t)tk::ops::addPattern(x, "")].id; }); v.setSource(PClip::Pattern, id); return; }
    if (v.tab == (int)PClip::Audio) return importDialog();
    Menu m; m.head("Ziel wählen"_u); v.targets(m.m, [this](std::string path) { const double bar = v.s.p().barTicks(); v.createAutomation(path, -1, std::floor((v.s.ui.song ? v.s.tick() : 0) / bar) * bar); }); m.show(&add);
}
void PlaylistView::Sources::importDialog() {
    v.chooser = std::make_unique<juce::FileChooser>("Audiodatei importieren", juce::File(), "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3;*.mp4;*.m4a");
    v.chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::canSelectMultipleItems, [this](const juce::FileChooser& c) {
        for (const auto& f : c.getResults()) if (const auto id = v.s.importAudio(f); !id.empty()) { v.tab = (int)PClip::Audio; v.setSource(PClip::Audio, id); }
        refresh();
    });
}

/* ---------- panels ---------- */
namespace {
void styleSlider(juce::Slider& x, double lo, double hi, std::function<juce::String(double)> text) {
    x.setSliderStyle(juce::Slider::LinearBar); x.setRange(lo, hi, 0); x.textFromValueFunction = std::move(text); x.setColour(juce::Slider::trackColourId, col::btnHi); x.setColour(juce::Slider::backgroundColourId, col::well); x.setColour(juce::Slider::textBoxTextColourId, col::ink); x.setColour(juce::Slider::textBoxOutlineColourId, juce::Colour(0)); x.setWantsKeyboardFocus(false); x.setScrollWheelEnabled(true); x.updateText();
}
juce::String percent(double v) { return juce::String(juce::roundToInt(v * 100)) + " %"; }
juce::String de(double v, int digits) { return juce::String(v, digits).replaceCharacter('.', ','); }
void labels(juce::Graphics& g, std::initializer_list<const juce::Component*> c, std::initializer_list<const char*> names) {
    for (auto* x : c) if (dynamic_cast<const juce::Slider*>(x)) { g.setColour(col::well); g.fillRoundedRectangle(x->getBounds().toFloat(), 3); }
    auto n = names.begin(); g.setColour(col::ink2); g.setFont(font(13)); for (auto* x : c) g.drawText(juce::String::fromUTF8(*n++), 10, x->getY(), x->getX() - 14, x->getHeight(), juce::Justification::centredLeft, true);
}
}
PlaylistView::Panel::Panel(PlaylistView& x, const juce::String& t, int w, int h) : v(x), title(t), close("close", "", "Schließen"_u, [this] { juce::MessageManager::callAsync([p = juce::Component::SafePointer<juce::Component>(this), &x = v] { if (p != nullptr && x.pane.get() == p.getComponent()) x.closePanel(); }); }) {
    close.ghost = true; addAndMakeVisible(close); setSize(std::min(w, x.getWidth() - 8), h);
}
void PlaylistView::Panel::paint(juce::Graphics& g) { g.fillAll(col::panel); g.setColour(col::panel2); g.fillRect(0, 0, getWidth(), 28); g.setColour(col::line2); g.drawRect(getLocalBounds()); g.setColour(col::ink); g.setFont(font(13, true)); g.drawText(title, 10, 0, getWidth() - 44, 28, juce::Justification::centredLeft, true); }
void PlaylistView::Panel::resized() { close.setBounds(getWidth() - 28, 2, 24, 24); body(getLocalBounds().withTrimmedTop(28).reduced(10, 8)); }
void PlaylistView::closePanel() { pane.reset(); }
juce::Component* PlaylistView::panel() const { return pane.get(); }
void PlaylistView::showProperties(int64_t u) {
    const auto* c = ct::find(s.p(), u); if (!c || c->type != PClip::Audio) return;
    pane = std::make_unique<Props>(*this, u); addAndMakeVisible(*pane); pane->setTopLeftPosition(std::max(0, getWidth() - pane->getWidth() - 14), std::max(0, std::min(kBar + kTop + 8, getHeight() - pane->getHeight()))); pane->resized(); pane->refresh();
}
void PlaylistView::showShapes(const CurveRef& ref) {
    const int i = s.autom(ref.autoId); const auto* c = ct::find(s.p(), ref.clip); if (ref.param.empty() ? i < 0 : !c) return;
    pane = std::make_unique<Shapes>(*this, ref, ref.param.empty() && c ? c->off : 0, c ? c->d : s.p().autos[(size_t)i].len); addAndMakeVisible(*pane); pane->setTopLeftPosition(std::max(0, getWidth() - pane->getWidth() - 14), std::max(0, std::min(kBar + 8, getHeight() - pane->getHeight()))); pane->resized();
}
void PlaylistView::showScale(const CurveRef& ref) {
    if (!curvePoints(ref)) return; pane = std::make_unique<Scale>(*this, ref); addAndMakeVisible(*pane); pane->setTopLeftPosition(std::max(0, getWidth() - pane->getWidth() - 14), std::max(0, std::min(kBar + kTop + 8, getHeight() - pane->getHeight()))); pane->resized();
}

PlaylistView::Props::Props(PlaylistView& x, int64_t u) : Panel(x, "Audio-Clip", 320, 300), clip(u), stretch(nullptr, "Tonhöhe halten"_u, "Tempo ändern, ohne die Tonhöhe zu ändern"_u, [this] { if (auto* c = ct::find(v.s.p(), clip)) set(ct::AudioProp::Stretch, c->stretch ? 0 : 1); }),
    reverse(nullptr, "Rückwärts"_u, "Rückwärts abspielen"_u, [this] { if (auto* c = ct::find(v.s.p(), clip)) set(ct::AudioProp::Reverse, c->reverse ? 0 : 1); }), fitTempo(nullptr, "Ans Tempo anpassen", "Rate so wählen, dass das Sample im Projekttempo läuft"_u, [this] { askTempo(); }) {
    const auto& p = v.s.p(); const double beats = std::max(16.0, p.barTicks() * 8 / tk::kPPQ);
    styleSlider(gain, 0, 4, [](double g) { return g <= 0 ? juce::String("-∞ dB"_u) : de(juce::Decibels::gainToDecibels(g), 1) + " dB"; }); gain.setSkewFactorFromMidPoint(1); gain.setDoubleClickReturnValue(true, 1);
    styleSlider(pitch, -24, 24, [](double q) { return de(q, 2) + " HT"; }); pitch.setDoubleClickReturnValue(true, 0);
    styleSlider(rate, .25, 4, [](double q) { return de(q * 100, 1) + " %"; }); rate.setSkewFactorFromMidPoint(1); rate.setDoubleClickReturnValue(true, 1);
    for (auto* f : { &fadeIn, &fadeOut }) { styleSlider(*f, 0, beats, [](double q) { return de(q, 2) + " Beats"; }); f->setSkewFactor(.5); f->setDoubleClickReturnValue(true, 0); }
    const std::pair<juce::Slider*, ct::AudioProp> all[] = { { &gain, ct::AudioProp::Gain }, { &pitch, ct::AudioProp::Pitch }, { &rate, ct::AudioProp::Rate }, { &fadeIn, ct::AudioProp::FadeIn }, { &fadeOut, ct::AudioProp::FadeOut } };
    for (auto [sl, prop] : all) {
        const bool ticks = prop == ct::AudioProp::FadeIn || prop == ct::AudioProp::FadeOut;
        sl->onDragStart = [this] { g = v.s.gesture("Clip-Eigenschaften"); }; sl->onDragEnd = [this] { g.reset(); };
        sl->onValueChange = [this, sl = sl, prop = prop, ticks] { set(prop, ticks ? sl->getValue() * tk::kPPQ : sl->getValue()); }; addAndMakeVisible(*sl);
    }
    for (size_t i = 0; i < p.inserts.size(); i++) insert.addItem(i ? juce::String((int)i) + " " + str(p.inserts[i].name) : juce::String("Master"), (int)i + 1);
    insert.setWantsKeyboardFocus(false); insert.onChange = [this] { if (insert.getSelectedId() > 0) set(ct::AudioProp::Insert, insert.getSelectedId() - 1); }; addAndMakeVisible(insert);
    shape.addItem("Linear", 1); shape.addItem("Gleiche Lautheit", 2); shape.setWantsKeyboardFocus(false); shape.onChange = [this] { if (shape.getSelectedId() > 0) set(ct::AudioProp::FadeShape, shape.getSelectedId() - 1); }; addAndMakeVisible(shape);
    for (auto* b : { &stretch, &reverse, &fitTempo }) addAndMakeVisible(b);
    stretch.onColour = reverse.onColour = col::acc;
}
void PlaylistView::Props::set(ct::AudioProp prop, double value) {
    auto f = [&](Project& x) { if (auto* c = ct::find(x, clip)) ct::setAudio(x, *c, prop, value); };
    if (g) g->fromStart(Playlist, f); else v.change("Clip-Eigenschaften", Playlist, f);
}
void PlaylistView::Props::refresh() {
    const auto* c = ct::find(v.s.p(), clip); if (!c) return; const auto nameNow = v.nameOf(*c); if (title != nameNow) { title = nameNow; repaint(); }
    auto put = [](juce::Slider& x, double q) { if (!x.isMouseButtonDown()) x.setValue(q, juce::dontSendNotification); };
    put(gain, c->gain); put(pitch, c->pitch); put(rate, c->rate); put(fadeIn, c->fadeIn / tk::kPPQ); put(fadeOut, c->fadeOut / tk::kPPQ);
    insert.setSelectedId(c->insert + 1, juce::dontSendNotification); shape.setSelectedId(c->fadeShape + 1, juce::dontSendNotification); stretch.setToggleState(c->stretch, juce::dontSendNotification); reverse.setToggleState(c->reverse, juce::dontSendNotification);
}
bool PlaylistView::Props::stale() const { const auto* c = ct::find(v.s.p(), clip); return !c || c->type != PClip::Audio; }
void PlaylistView::Props::body(juce::Rectangle<int> r) {
    auto row = [&](juce::Component& c) { c.setBounds(r.removeFromTop(24).withTrimmedLeft(90)); r.removeFromTop(4); };
    for (juce::Component* c : std::initializer_list<juce::Component*> { &gain, &pitch, &rate, &fadeIn, &fadeOut, &shape, &insert }) row(*c);
    r.removeFromTop(4); auto a = r.removeFromTop(26); stretch.setBounds(a.removeFromLeft(a.getWidth() / 2 - 3)); a.removeFromLeft(6); reverse.setBounds(a); r.removeFromTop(6); fitTempo.setBounds(r.removeFromTop(26));
}
void PlaylistView::Props::paint(juce::Graphics& g2) { Panel::paint(g2); labels(g2, { &gain, &pitch, &rate, &fadeIn, &fadeOut, &shape, &insert }, { "Pegel", "Tonhöhe", "Tempo", "Fade-in", "Fade-out", "Blendenform", "Ausgang" }); }
/** asks for the sample's tempo, prefilled with the stored or detected one (detected off the message thread) */
void PlaylistView::Props::askTempo() {
    const auto* c = ct::find(v.s.p(), clip); if (!c) return; const auto q = v.s.p().sample(c->sample); if (!q) return;
    auto show = [view = juce::Component::SafePointer<juce::Component>(&v), &pv = v, u = clip](double guess) {
        if (view == nullptr || !ct::find(pv.s.p(), u)) return;
        ask("An Projekttempo anpassen", guess > 0 ? juce::String(guess, 2).trimCharactersAtEnd("0").trimCharactersAtEnd(".") : juce::String(), [view, &pv, u](juce::String t) {
            const double bpm = t.replaceCharacter(',', '.').getDoubleValue(); if (view == nullptr || bpm < 20 || bpm > 400) return;
            pv.change("An Tempo anpassen", Playlist, [&](Project& x) { if (auto* k = ct::find(x, u)) ct::fitTempo(x, *k, bpm); });
        }, "Tempo des Samples in BPM. Projekt: " + juce::String(pv.s.p().tempo, 2) + " BPM");
    };
    if (q->bpm > 0) return show(q->bpm);
    v.s.hint("Tempo wird erkannt …"_u);
    juce::Thread::launch([q, show] { double bpm = tk::st::detectBpm(*q); if (bpm <= 0) bpm = ct::guessBpm(q->seconds()); juce::MessageManager::callAsync([show, bpm] { show(bpm); }); });
}

PlaylistView::Shapes::Shapes(PlaylistView& x, const CurveRef& id, double o, double l) : Panel(x, "Formen und LFO", 330, 326), ref(id), off(o), len(l), dice("dice", "Neu würfeln"_u, "Andere Zufallswerte"_u, [this] { seed = (uint32_t)juce::Random::getSystemRandom().nextInt(); repaint(); }),
    ok(nullptr, "Übernehmen"_u, "Kurve im Clip ersetzen"_u, [this] { juce::MessageManager::callAsync([p = juce::Component::SafePointer<juce::Component>(this)] { if (auto* self = dynamic_cast<Shapes*>(p.getComponent())) self->apply(); }); }) {
    int i = 1; for (const auto& q : ct::shapes()) shape.addItem(juce::String::fromUTF8(q.name), i++); shape.setSelectedId(1, juce::dontSendNotification);
    for (const char* n : { "1/16", "1/8", "1/8 Triole", "1/4", "1/2", "1 Takt", "2 Takte", "4 Takte" }) period.addItem(n, period.getNumItems() + 1); period.setSelectedId(4, juce::dontSendNotification);
    styleSlider(lo, 0, 1, percent); styleSlider(hi, 0, 1, percent); styleSlider(phase, 0, 1, percent); styleSlider(duty, .05, .95, percent); hi.setValue(1, juce::dontSendNotification); duty.setValue(.5, juce::dontSendNotification);
    for (auto* c : { &shape, &period }) { c->setWantsKeyboardFocus(false); c->onChange = [this] { repaint(); }; addAndMakeVisible(c); }
    for (auto* c : { &lo, &hi, &phase, &duty }) { c->onValueChange = [this] { repaint(); }; addAndMakeVisible(c); }
    ok.ghost = false; addAndMakeVisible(dice); addAndMakeVisible(ok);
}
ct::Points PlaylistView::Shapes::points() const {
    const double bar = v.s.p().barTicks(), periods[] = { 24, 48, 32, 96, 192, bar, bar * 2, bar * 4 };
    return ct::genShape(ct::shapes()[(size_t)std::max(0, shape.getSelectedId() - 1)].id, len, periods[std::max(0, period.getSelectedId() - 1)], { lo.getValue(), hi.getValue(), phase.getValue(), duty.getValue(), seed });
}
void PlaylistView::Shapes::apply() { const auto pts = points(); v.curveCommand(ref, "Automationsform", [&](ct::Points& q, double& total) { tk::PAuto a {}; a.pts = q; a.len = total; ct::applyShape(a, off, len, pts); q = a.pts; total = a.len; }); v.closePanel(); }
bool PlaylistView::Shapes::stale() const { return ref.param.empty() ? v.s.autom(ref.autoId) < 0 : !ct::find(v.s.p(), ref.clip); }
void PlaylistView::Shapes::body(juce::Rectangle<int> r) {
    r.removeFromTop(92); auto row = [&](juce::Component& c) { c.setBounds(r.removeFromTop(24).withTrimmedLeft(90)); r.removeFromTop(4); };
    for (juce::Component* c : std::initializer_list<juce::Component*> { &shape, &period, &lo, &hi, &phase, &duty }) row(*c);
    r.removeFromTop(8); auto b = r.removeFromTop(28); ok.setBounds(b.removeFromRight(110)); dice.setBounds(b.removeFromLeft(dice.idealWidth()));
}
void PlaylistView::Shapes::paint(juce::Graphics& g) {
    Panel::paint(g); const juce::Rectangle<float> r(10, 36, (float)getWidth() - 20, 84); g.setColour(col::well); g.fillRoundedRectangle(r, 3);
    const auto pts = points(); juce::Path path; const auto q = r.reduced(4, 8); for (int x = 0; x <= (int)q.getWidth(); x++) { const float y = q.getBottom() - (float)ct::curveValue(pts, len * x / q.getWidth()) * q.getHeight(); if (x) path.lineTo(q.getX() + (float)x, y); else path.startNewSubPath(q.getX(), y); }
    g.setColour(col::cool); g.strokePath(path, juce::PathStrokeType(1.6f));
    labels(g, { &shape, &period, &lo, &hi, &phase, &duty }, { "Form", "Periode", "Minimum", "Maximum", "Phase", "Pulsbreite" });
}

PlaylistView::Scale::Scale(PlaylistView& x, const CurveRef& id) : Panel(x, "Wertebereich skalieren", 300, 130), ref(id), ok(nullptr, "Skalieren", "Kurve auf diesen Bereich strecken", [this] { juce::MessageManager::callAsync([p = juce::Component::SafePointer<juce::Component>(this)] { if (auto* self = dynamic_cast<Scale*>(p.getComponent())) self->apply(); }); }) {
    styleSlider(lo, 0, 1, percent); styleSlider(hi, 0, 1, percent); hi.setValue(1, juce::dontSendNotification); addAndMakeVisible(lo); addAndMakeVisible(hi); addAndMakeVisible(ok);
}
void PlaylistView::Scale::apply() {
    v.curveCommand(ref, "Automation skalieren", [&](ct::Points& q, double&) { float mn = 1, mx = 0; for (auto& p : q) { mn = std::min(mn, p.v); mx = std::max(mx, p.v); } for (auto& p : q) p.v = mx > mn ? (p.v - mn) / (mx - mn) : p.v; q = ct::scaleV(q, lo.getValue(), hi.getValue()); }); v.closePanel();
}
bool PlaylistView::Scale::stale() const { return !v.curvePoints(ref); }
void PlaylistView::Scale::body(juce::Rectangle<int> r) { lo.setBounds(r.removeFromTop(24).withTrimmedLeft(110)); r.removeFromTop(4); hi.setBounds(r.removeFromTop(24).withTrimmedLeft(110)); r.removeFromTop(8); ok.setBounds(r.removeFromTop(28).removeFromRight(110)); }
void PlaylistView::Scale::paint(juce::Graphics& g) { Panel::paint(g); labels(g, { &lo, &hi }, { "Tiefster Wert", "Höchster Wert" }); }
} // namespace ui
