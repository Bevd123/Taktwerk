// The sample editor's beat grid: where bars, beats and sections of a song are (Project::songs).
#include <atomic>
#include <climits>
#include <cmath>
#include "SampleEditor.h"
#include "Browser.h"
namespace ui {
namespace {
constexpr int kOv = 26, kRul = 20, kFlag = 16;
juce::String dec(double v, int places = 2) { auto t = juce::String(v, places); if (t.containsChar('.')) t = t.trimCharactersAtEnd("0").trimCharactersAtEnd("."); return t.replaceCharacter('.', ','); }
int perBar(const tk::PSong& g) { return std::max(1, g.beatsPerBar); }
/** constant again if the markers lie on one line */
void settle(tk::PSong& g) {
    if (g.marks.size() < 2) { g.marks.clear(); return; }
    const auto a = g.marks.front(), b = g.marks.back(); const double slope = (b.sec - a.sec) / (b.beat - a.beat); bool line = true; for (auto& m : g.marks) line &= std::abs(a.sec + (m.beat - a.beat) * slope - m.sec) < .001;
    g.bpm = 60 / slope; if (line) { g.first = a.sec - a.beat * slope; g.marks.clear(); } else g.first = tk::secAt(g, 0);
}
}

struct SampleEditor::Analyse : juce::Thread {
    tk::SamplePtr x; std::atomic<double> progress { 0 }; std::atomic<bool> done { false }; song::Analysis result;
    explicit Analyse(tk::SamplePtr s) : Thread("Songanalyse"), x(std::move(s)) { startThread(juce::Thread::Priority::low); }
    ~Analyse() override { stopThread(60000); }
    void run() override { result = song::analyse(*x, [this](double p) { progress = p; return !threadShouldExit(); }); done = true; }
};

std::optional<tk::PSong> SampleEditor::grid() const { const auto i = s.p().songs.find(id); if (i == s.p().songs.end() || i->second.bpm <= 0) return {}; return i->second; }
void SampleEditor::adoptGrid() { if (const auto g = grid()) { bpm = g->bpm; down = std::fmod(std::fmod(g->first, 60 * perBar(*g) / g->bpm) + 60 * perBar(*g) / g->bpm, 60 * perBar(*g) / g->bpm); if (g->root >= 0) found = { g->root, g->minor, g->keySure }; } }
void SampleEditor::setGridMode(bool on) {
    if (on == gridOn) return; if (on && dirty()) return s.toast("Erst speichern: das Beatraster gehört zum gespeicherten Sample"_u); if (on && working) return;
    gridOn = on; if (!on) { check = listenWhenReady = false; hits.clear(); cancelAnalysis(); gridDragging.reset(); tapping.reset(); adoptGrid(); hist[(size_t)at].bpm = bpm; hist[(size_t)at].down = down; }
    stopPlaying(); showRows(); refresh(); if (on && !grid()) reanalyse();
}
void SampleEditor::showRows() {
    for (auto& b : row2) b->setVisible(!gridOn); for (auto& b : row4) b->setVisible(gridOn && !check); for (auto& b : row5) b->setVisible(check); partsB->setVisible(gridOn && !check && song::canTakeApart()); layoutBars();
}
void SampleEditor::buildGridBar() {
    auto add = [this](std::vector<std::unique_ptr<Btn>>& row, const char* ic, const juce::String& t, const juce::String& tip, std::function<void()> f) { row.push_back(std::make_unique<Btn>(ic, t, tip, std::move(f))); addAndMakeVisible(*row.back()); return row.back().get(); };
    const juce::Component::SafePointer<SampleEditor> self(this);
    gridB = add(row1, "metro", "Raster", "Beatraster des Songs bearbeiten", [this] { setGridMode(!gridOn); }); gridB->onColour = col::acc;
    againB = add(row4, nullptr, "Neu analysieren", "Tempo, erste Eins, Tonart und Abschnitte neu bestimmen", [this] { analysing() ? cancelAnalysis() : reanalyse(); });
    add(row4, nullptr, "½"_u, "Halbes Tempo"_u, [this] { scaleTempo(.5); }); add(row4, nullptr, "2×"_u, "Doppeltes Tempo", [this] { scaleTempo(2); });
    add(row4, nullptr, "Tempo …"_u, "Tempo eingeben (gleichmäßiges Raster)"_u, [this, self] { const auto g = grid(); ask("Tempo in BPM", g ? dec(g->bpm) : juce::String(), [self](juce::String t) { if (self) self->typeTempo(t.replaceCharacter(',', '.').getDoubleValue()); }); });
    add(row4, nullptr, "Tap", "Im Takt klicken, um das Tempo zu tippen", [this] { tap(juce::Time::getMillisecondCounterHiRes()); });
    add(row4, nullptr, "Eins hier", "Die Eins ist am Cursor", [this] { oneIsHere(cursor); });
    clickB = add(row4, nullptr, "Klick", "Metronom beim Vorhören"_u, [this] { setClick(!click); }); clickB->onColour = col::btnHi; clickB->setToggleState(click, juce::dontSendNotification);
    keyB = add(row4, nullptr, "Tonart", "Tonart ändern"_u, [this] { keyMenu().showMenuAsync(juce::PopupMenu::Options().withTargetComponent(keyB)); });
    add(row4, nullptr, "Abschnitt +", "Abschnitt am Cursor anlegen", [this] { addSection(cursor, "Teil"); });
    partsB = add(row4, nullptr, "Zerlegen (Experiment)", juce::String(song::kTakeApartName) + ": " + juce::String::fromUTF8(song::kTakeApartHint), [this] { takeApart(); });
    add(row4, nullptr, "Raster prüfen"_u, "Mit Klick anhören und bestätigen"_u, [this] { startCheck(); });
    add(row5, nullptr, "Passt", "Das Raster sitzt: Clips folgen dem Projekttempo", [this] { confirmGrid(); })->onColour = col::acc;
    add(row5, nullptr, "Halben Beat verschieben", "Der Klick sitzt zwischen den Schlägen"_u, [this] { shiftHalfBeat(); });
    add(row5, nullptr, "Ein Beat weiter", "Die Eins liegt einen Schlag später"_u, [this] { nextBeat(); });
    add(row5, nullptr, "½"_u, "Halbes Tempo", [this] { scaleTempo(.5); }); add(row5, nullptr, "×2"_u, "Doppeltes Tempo", [this] { scaleTempo(2); });
    add(row5, nullptr, "Mittippen (Leertaste)", "Im Takt tippen: setzt Tempo und Lage", [this] { tapAlong(juce::Time::getMillisecondCounterHiRes(), playPosition()); });
    add(row5, nullptr, "Mehr Werkzeuge", "Zurück zum ganzen Raster-Werkzeug"_u, [this] { endCheck(); });
    row5[0]->setToggleState(true, juce::dontSendNotification);
    for (auto& b : row4) b->setVisible(false); for (auto& b : row5) b->setVisible(false);
}
void SampleEditor::takeApart() { if (dirty()) return s.toast("Erst speichern"_u); song::takeApartSample(s, s.p().sample(id)); }
juce::String SampleEditor::gridStatus() const {
    if (analysis) return "Song wird analysiert … "_u + juce::String(juce::roundToInt(analysis->progress * 100)) + " %";
    const auto g = grid(); if (!g) return "Noch kein Beatraster. „Neu analysieren“ oder ein Tempo eingeben."_u;
    juce::String t = dec(g->bpm) + " BPM, erste Eins bei " + dec(tk::secAt(*g, 0), 3) + " s"; if (g->root >= 0) t << ", " << song::keyText(g->root, g->minor, g->keySure);
    if (!g->marks.empty()) t << ", " << (int)g->marks.size() << " Marker"; if (check) return t + ". Sitzt der Klick auf den Schlägen?"_u; return t + (g->gridSure < song::kSureGrid ? ". Raster unsicher: bitte „Raster prüfen“."_u : ". Taktstriche ziehen, Rechtsklick für mehr."_u);
}
void SampleEditor::changeGrid(const juce::String& label, const std::function<void(tk::PSong&)>& f) {
    auto g = grid().value_or(tk::PSong {}); if (g.bpm <= 0) { g.bpm = bpm > 0 ? bpm : s.p().tempo; g.first = down; } const auto was = g; f(g);
    // what was changed by hand is as sure as it gets
    if (g.bpm != was.bpm || g.first != was.first || g.marks != was.marks) g.gridSure = 1; if (g.root != was.root || g.minor != was.minor) g.keySure = 1;
    s.edit(label, Samples, [&](tk::Project& q) { q.songs[id] = g; }); adoptGrid(); refresh(); if (playing && click) play();
}
/** the grid with beat `beat` moved to `sec`: the first beat moves the whole grid, any other becomes a marker */
static tk::PSong warped(tk::PSong g, int beat, double sec, double duration) {
    if (beat == 0) { const double d = sec - tk::secAt(g, 0); g.first += d; for (auto& m : g.marks) m.sec += d; return g; }
    if (g.marks.size() < 2) { const double last = std::max({ std::floor(tk::beatAt(g, duration)), (double)beat + perBar(g), (double)perBar(g) }); g.marks = { { tk::secAt(g, 0), 0 }, { tk::secAt(g, last), last } }; }
    auto it = std::find_if(g.marks.begin(), g.marks.end(), [beat](const tk::PWarp& m) { return m.beat >= beat - 1e-6; });
    if (it == g.marks.end() || it->beat > beat + 1e-6) it = g.marks.insert(it, { tk::secAt(g, beat), (double)beat });
    const size_t i = (size_t)(it - g.marks.begin()); constexpr double least = .1;   // seconds per beat: nothing is faster than 600 BPM
    if (i > 0) sec = std::max(sec, g.marks[i - 1].sec + (beat - g.marks[i - 1].beat) * least); if (i + 1 < g.marks.size()) sec = std::min(sec, g.marks[i + 1].sec - (g.marks[i + 1].beat - beat) * least);
    g.marks[i].sec = sec; g.bpm = 60 * (g.marks.back().beat - g.marks.front().beat) / (g.marks.back().sec - g.marks.front().sec); g.first = tk::secAt(g, 0); return g;
}
void SampleEditor::dragBeat(int beat, double sec) { changeGrid(beat ? "Warp-Marker setzen" : "Erste Eins verschieben", [&](tk::PSong& g) { g = warped(g, beat, sec, duration()); }); }
void SampleEditor::deleteMarker(int beat) { changeGrid("Marker löschen"_u, [beat](tk::PSong& g) { std::erase_if(g.marks, [beat](const tk::PWarp& m) { return std::abs(m.beat - beat) < 1e-6; }); settle(g); }); }
void SampleEditor::scaleTempo(double f) { const auto g = grid(); if (!g || g->bpm * f < 20 || g->bpm * f > 400) return; changeGrid(f < 1 ? "Halbes Tempo" : "Doppeltes Tempo", [f](tk::PSong& x) { x.bpm *= f; for (auto& m : x.marks) m.beat *= f; for (auto& c : x.sections) c.beat *= f; }); }
void SampleEditor::typeTempo(double v) { if (v < 20 || v > 400) return; changeGrid("Tempo eingeben", [v](tk::PSong& g) { g = tk::st::regrid(g, v, tk::secAt(g, 0)); }); }
/** from the fourth tap on the tempo follows the middle distance; one run of tapping is one undo step */
void SampleEditor::tap(double ms) {
    if (!taps.empty() && ms - taps.back() > 2000) { taps.clear(); tapping.reset(); } taps.push_back(ms); if (taps.size() > 16) taps.erase(taps.begin()); if (taps.size() < 4) return;
    std::vector<double> d; for (size_t i = 1; i < taps.size(); i++) d.push_back(taps[i] - taps[i - 1]); std::sort(d.begin(), d.end()); const double mid = d.size() % 2 ? d[d.size() / 2] : (d[d.size() / 2 - 1] + d[d.size() / 2]) / 2; const double v = std::round(600000 / mid) / 10; if (v < 20 || v > 400) return;
    auto g = grid().value_or(tk::PSong {}); if (g.bpm <= 0) g.first = down; g = tk::st::regrid(g, v, g.marks.empty() ? g.first : tk::secAt(g, 0)); g.gridSure = 1;
    if (!tapping) tapping = s.gesture("Tempo tippen"); tapping->fromStart(Samples, [&](tk::Project& q) { q.songs[id] = g; }); adoptGrid(); refresh();
}
void SampleEditor::oneIsHere(double sec) {
    changeGrid("Die Eins ist hier", [sec](tk::PSong& g) {
        const int n = (int)std::lround(tk::beatAt(g, sec)); const double off = sec - tk::secAt(g, n); const int bar = perBar(g);
        if (std::abs(off) > .07) { g.first += off; for (auto& m : g.marks) m.sec += off; }      // the cursor is between two beats: the grid moves there
        const int shift = ((n % bar) + bar) % bar; if (!shift) return; const auto before = g.sections; g = tk::st::shiftBeats(g, shift);
        if (g.sections == before) for (auto& c : g.sections) c.beat -= shift;                  // they stay at their place in the music
    });
}
void SampleEditor::setSongKey(int root, bool minor) { changeGrid("Tonart ändern"_u, [root, minor](tk::PSong& g) { g.root = root; g.minor = minor; g.keySure = 1; }); found = { root, minor, 1 }; refresh(); }
static double snapped(const tk::PSong& g, double sec, bool toBeat) { const double step = toBeat ? 1 : perBar(g); return std::round(tk::beatAt(g, sec) / step) * step; }
static void order(std::vector<tk::PSection>& v) { std::stable_sort(v.begin(), v.end(), [](const tk::PSection& a, const tk::PSection& b) { return a.beat < b.beat; }); }
void SampleEditor::addSection(double sec, const std::string& name) { changeGrid("Abschnitt anlegen", [&](tk::PSong& g) { const double b = snapped(g, sec, false); std::erase_if(g.sections, [b](const tk::PSection& c) { return std::abs(c.beat - b) < 1e-6; }); g.sections.push_back({ b, name }); order(g.sections); }); }
void SampleEditor::renameSection(int i, const std::string& name) { changeGrid("Abschnitt umbenennen", [&](tk::PSong& g) { if (i >= 0 && i < (int)g.sections.size()) g.sections[(size_t)i].name = name; }); }
void SampleEditor::moveSection(int i, double sec, bool toBeat) { changeGrid("Abschnitt verschieben", [&](tk::PSong& g) { if (i < 0 || i >= (int)g.sections.size()) return; g.sections[(size_t)i].beat = snapped(g, sec, toBeat); order(g.sections); }); }
void SampleEditor::removeSection(int i) { changeGrid("Abschnitt löschen"_u, [i](tk::PSong& g) { if (i >= 0 && i < (int)g.sections.size()) g.sections.erase(g.sections.begin() + i); }); }

/* ---------- analysis and metronome ---------- */
void SampleEditor::reanalyse() { const auto x = s.p().sample(id); if (!x || analysis) return; analysis = std::make_shared<Analyse>(x); againB->setButtonText("Abbrechen"); layoutBars(); refresh(); }
void SampleEditor::cancelAnalysis() { if (!analysis) return; analysis.reset(); againB->setButtonText("Neu analysieren"); layoutBars(); refresh(); }
void SampleEditor::gridFrame() {
    if (tapping && juce::Time::getMillisecondCounterHiRes() - (!hits.empty() ? hits.back().first : taps.empty() ? 0 : taps.back()) > 2000) { const bool along = !hits.empty(); tapping.reset(); taps.clear(); hits.clear(); refresh(); if (along && playing) play(); }
    if (!analysis) return; if (!analysis->done) { repaint(statusArea); status = gridStatus(); return; }
    const auto a = analysis->result; const auto x = analysis->x; analysis.reset(); againB->setButtonText("Neu analysieren"); layoutBars();
    if (a.song.bpm <= 0) s.toast("Kein eindeutiges Tempo gefunden"); else { song::cache().put(x, a); s.edit("Song analysieren", Samples, [&](tk::Project& q) { q.songs[id] = a.song; }); adoptGrid(); }
    refresh(); if (listenWhenReady) listen();
}
void SampleEditor::setClick(bool on) { click = on; clickB->setToggleState(on, juce::dontSendNotification); if (playing) play(); }
tk::SamplePtr SampleEditor::previewBuffer(double from, double to) const {
    auto out = tk::st::trim(buffer(), from, to); const auto g = grid(); if (!gridOn || !click || !g) return out;
    auto x = std::make_shared<tk::Sample>(*out); const double sr = x->sampleRate; const int bar = perBar(*g), len = (int)(.03 * sr);
    for (int b = (int)std::ceil(tk::beatAt(*g, from) - 1e-6), n = 0; n < 20000; b++, n++) {
        const double t = tk::secAt(*g, b) - from; if (t > x->seconds()) break; if (t < -.001) continue; const long at0 = std::lround(t * sr); const bool one = ((b % bar) + bar) % bar == 0; const double hz = one ? 1760 : 1175;
        for (int c = 0; c < 2; c++) for (long i = 0; i < len && at0 + i < (long)x->ch[c].size(); i++) if (at0 + i >= 0) x->ch[c][(size_t)(at0 + i)] = x->ch[c][(size_t)(at0 + i)] * .7f + (float)((one ? .6 : .4) * std::sin(6.283185307 * hz * (double)i / sr) * std::exp(-(double)i / (.008 * sr)));
    }
    return x;
}

/* ---------- the ten second check ---------- */
void SampleEditor::startCheck() {
    setGridMode(true); if (!gridOn) return; check = true; hits.clear(); showRows(); refresh(); grabKeyboardFocus();
    if (grid()) listen(); else { listenWhenReady = true; reanalyse(); }
}
void SampleEditor::endCheck() { check = listenWhenReady = false; hits.clear(); tapping.reset(); stopPlaying(); loop = false; loopB->setToggleState(false, juce::dontSendNotification); showRows(); refresh(); }
/** the start of the eight bars with the most level: there the beat can be heard */
double SampleEditor::loudPlace() const {
    const auto g = grid(); if (!g) return 0; const auto& b = buffer(); const int bar = perBar(*g); double best = -1; std::vector<std::pair<double, double>> found;
    for (int k = (int)std::ceil(tk::beatAt(*g, 0) / bar); found.size() < 2000; k += 4) {
        const double from = tk::secAt(*g, (double)k * bar), to = tk::secAt(*g, (double)(k + 8) * bar); if (from >= duration() || (to > duration() && !found.empty())) break;
        double e = 0; long n = 0; for (long i = std::max(0L, std::lround(from * b.sampleRate)); i < std::min((long)b.frames(), std::lround(to * b.sampleRate)); i += 16, n++) e += (double)b.left()[i] * b.left()[i]; if (n) { found.push_back({ std::max(0.0, from), e / (double)n }); best = std::max(best, e / (double)n); }
    }
    for (auto& [t, e] : found) if (e >= best * .85) return t; return 0;
}
void SampleEditor::listen() {
    listenWhenReady = false; const auto g = grid(); if (!g || !check) return; const double from = loudPlace(), to = std::min(duration(), from + 8 * perBar(*g) * 60 / g->bpm);
    select(from, to); setView(from, from + (to - from) / 2); loop = true; loopB->setToggleState(true, juce::dontSendNotification); setClick(true); play();
}
double SampleEditor::playPosition() const {
    if (!playing || playTo <= playFrom) return cursor; return playFrom + std::fmod((juce::Time::getMillisecondCounter() - playStart) * .001, playTo - playFrom);
}
void SampleEditor::confirmGrid() {
    const auto g = grid(); if (!g) return; tapping.reset(); s.edit("Raster bestätigt"_u, Samples | Playlist, [&](tk::Project& q) { song::confirmed(q, id, *g); });
    endCheck(); adoptGrid(); refresh(); s.toast("Raster bestätigt"_u);
}
void SampleEditor::shiftHalfBeat() {
    changeGrid("Halben Beat verschieben", [](tk::PSong& g) { if (g.marks.empty()) { g.first += 30 / g.bpm; return; } const auto was = g; for (auto& m : g.marks) m.sec = tk::secAt(was, m.beat + .5); g.first = tk::secAt(g, 0); });
}
void SampleEditor::nextBeat() { changeGrid("Ein Beat weiter", [](tk::PSong& g) { const auto before = g.sections; g = tk::st::shiftBeats(g, 1); if (g.sections == before) for (auto& c : g.sections) c.beat -= 1; }); }
/** taps along the running song: the middle distance gives the tempo, the middle position the place of the beat */
void SampleEditor::tapAlong(double ms, double sec) {
    if (!hits.empty() && ms - hits.back().first > 2000) { hits.clear(); tapping.reset(); } hits.push_back({ ms, sec }); if (hits.size() > 24) hits.erase(hits.begin()); const auto g = grid(); if (hits.size() < 4 || !g) return;
    auto middle = [](std::vector<double> v) { std::sort(v.begin(), v.end()); return v.size() % 2 ? v[v.size() / 2] : (v[v.size() / 2 - 1] + v[v.size() / 2]) / 2; };
    std::vector<double> d; for (size_t i = 1; i < hits.size(); i++) d.push_back(hits[i].first - hits[i - 1].first); double v = 60000 / middle(d); if (std::abs(v / g->bpm - 1) < .02) v = g->bpm; else v = std::round(v * 10) / 10; if (v < 40 || v > 300) return;   // close to what is there: the found tempo is more exact than a finger
    const double beat = 60 / v; std::vector<double> off; for (auto& h : hits) off.push_back(std::remainder(h.second - sec, beat)); const double phase = sec + middle(off), first = phase + std::round((tk::secAt(*g, 0) - phase) / beat) * beat;
    auto n = tk::st::regrid(*g, v, first); n.gridSure = 1; if (!tapping) tapping = s.gesture("Mittippen"); tapping->fromStart(Samples, [&](tk::Project& q) { q.songs[id] = n; }); adoptGrid(); refresh();
}

/* ---------- drawing and mouse ---------- */
double SampleEditor::xOf(double t) const { return (t - v0) / (v1 - v0) * waveWidth(); }
double SampleEditor::tOf(double x) const { return v0 + x / std::max(1, waveWidth()) * (v1 - v0); }
void SampleEditor::paintGrid(juce::Graphics& g2, int w, int h) {
    const auto g = grid(); if (!g) return; const float top = kOv + kRul; const int bar = perBar(*g);
    const double px = 60 / g->bpm / (v1 - v0) * w;   // pixels per beat
    const double every = px >= 8 ? 1 : px * bar >= 8 ? bar : bar * std::pow(2, std::ceil(std::log2(std::max(1.0, 24 / (px * bar)))));
    const double labels = bar * std::pow(2, std::max(0.0, std::ceil(std::log2(34 / std::max(1e-9, px * bar)))));
    g2.setFont(cond(11));
    int guard = 0; for (double b = std::floor(tk::beatAt(*g, v0) / every) * every; guard < 4000; b += every, guard++) {
        const double t = tk::secAt(*g, b); if (t > v1) break; const float x = (float)std::round(xOf(t)); const bool isBar = std::abs(std::remainder(b, bar)) < 1e-6, one = std::abs(b) < 1e-6;
        g2.setColour(one ? col::acc : col::ink.withAlpha(isBar ? .45f : .16f)); g2.fillRect(x, isBar ? (float)kOv + 6 : top, one ? 2.f : 1.f, (float)h - (isBar ? kOv + 6 : top));
        if (std::abs(std::remainder(b, labels)) < 1e-6) { g2.setColour(col::ink2); g2.drawText(juce::String((int)std::floor(b / bar + 1e-6) + (b >= -1e-6 ? 1 : 0)), juce::Rectangle<float>(x + 4, (float)kOv, 40, kRul), juce::Justification::centredLeft, false); }
    }
    for (auto& m : g->marks) { const float x = (float)xOf(m.sec); if (x < -6 || x > w + 6) continue; juce::Path d; d.addTriangle(x - 6, top - 9, x + 6, top - 9, x, top); g2.setColour(col::warn); g2.fillPath(d); g2.fillRect(x, top, 1.f, (float)h - top); }
    for (size_t i = 0; i < g->sections.size(); i++) {
        const float x = (float)xOf(tk::secAt(*g, g->sections[i].beat)); const float next = i + 1 < g->sections.size() ? (float)xOf(tk::secAt(*g, g->sections[i + 1].beat)) : (float)w + 200; if (next < 0 || x > w) continue;
        const auto name = str(g->sections[i].name); const float wide = std::max(10.f, std::min(next - x - 1, juce::GlyphArrangement::getStringWidth(cond(12), name) + 10)); g2.setColour(col::cool.withAlpha(.92f)); g2.fillRoundedRectangle(x, top + 1, wide, kFlag - 2, 2);
        g2.setColour(col::well); g2.setFont(cond(12)); g2.drawText(name, juce::Rectangle<float>(x + 4, top + 1, wide - 5, kFlag - 2), juce::Justification::centredLeft, true);
    }
}
int SampleEditor::sectionAt(juce::Point<float> p) const {
    const auto g = grid(); if (!g || p.y < kOv + kRul || p.y >= kOv + kRul + kFlag) return -1;
    for (int i = (int)g->sections.size(); i-- > 0;) { const double x = xOf(tk::secAt(*g, g->sections[(size_t)i].beat)); if (p.x >= x - 2 && p.x < x + std::max(14.f, juce::GlyphArrangement::getStringWidth(cond(12), str(g->sections[(size_t)i].name)) + 10)) return i; }
    return -1;
}
/** the grid line under the mouse, or INT_MIN: markers first, then beats (only bars when zoomed far out) */
int SampleEditor::beatAtX(double x) const {
    const auto g = grid(); if (!g) return INT_MIN; for (auto& m : g->marks) if (std::abs(xOf(m.sec) - x) < 6) return (int)std::lround(m.beat);
    const double px = 60 / g->bpm / (v1 - v0) * waveWidth(); const int bar = perBar(*g); const double every = px >= 14 ? 1 : px * bar >= 14 ? bar : 0;
    if (every <= 0) return std::abs(xOf(tk::secAt(*g, 0)) - x) < 6 ? 0 : INT_MIN;
    const int b = (int)(std::round(tk::beatAt(*g, tOf(x)) / every) * every); return std::abs(xOf(tk::secAt(*g, b)) - x) < 5 ? b : INT_MIN;
}
bool SampleEditor::gridDown(const juce::MouseEvent& e) {
    const auto p = e.position; if (p.y < kOv || e.mods.isMiddleButtonDown()) return false;
    if (e.mods.isPopupMenu()) { gridMenu(tOf(p.x)).showMenuAsync(juce::PopupMenu::Options()); return true; }
    dragMoved = false; dragSection = sectionAt(p); if (dragSection >= 0) return true;
    dragBeatNo = beatAtX(p.x); if (dragBeatNo == INT_MIN) return false; gridDragging = s.gesture(dragBeatNo ? "Warp-Marker setzen" : "Erste Eins verschieben"); return true;
}
bool SampleEditor::gridDrag(const juce::MouseEvent& e) {
    if (!gridOn || (dragSection < 0 && !gridDragging)) return false; if (!dragMoved && std::abs(e.position.x - e.mouseDownPosition.x) < 3) return true; dragMoved = true;
    const double t = juce::jlimit(0.0, duration(), tOf(e.position.x));
    if (dragSection >= 0) { if (!gridDragging) gridDragging = s.gesture("Abschnitt verschieben"); const bool beat = e.mods.isAltDown(); const int i = dragSection; gridDragging->fromStart(Samples, [&](tk::Project& q) { auto& g = q.songs[id]; if (i < (int)g.sections.size()) g.sections[(size_t)i].beat = snapped(g, t, beat); }); }
    else gridDragging->fromStart(Samples, [&](tk::Project& q) { auto& g = q.songs[id]; g = warped(g, dragBeatNo, t, duration()); g.gridSure = 1; });
    canvasRepaint(); return true;
}
void SampleEditor::gridUp() {
    if (dragSection >= 0 && !dragMoved) { const auto g = grid(); if (g && dragSection < (int)g->sections.size()) { cursor = juce::jlimit(0.0, duration(), tk::secAt(*g, g->sections[(size_t)dragSection].beat)); selA = selB = 0; } }
    const bool had = gridDragging != nullptr; if (had && dragSection >= 0) { auto g = grid(); if (g) { auto v = g->sections; order(v); if (!(v == g->sections)) gridDragging->add(Samples, [&](tk::Project& q) { q.songs[id].sections = v; }); } }
    gridDragging.reset(); dragSection = -1; if (had) { adoptGrid(); refresh(); if (playing && click) play(); }
}
bool SampleEditor::gridHover(const juce::MouseEvent& e) {
    if (e.position.y < kOv) return false; const int sec = sectionAt(e.position), b = sec < 0 ? beatAtX(e.position.x) : INT_MIN;
    if (sec >= 0) s.hint("Abschnitt ziehen (Alt: auf Beats), Rechtsklick zum Umbenennen"_u); else if (b != INT_MIN) s.hint(b ? "Ziehen setzt einen Warp-Marker auf diesen Beat" : "Ziehen verschiebt das ganze Raster"); return sec >= 0 || b != INT_MIN;
}
juce::PopupMenu SampleEditor::keyMenu() {
    Menu m, major, minor; const juce::Component::SafePointer<SampleEditor> self(this); const auto g = grid();
    if (g && g->root >= 0 && g->keySure >= song::kMaybeKey && g->keySure < song::kSureKey) {   // probably: offer it and its neighbours on the circle of fifths
        for (int step : { 0, 7, 5 }) { const tk::st::Key k { (g->root + step) % 12, g->minor, 1 }; m.item((step ? "Oder "_u : "Stimmt: "_u) + str(tk::st::keyName(k)) + "  " + str(tk::st::camelot(k)), [self, k] { if (self) self->setSongKey(k.root, k.minor); }); }
        m.sep(); }
    for (int i = 0; i < 24; i++) { const tk::st::Key k { i % 12, i >= 12, 1 }; (i >= 12 ? minor : major).item(str(tk::st::keyName(k)) + "  " + str(tk::st::camelot(k)), [self, k] { if (self) self->setSongKey(k.root, k.minor); }, true, g && g->root == k.root && g->minor == k.minor); }
    m.sub("Dur", major.m).sub("Moll", minor.m).item("Keine", [self] { if (self) self->setSongKey(-1, false); }, true, !g || g->root < 0); return m.m;
}
juce::PopupMenu SampleEditor::gridMenu(double t) {
    Menu m; const juce::Component::SafePointer<SampleEditor> self(this); const auto g = grid(); const double x = xOf(t);
    auto item = [&](const juce::String& text, std::function<void(SampleEditor&)> f) { m.item(text, [self, f] { if (self) f(*self); }); };
    if (g) {
        for (auto& k : g->marks) if (std::abs(xOf(k.sec) - x) < 8) { item("Marker löschen"_u, [b = (int)std::lround(k.beat)](SampleEditor& e) { e.deleteMarker(b); }); break; }
        int sec = -1; for (int i = 0; i < (int)g->sections.size(); i++) if (tk::secAt(*g, g->sections[(size_t)i].beat) <= t) sec = i;
        if (sec >= 0) { const auto name = str(g->sections[(size_t)sec].name); item("Abschnitt „"_u + name + "“ umbenennen …"_u, [sec, name](SampleEditor& e) { ask("Abschnitt", name, [p = juce::Component::SafePointer<SampleEditor>(&e), sec](juce::String v) { if (p && v.trim().isNotEmpty()) p->renameSection(sec, utf8(v.trim())); }); }); item("Abschnitt „"_u + name + "“ löschen"_u, [sec](SampleEditor& e) { e.removeSection(sec); }); }
    }
    item("Die Eins ist hier", [t](SampleEditor& e) { e.oneIsHere(t); }); item("Abschnitt hier anlegen", [t](SampleEditor& e) { e.addSection(t, "Teil"); });
    return m.m;
}
} // namespace ui
