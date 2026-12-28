// Playlist view: construction, layout, geometry and updates. Drawing, mouse, commands and panels are in the other Playlist*.cpp files.
#include "../Recorder.h"
#include "views/PlaylistParts.h"
#include <cmath>

namespace ui {
using tk::PClip;
namespace {
const std::pair<double, const char*> kSnaps[] = { { 384, "Takt" }, { -1, "Linie" }, { 192, "1/2 Takt" }, { 96, "Beat" }, { 48, "1/2 Beat" }, { 32, "1/3 Beat" }, { 24, "Step" }, { 12, "1/2 Step" }, { 6, "1/4 Step" }, { 0, "Aus" } };
struct ToolDef { const char *icon, *name, *key; };
constexpr ToolDef kTools[] = { { "pencil", "Zeichnen", "P" }, { "brush", "Malen", "B" }, { "erase", "Löschen", "D" }, { "mute", "Stummschalten", "T" }, { "slip", "Inhalt verschieben", "S" }, { "cut", "Schneiden", "C" }, { "select", "Auswählen", "E" }, { "zoom", "Zoom", "Z" }, { "play", "Abspielen", "Y" } };
struct Chip : juce::Component {
    juce::String text; juce::Colour colour;
    void paint(juce::Graphics& g) override { if (text.isEmpty()) return; const auto f = font(12.5f); const float w = std::min((float)getWidth(), juce::GlyphArrangement::getStringWidth(f, text) + 26); auto r = juce::Rectangle<float>((float)getWidth() - w, 3, w, (float)getHeight() - 6); g.setColour(col::well); g.fillRoundedRectangle(r, 4); g.setColour(colour); g.fillRoundedRectangle(r.removeFromLeft(18).withSizeKeepingCentre(8, 8), 2); g.setColour(col::ink); g.setFont(f); g.drawText(text, r.withTrimmedRight(6), juce::Justification::centredLeft, true); }
};
}

std::unique_ptr<View> makePlaylist(Session& s) { return std::make_unique<PlaylistView>(s); }

PlaylistView::PlaylistView(Session& x) : View(x) {
    canvas = std::make_unique<Canvas>(*this); over = std::make_unique<Over>(*this); head = std::make_unique<Head>(col::acc); ovTick = std::make_unique<Head>(col::acc); sources = std::make_unique<Sources>(*this); chip = std::make_unique<Chip>();
    for (juce::Component* c : std::initializer_list<juce::Component*> { canvas.get(), over.get(), head.get(), ovTick.get(), sources.get() }) addAndMakeVisible(*c);
    auto btn = [this](const char* ic, const juce::String& t, const juce::String& tip, std::function<void()> f) { auto b = std::make_unique<Btn>(ic, t, tip, std::move(f)); b->ghost = true; addAndMakeVisible(*b); return b; };
    for (int i = 0; i < 9; i++) toolBtns.push_back(btn(kTools[i].icon, "", str(kTools[i].name) + " (" + kTools[i].key + ")", [this, i] { setTool((Tool)i); }));
    pickBtn = btn("browser", "", "Clip-Auswahl ein- oder ausblenden", [this] { pickerOpen = !pickerOpen; pickerForced = true; syncBar(); resized(); });
    stretchBtn = btn("slip", "Dehnen", "Audio-Clips beim Ziehen am Rand dehnen (oder Umschalt halten)", [this] { stretchMode = !stretchMode; syncBar(); }); stretchBtn->onColour = col::btnHi;
    followBtn = btn(nullptr, "Folgen", "Der Songposition folgen", [this] { s.ui.follow = !s.ui.follow; s.uiChanged(); }); followBtn->onColour = col::btnHi;
    outBtn = btn("minus", "", "Verkleinern", [this] { zoomAt(1 / 1.4, (float)(headW + canvas->getWidth()) / 2); }); inBtn = btn("plus", "", "Vergrößern"_u, [this] { zoomAt(1.4, (float)(headW + canvas->getWidth()) / 2); }); fitBtn = btn("full", "", "Alles anzeigen", [this] { fit(); });
    menuBtn = btn("menu", "", "Playlist-Menü"_u, [this] { mainMenu().show(menuBtn.get()); });
    for (int i = 0; i < (int)std::size(kSnaps); i++) snapBox.addItem(kSnaps[i].second, i + 1);
    snapBox.setTooltip("Raster (Alt beim Ziehen: ohne Raster)"); snapBox.setWantsKeyboardFocus(false); snapBox.onChange = [this] { const int i = snapBox.getSelectedId() - 1; if (i >= 0) { s.ui.playlistSnap = kSnaps[i].first; s.uiChanged(); } }; addAndMakeVisible(snapBox);
    setName("Playlist"); changed(~0u);
}
PlaylistView::~PlaylistView() { if (act && act->cancel) act->cancel(); act.reset(); pane.reset(); }
juce::Component* PlaylistView::header() { return chip.get(); }
juce::Component& PlaylistView::canvasComponent() { return *canvas; }

/* ---------- layout ---------- */
void PlaylistView::resized() {
    const int w = getWidth(), h = getHeight(); if (w <= 0 || h <= 0) return;
    const bool n = w < 620; if (n != narrow || !sized) { narrow = n; if (!pickerForced) pickerOpen = !narrow; sized = true; }
    auto r = getLocalBounds(); auto bar = r.removeFromTop(kBar).reduced(3, 4);
    const int tw = narrow ? juce::jlimit(18, 28, (w - 6 - 24 - 66 - 24 - 6) / 9) : 28;
    pickBtn->setBounds(bar.removeFromLeft(narrow ? 24 : 30)); bar.removeFromLeft(narrow ? 3 : 8);
    for (auto& b : toolBtns) b->setBounds(bar.removeFromLeft(tw));
    bar.removeFromLeft(narrow ? 3 : 10); snapBox.setBounds(bar.removeFromLeft(narrow ? 66 : 96)); bar.removeFromLeft(6);
    menuBtn->setBounds(bar.removeFromRight(narrow ? 24 : 30));
    for (auto* b : { stretchBtn.get(), followBtn.get(), outBtn.get(), inBtn.get(), fitBtn.get() }) b->setVisible(!narrow);
    if (!narrow) { stretchBtn->setBounds(bar.removeFromLeft(stretchBtn->idealWidth())); bar.removeFromLeft(3); followBtn->setBounds(bar.removeFromLeft(followBtn->idealWidth())); if (bar.getWidth() >= 90) { fitBtn->setBounds(bar.removeFromRight(30)); inBtn->setBounds(bar.removeFromRight(30)); outBtn->setBounds(bar.removeFromRight(30)); } else { fitBtn->setVisible(false); inBtn->setVisible(false); outBtn->setVisible(false); } }
    sources->setVisible(pickerOpen); if (pickerOpen) sources->setBounds(r.removeFromLeft(narrow ? 128 : 154));
    canvas->setBounds(r); over->setBounds(r); headW = r.getWidth() < 520 ? 86 : 118; layout(); clampView();
    if (pane) pane->setBounds(pane->getBounds().withPosition(std::max(0, w - pane->getWidth() - 14), std::max(0, std::min(kBar + kTop + 8, h - pane->getHeight()))));
    updateHead(s.tick()); canvas->repaint();
}
void PlaylistView::layout() {
    const auto& p = s.p(); rows.assign(1, 0); const int n = std::max(1, (int)p.tracks.size());
    for (int i = 0; i < n; i++) { const float th = i < (int)p.tracks.size() ? p.tracks[(size_t)i].height : 1; rows.push_back(rows.back() + (tall.count(i) ? std::max(190, (int)std::lround(kRow * th * zy)) : std::max(20, (int)std::lround(kRow * th * zy)))); }
}
double PlaylistView::endTick() const { return std::max(s.p().songLen() + 16 * s.p().barTicks(), vx + (canvas->getWidth() - headW) / px); }
void PlaylistView::clampView() {
    px = juce::jlimit(.004, 6.0, px); vx = juce::jlimit(0.0, std::max(0.0, s.p().songLen() + 400 * s.p().barTicks()), vx);
    vy = juce::jlimit(0.0, (double)std::max(0, rows.back() - (canvas->getHeight() - kTop) + 40), vy);
}
int PlaylistView::trackAt(float y) const { const double q = y - kTop + vy; if (q < 0) return -1; return (int)(std::upper_bound(rows.begin() + 1, rows.end(), q) - rows.begin()) - 1; }
juce::Rectangle<float> PlaylistView::rectOf(const PClip& c) const {
    const int i = std::clamp(c.track, 0, (int)rows.size() - 2); return { X(c.t), Y(i) + 1, std::max(3.f, (float)(c.d * px)), (float)rowH(i) - 2 };
}
std::pair<float, float> PlaylistView::autoY(juce::Rectangle<float> r) const { const float hh = r.getHeight() < 26 ? 0.f : (float)kHead; return { r.getY() + hh + 5, r.getBottom() - 5 }; }
double PlaylistView::lineSnap() const { const double b = s.p().barTicks(); for (double q : { 6.0, 12.0, 24.0, 48.0, 96.0, b / 2, b }) if (q * px >= 14) return q; double q = b; while (q * px < 14) q *= 2; return q; }
double PlaylistView::grid(juce::ModifierKeys m) const { if (m.isAltDown()) return 0; const double v = s.ui.playlistSnap; return v == 384 ? s.p().barTicks() : v == 192 ? s.p().barTicks() / 2 : v < 0 ? lineSnap() : v; }
double PlaylistView::pointGrid(juce::ModifierKeys m) const { const double g = grid(m); return g > 0 ? std::min(g, (double)tk::kStep) : 0; }

juce::Point<float> PlaylistView::at(double t, double track) const { const int i = std::clamp((int)std::floor(track), 0, (int)rows.size() - 2); return canvas->getPosition().toFloat() + juce::Point<float>(X(t), Y(i) + (float)((track - i) * rowH(i))); }
juce::Rectangle<float> PlaylistView::clipRect(int64_t u) const { const auto* c = ct::find(s.p(), u); return c ? rectOf(*c) + canvas->getPosition().toFloat() : juce::Rectangle<float>(); }
juce::Point<float> PlaylistView::pointPos(int64_t u, int i) const {
    const auto* c = ct::find(s.p(), u); if (!c || c->ref < 0) return {}; const auto& a = s.p().autos[(size_t)c->ref]; if (i < 0 || i >= (int)a.pts.size()) return {};
    const auto r = rectOf(*c); const auto [y0, y1] = autoY(r); return canvas->getPosition().toFloat() + juce::Point<float>(r.getX() + (float)((a.pts[(size_t)i].t - c->off) * px), y1 - a.pts[(size_t)i].v * (y1 - y0));
}

/* ---------- updates ---------- */
void PlaylistView::repaintCanvas() { canvas->repaint(); }
void PlaylistView::paint(juce::Graphics& g) { g.fillAll(col::panel); g.setColour(col::line); g.fillRect(0, kBar - 1, getWidth(), 1); }
void PlaylistView::changed(uint32_t what) {
    if (what & (Notes | Patterns | Channels | Whole)) gen++;
    if (what & (Playlist | Autos | Params | Whole)) tempoMap = std::make_unique<tk::TempoMap>(s.p());
    if (range && !ct::find(s.p(), range->clip)) { range.reset(); over->repaint(); }
    const bool tempo = lastTempo != s.p().tempo; lastTempo = s.p().tempo;
    if (what & (Playlist | Patterns | Autos | Samples | Channels | Notes | Mixer | Whole)) {
        for (auto i = selection.begin(); i != selection.end();) i = ct::find(s.p(), *i) ? std::next(i) : selection.erase(i);
        curTrack = juce::jlimit(0, std::max(0, (int)s.p().tracks.size() - 1), curTrack); layout(); clampView(); canvas->repaint(); sources->refresh();
    } else if (tempo && (what & Params)) canvas->repaint();
    if (what & State) { if (s.ui.source.id != lastSource) { lastSource = s.ui.source.id; if (!lastSource.empty()) tab = (int)s.ui.source.type; } canvas->repaint(); sources->refresh(); }
    if (what & (State | Transport | Whole)) { syncBar(); canvas->repaint(0, 0, canvas->getWidth(), kTop); }
    if (what & (State | Playlist | Patterns | Autos | Samples | Whole)) {
        auto& c = static_cast<Chip&>(*chip); const auto& src = s.ui.source; juce::String n; juce::Colour k = col::ink3;
        if (src.type == PClip::Audio) { if (auto q = s.p().sample(src.id)) n = str(q->name); k = hex(kAudioColour); }
        else if (src.type == PClip::Auto) { if (const int i = s.autom(src.id); i >= 0) { n = str(s.p().autos[(size_t)i].name); k = hex(s.p().autos[(size_t)i].color); } }
        else if (const int i = s.pattern(src.id); i >= 0) { n = str(s.p().patterns[(size_t)i].name); k = hex(s.p().patterns[(size_t)i].color); }
        if (n != c.text || k != c.colour) { c.text = n; c.colour = k; c.repaint(); }
    }
    if (what & (Playlist | Whole)) syncLoop();
    if (pane) { if (pane->stale()) closePanel(); else { pane->refresh(); pane->repaint(); } }
    updateHead(s.tick());
}
void PlaylistView::syncLoop() { if (s.engine() && s.ui.song && s.playing()) s.engine()->setLoop(s.ui.loop && s.p().loopOn); }
void PlaylistView::syncBar() {
    for (size_t i = 0; i < toolBtns.size(); i++) toolBtns[i]->setToggleState((int)i == (int)tool, juce::dontSendNotification);
    stretchBtn->setToggleState(stretchMode, juce::dontSendNotification); followBtn->setToggleState(s.ui.follow, juce::dontSendNotification); pickBtn->setToggleState(pickerOpen, juce::dontSendNotification); pickBtn->onColour = col::btnHi;
    int id = 0; for (int i = 0; i < (int)std::size(kSnaps); i++) if (kSnaps[i].first == s.ui.playlistSnap) id = i + 1; snapBox.setSelectedId(id, juce::dontSendNotification);
}
void PlaylistView::updateHead(double tick) {
    const bool song = s.ui.song; const double pos = song ? tick : 0; const int w = canvas->getWidth(), h = canvas->getHeight(); const float x = X(pos);
    const bool on = song && x >= headW - 1 && x < w - 1;
    const int hx = on ? juce::roundToInt(x) : -20, tx = song && w > headW ? headW + juce::roundToInt(pos * (w - headW - 2) / endTick()) : -20;
    head->setVisible(on); ovTick->setVisible(song);
    if (on) head->setBounds(canvas->getX() + hx - 1, canvas->getY() + kOv + kLoop, 2, std::max(0, h - kOv - kLoop));
    if (song) ovTick->setBounds(canvas->getX() + tx, canvas->getY(), 1, kOv);
    const auto t = position(s.p(), pos); if (t != shownPos) { shownPos = t; canvas->repaint(0, kOv, headW - 1, kTop - kOv - 1); }
}
void PlaylistView::frame(double tick, bool playing) {
    if (act && act->scroll && act->moved) {
        const float w = (float)canvas->getWidth(), h = (float)canvas->getHeight(); const auto p = lastPos;
        const float dx = p.x > w - 24 ? (p.x - w + 24) / 3 : p.x < headW + 14 && vx > 0 ? (p.x - headW - 14) / 3 : 0, dy = p.y > h - 18 ? (p.y - h + 18) / 3 : p.y < kTop + 8 && vy > 0 ? (p.y - kTop - 8) / 3 : 0;
        if (dx != 0 || dy != 0) { vx += juce::jlimit(-18.f, 18.f, dx) / px; vy += juce::jlimit(-14.f, 14.f, dy); clampView(); act->move(p, lastMods); canvas->repaint(); over->repaint(); }
    }
    if (playing && s.ui.song && s.ui.follow && !act) { const float x = X(tick); if (x > canvas->getWidth() - 30 || x < headW - 1) { vx = std::max(0.0, tick - 20 / px); clampView(); canvas->repaint(); } }
    updateHead(tick);
    if (s.recorder && s.recorder->active()) over->repaint(); else if (liveShown) over->repaint();
    liveShown = s.recorder && s.recorder->active();
}

/* ---------- view commands ---------- */
void PlaylistView::setTool(Tool t) { tool = t; ghost.reset(); over->repaint(); syncBar(); canvas->repaint(); s.hint("Werkzeug: " + str(kTools[(int)t].name)); }
void PlaylistView::zoomAt(double k, float x) { const double t = T(x); px = juce::jlimit(.004, 6.0, px * k); vx = t - (x - headW) / px; clampView(); canvas->repaint(); updateHead(s.tick()); }
void PlaylistView::fit(bool selectedOnly) {
    auto b = selectedOnly ? ct::bounds(s.p(), selection) : ct::bounds(s.p().clips); if (!b.any) b = { 0, 8 * s.p().barTicks(), 0, 0, true };
    px = juce::jlimit(.004, 6.0, (canvas->getWidth() - headW - 30) / std::max(s.p().barTicks(), b.b - b.a)); vx = std::max(0.0, b.a - 8 / px); if (selectedOnly) vy = rows[(size_t)std::clamp(b.t0, 0, (int)rows.size() - 1)];
    clampView(); canvas->repaint(); updateHead(s.tick());
}
void PlaylistView::toggleTall(int i) { if (!tall.erase(i)) tall.insert(i); layout(); if (tall.count(i)) { if (Y(i) < kTop || Y(i) + rowH(i) > canvas->getHeight()) vy = rows[(size_t)i]; } clampView(); canvas->repaint(); }
void PlaylistView::seek(double t) { s.setSong(true); s.seek(std::max(0.0, std::round(t))); updateHead(s.tick()); }
} // namespace ui
