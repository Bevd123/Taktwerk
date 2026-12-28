#include "SampleEditor.h"
#include "Browser.h"
#include "tk/stretch.h"
#include <cmath>
namespace ui {
std::function<void(Session&, const std::string&, int64_t)> openSampleEditorHook;
std::unique_ptr<View> makeSampleEditor(Session& s, std::string sampleId, int64_t clipUid) { if (!s.p().sample(sampleId)) return nullptr; return std::make_unique<SampleEditor>(s, std::move(sampleId), clipUid); }
Peaks makePeaks(const tk::Sample& x, int channel) {
    Peaks p; p.frames = x.frames(); const float *l = channel == 1 ? x.right() : x.left(), *r = channel == 0 ? x.left() : x.right(); std::vector<std::pair<float, float>> v((size_t)(p.frames / Peaks::kStep + 1));
    for (int i = 0; i < p.frames; i++) { auto& q = v[(size_t)(i / Peaks::kStep)]; q.first = std::min({ q.first, l[i], r[i] }); q.second = std::max({ q.second, l[i], r[i] }); }
    p.levels.push_back(v);
    while (v.size() > 64) { std::vector<std::pair<float, float>> w((v.size() + 3) / 4); for (size_t i = 0; i < v.size(); i++) { w[i / 4].first = std::min(w[i / 4].first, v[i].first); w[i / 4].second = std::max(w[i / 4].second, v[i].second); } p.levels.push_back(w); v = std::move(w); }
    return p;
}
namespace {
constexpr int kOv = 26, kRul = 20;
tk::SamplePtr& clipboard() { static tk::SamplePtr c; return c; }              // shared between editors
juce::String secs(double t) { return t < 1 ? juce::String(juce::roundToInt(t * 1000)) + " ms" : juce::String(t, 3).replaceCharacter('.', ',') + " s"; }
juce::String num(double v, int dec = 2) { auto t = juce::String(v, dec); if (t.containsChar('.')) t = t.trimCharactersAtEnd("0").trimCharactersAtEnd("."); return t.replaceCharacter('.', ','); }
/** head, middle and tail in one buffer; empty parts are skipped (frames counted exactly) */
tk::SamplePtr join(const tk::Sample& src, long a, const tk::Sample& mid, long z) {
    auto o = std::make_shared<tk::Sample>(src); o->bpm = o->bars = 0; o->file.reset(); o->fileType.clear(); const bool st = !src.ch[1].empty() || !mid.ch[1].empty();
    for (int c = 0; c < (st ? 2 : 1); c++) { const auto& d = src.ch[c && !src.ch[1].empty() ? 1 : 0]; const auto& m = mid.ch[c && !mid.ch[1].empty() ? 1 : 0]; std::vector<float> v; v.reserve((size_t)a + m.size() + d.size() - (size_t)z); v.insert(v.end(), d.begin(), d.begin() + a); v.insert(v.end(), m.begin(), m.end()); v.insert(v.end(), d.begin() + z, d.end()); if (v.empty()) v.push_back(0); o->ch[c] = std::move(v); }
    return o;
}
long frameAt(const tk::Sample& s, double t) { return juce::jlimit(0L, (long)s.frames(), std::lround(t * s.sampleRate)); }
}

/* ---------- the waveform ---------- */
struct SampleEditor::Canvas final : juce::Component {
    SampleEditor& e; const tk::Sample* built = nullptr; std::vector<Peaks> peaks; juce::Image waveImg, selImg, ovImg; double wa = -1, wb = -1; bool waveOk = false, selOk = false; float sc = 0; int playX = -10;
    enum Drag { None, Over, Cut, Select, Pan } drag = None; double anchor = 0, grab = 0; size_t cutIdx = 0; bool moved = false, adjust = false; std::vector<double> cutsBefore;
    explicit Canvas(SampleEditor& x) : e(x) { setTitle("Wellenform"); setWantsKeyboardFocus(false); setOpaque(true); }
    double X(double t) const { return (t - e.v0) / (e.v1 - e.v0) * getWidth(); } double T(double x) const { return e.v0 + x / std::max(1, getWidth()) * (e.v1 - e.v0); }
    void prepare() { if (built == &e.buffer()) return; built = &e.buffer(); peaks.clear(); const int n = built->ch[1].empty() ? 1 : 2; for (int c = 0; c < n; c++) peaks.push_back(makePeaks(*built, c)); waveOk = selOk = false; ovImg = {}; }
    void invalidate() { built = nullptr; repaint(); }
    /** one channel into the pixel rows y0 .. y0+hh of img. Columns are written directly: much faster than drawing 2000 rectangles */
    void renderWave(juce::Image& img, int c, float y0, float hh, double t0, double t1, juce::Colour colour, float scale) const {
        const auto& b = e.buffer(); const double sr = b.sampleRate, spp = (t1 - t0) * sr / img.getWidth(); const float m = y0 + hh / 2, k = hh / 2 * .94f;
        if (spp * scale < 3) {
            juce::Graphics g(img); g.setColour(colour); const float* d = c ? b.right() : b.left(); juce::Path p; const long i0 = std::max(0L, (long)std::floor(t0 * sr) - 1), i1 = std::min((long)b.frames() - 1, (long)std::ceil(t1 * sr) + 1);
            for (long i = i0; i <= i1; i++) { const float x = (float)(((double)i / sr - t0) * sr / spp), y = m - d[i] * k; if (i == i0) p.startNewSubPath(x, y); else p.lineTo(x, y); if (spp * scale < .18) g.fillRect(x - 2 * scale, y - 2 * scale, 4 * scale, 4 * scale); } g.strokePath(p, juce::PathStrokeType(1.4f * scale)); return;
        }
        juce::Image::BitmapData px(img, juce::Image::BitmapData::readWrite); const auto full = colour.getPixelARGB(); const int H = img.getHeight();
        for (int x = 0; x < img.getWidth(); x++) {
            const double f = t0 * sr + x * spp; if (f + spp < 0 || f >= peaks[(size_t)c].frames) continue; auto [lo, hi] = peaks[(size_t)c].range((int)std::max(0.0, f), (int)(f + std::max(1.0, spp)));
            float top = m - juce::jlimit(-1.f, 1.f, hi) * k, bottom = m - juce::jlimit(-1.f, 1.f, lo) * k; if (bottom - top < scale) bottom = top + scale;
            for (int y = std::max(0, (int)top); y < std::min(H, (int)std::ceil(bottom)); y++) { auto q = full; const float cover = std::min((float)y + 1, bottom) - std::max((float)y, top); if (cover < .999f) q.multiplyAlpha(juce::jlimit(0.f, 1.f, cover)); reinterpret_cast<juce::PixelARGB*>(px.getPixelPointer(x, y))->set(q); }
        }
    }
    void render(float scale) {
        const int w = getWidth(), h = getHeight(), top = kOv + kRul, n = (int)peaks.size(); if (w <= 0 || h <= top + 8) return;
        const int W = std::max(1, juce::roundToInt((float)w * scale)), Ho = juce::roundToInt((float)kOv * scale), Hw = std::max(1, juce::roundToInt((float)(h - top) * scale));
        if (ovImg.isNull()) { ovImg = juce::Image(juce::Image::ARGB, W, Ho, true, juce::SoftwareImageType()); for (int c = 0; c < n; c++) renderWave(ovImg, c, (float)(Ho / n * c), (float)(Ho / n), 0, e.duration(), juce::Colour(0xff5d7f82), scale); }
        const bool moved = wa != e.v0 || wb != e.v1; if (moved) { wa = e.v0; wb = e.v1; waveOk = selOk = false; }
        auto layer = [&](juce::Image& img, bool& ok, juce::Colour colour) { if (ok && img.getWidth() == W && img.getHeight() == Hw) return; if (img.getWidth() == W && img.getHeight() == Hw) img.clear(img.getBounds()); else img = juce::Image(juce::Image::ARGB, W, Hw, true, juce::SoftwareImageType()); const float ch = (float)Hw / (float)n; for (int c = 0; c < n; c++) renderWave(img, c, (float)c * ch + 2 * scale, ch - 4 * scale, e.v0, e.v1, colour, scale); ok = true; };
        layer(waveImg, waveOk, col::cool); if (e.hasSelection()) layer(selImg, selOk, juce::Colour(0xffffb3a4));
    }
    void resized() override { waveOk = selOk = false; ovImg = {}; }
    void paint(juce::Graphics& g) override {
        prepare(); const float scale = std::max(1.f, g.getInternalContext().getPhysicalPixelScaleFactor()); if (scale != sc) { sc = scale; waveOk = selOk = false; ovImg = {}; } render(scale);
        const float w = (float)getWidth(), h = (float)getHeight(), top = kOv + kRul; const int n = (int)peaks.size(); const float ch = (h - top) / (float)n; const bool sel = e.hasSelection(); const double dur = e.duration();
        g.fillAll(col::well);
        auto blit = [&](const juce::Image& img, float y, float hh) { g.setOpacity(1.f); g.drawImage(img, 0, (int)y, (int)w, (int)hh, 0, 0, img.getWidth(), img.getHeight()); };
        // overview
        if (ovImg.isValid()) blit(ovImg, 0, kOv);
        const float a = (float)(e.v0 / dur) * w, z = std::max(6.f, (float)((e.v1 - e.v0) / dur) * w); if (sel) { g.setColour(col::acc.withAlpha(.33f)); g.fillRect((float)(e.selA / dur) * w, 0.f, std::max(1.f, (float)((e.selB - e.selA) / dur) * w), (float)kOv); }
        g.setColour(col::ink.withAlpha(.08f)); g.fillRect(a, 0.f, z, (float)kOv); g.setColour(col::ink.withAlpha(.65f)); g.drawRect(juce::Rectangle<float>(a, 0, z, kOv), 1.f);
        // ruler: bars and beats once the tempo is known, seconds otherwise
        g.setColour(col::panel2); g.fillRect(0.f, (float)kOv, w, (float)kRul); g.setFont(cond(11));
        const double bpm = e.bpm, unit = bpm > 0 ? 60 / bpm : 1, len = e.v1 - e.v0; double st = 0;
        for (double q : bpm > 0 ? std::vector<double> { .25, .5, 1, 2, 4, 8, 16, 32, 64, 128, 256 } : std::vector<double> { .001, .002, .005, .01, .02, .05, .1, .2, .5, 1, 2, 5, 10, 20, 30, 60, 120, 300, 600 }) { st = q * unit; if (st / len * w > 52) break; }
        const double o = bpm > 0 ? e.down : 0;
        for (double i = std::floor((e.v0 - o) / st); o + i * st < e.v1; i += 1) {
            if (e.gridOn && e.grid()) break;
            const double t = o + i * st; const float x = std::round((float)X(t)); const double beat = i * st / unit; const bool bar = bpm > 0 && std::abs(beat / 4 - std::round(beat / 4)) < 1e-6;
            g.setColour(juce::Colour(0xff6d666b)); g.fillRect(x, kOv + 5.f, 1.f, kRul - 5.f); g.setColour(bar ? col::line2 : juce::Colour(0xff232024)); g.fillRect(x, top, 1.f, h - top);
            juce::String lab; if (bpm > 0) { const double b4 = std::floor(beat / 4 + 1e-9), rest = beat - b4 * 4; lab = juce::String((int)b4 + 1) + (rest > 1e-6 ? "." + num(rest + 1).replaceCharacter(',', '.') : juce::String()); } else lab = st < .1 ? juce::String(juce::roundToInt(t * 1000)) + " ms" : num(t) + " s";
            g.setColour(col::ink2); g.drawText(lab, juce::Rectangle<float>(x + 4, (float)kOv, 60, (float)kRul), juce::Justification::centredLeft, false);
        }
        for (int c = 0; c < n; c++) { const float y = top + (float)c * ch; if (sel) { g.setColour(col::acc.withAlpha(.15f)); g.fillRect((float)X(e.selA), y, (float)(X(e.selB) - X(e.selA)), ch); } g.setColour(juce::Colour(0xff2f2b31)); g.fillRect(0.f, std::round(y + ch / 2), w, 1.f); if (c) { g.setColour(col::panel2); g.fillRect(0.f, y, w, 1.f); } }
        if (waveImg.isValid()) {
            const auto area = juce::Rectangle<float>(0, top, w, h - top).getSmallestIntegerContainer(), marked = juce::Rectangle<float>((float)X(e.selA), top, (float)(X(e.selB) - X(e.selA)), h - top).getSmallestIntegerContainer().getIntersection(area);
            { juce::Graphics::ScopedSaveState save(g); if (sel) g.excludeClipRegion(marked); blit(waveImg, top, h - top); }
            if (sel && selImg.isValid()) { juce::Graphics::ScopedSaveState save(g); g.reduceClipRegion(marked); blit(selImg, top, h - top); }
        }
        if (n > 1) { g.setColour(col::ink3); g.setFont(cond(11)); for (int c = 0; c < n; c++) g.drawText(c ? "R" : "L", juce::Rectangle<float>(6, top + (float)c * ch + 3, 14, 14), juce::Justification::centredLeft, false); }
        for (size_t i = 0; i < e.cuts.size(); i++) { const float x = std::round((float)X(e.cuts[i])); if (x < -20 || x > w) continue; g.setColour(col::warn); g.fillRect(x, (float)kOv, 1.f, h - kOv); g.fillRoundedRectangle(x, kOv + 2.f, 18, 14, 2); g.setColour(juce::Colour(0xff2b2210)); g.setFont(cond(11)); g.drawText(juce::String((int)i + 1), juce::Rectangle<float>(x, kOv + 2.f, 18, 14), juce::Justification::centred, false); }
        if (sel) { g.setColour(col::acc); for (double t : { e.selA, e.selB }) g.fillRect(std::round((float)X(t)), top, 1.f, h - top); }
        const float cx = std::round((float)X(e.cursor)); g.setColour(col::ink); for (float y = top; y < h; y += 6) g.fillRect(cx, y, 1.f, 3.f);
        if (e.gridOn) e.paintGrid(g, getWidth(), getHeight());
        if (e.playing && playX >= 0) { g.setColour(col::acc); g.fillRect((float)playX, (float)kOv, 1.5f, h - kOv); }
    }
    /** nearest zero crossing, so that selections and cuts do not click */
    double snapZero(double t) const {
        const auto& b = e.buffer(); const float* d = b.left(); const long n = b.frames(), i = juce::jlimit(0L, n, std::lround(t * b.sampleRate)), R = std::min(220L, std::lround((e.v1 - e.v0) / std::max(1, getWidth()) * b.sampleRate * 4));
        for (long k = 0; k < R; k++) for (long j : { i - k, i + k }) if (j > 0 && j < n && (d[j] >= 0) != (d[j - 1] >= 0)) return (double)j / b.sampleRate;
        return (double)i / b.sampleRate;
    }
    int cutAt(juce::Point<float> p) const { for (size_t i = 0; i < e.cuts.size(); i++) { const double x = X(e.cuts[i]); if (std::abs(x - p.x) < 5 || (p.y >= kOv && p.y < kOv + kRul && p.x >= x - 2 && p.x < x + 18)) return (int)i; } return -1; }
    void mouseDown(const juce::MouseEvent& ev) override {
        e.grabKeyboardFocus(); const auto p = ev.position; drag = None; moved = false; const double dur = e.duration();
        if (e.gridOn && e.gridDown(ev)) return;
        if (ev.mods.isPopupMenu()) { auto m = e.contextMenu(T(p.x)); m.showMenuAsync(juce::PopupMenu::Options()); return; }
        if (ev.mods.isMiddleButtonDown()) { drag = Pan; anchor = e.v0; return; }
        if (p.y < kOv) { drag = Over; const double len = e.v1 - e.v0, t = p.x / getWidth() * dur; grab = t >= e.v0 && t <= e.v1 ? t - e.v0 : len / 2; e.setView(t - grab, t - grab + len); return; }
        if (const int c = cutAt(p); c >= 0 && p.y < kOv + kRul) { drag = Cut; cutIdx = (size_t)c; grab = X(e.cuts[cutIdx]) - p.x; cutsBefore = e.cuts; return; }
        drag = Select; const float tol = 6; anchor = T(p.x); adjust = false;
        if (e.hasSelection() && std::abs(X(e.selA) - p.x) < tol) { anchor = e.selB; adjust = true; } else if (e.hasSelection() && std::abs(X(e.selB) - p.x) < tol) { anchor = e.selA; adjust = true; } else if (ev.mods.isShiftDown()) { anchor = e.hasSelection() ? (std::abs(e.selA - anchor) < std::abs(e.selB - anchor) ? e.selB : e.selA) : e.cursor; adjust = true; }
        anchor = juce::jlimit(0.0, dur, anchor);
    }
    void mouseDrag(const juce::MouseEvent& ev) override {
        if (e.gridDrag(ev)) return;
        const auto p = ev.position; if (!moved && std::abs(ev.getDistanceFromDragStartX()) < 3 && std::abs(p.x - ev.mouseDownPosition.x) < 3) return; moved = true; const double dur = e.duration();
        if (drag == Pan) { const double len = e.v1 - e.v0, d = (ev.mouseDownPosition.x - p.x) / getWidth() * len; e.setView(anchor + d, anchor + d + len); }
        else if (drag == Over) { const double len = e.v1 - e.v0, t = p.x / getWidth() * dur; e.setView(t - grab, t - grab + len); }
        else if (drag == Cut) { double t = juce::jlimit(.001, dur - .001, T(p.x + grab)); if (!ev.mods.isAltDown()) t = snapZero(t); e.cuts[cutIdx] = t; e.s.hint("Schnitt " + juce::String((int)cutIdx + 1) + ": " + secs(t)); repaint(); }
        else if (drag == Select) {
            const bool alt = ev.mods.isAltDown(); const double a = alt ? anchor : snapZero(anchor);
            if (p.x > getWidth() - 8) e.setView(e.v0 + (e.v1 - e.v0) * .02, e.v1 + (e.v1 - e.v0) * .02); else if (p.x < 8) e.setView(e.v0 - (e.v1 - e.v0) * .02, e.v1 - (e.v1 - e.v0) * .02);
            const double b = juce::jlimit(0.0, dur, T(p.x)); e.select(a, alt ? b : snapZero(b));
        }
    }
    void mouseUp(const juce::MouseEvent& ev) override {
        e.gridUp(); const auto d = drag; drag = None;
        if (d == Cut) { if (!moved) { std::vector<double> t { 0 }; t.insert(t.end(), e.cuts.begin(), e.cuts.end()); t.push_back(e.duration()); e.select(t[cutIdx + 1], t[cutIdx + 2]); e.play(); return; } std::sort(e.cuts.begin(), e.cuts.end()); if (e.cuts != cutsBefore) { auto now = e.cuts; e.cuts = cutsBefore; e.push("Schnitt verschieben"_u, e.hist[(size_t)e.at].buf, now); } }
        else if (d == Select && !moved && !adjust) { e.selA = e.selB = 0; e.cursor = snapZero(anchor); e.refresh(); }
        juce::ignoreUnused(ev);
    }
    void mouseDoubleClick(const juce::MouseEvent& ev) override {      // the slice under the mouse
        if (ev.position.y < kOv + kRul) return; std::vector<double> b { 0 }; b.insert(b.end(), e.cuts.begin(), e.cuts.end()); b.push_back(e.duration()); const double t = T(ev.position.x); for (size_t i = b.size() - 1; i-- > 0;) if (b[i] <= t) { e.select(b[i], b[i + 1]); break; }
    }
    void mouseMove(const juce::MouseEvent& ev) override {
        if (e.gridOn && e.gridHover(ev)) return setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
        const auto p = ev.position; const bool edge = e.hasSelection() && p.y > kOv + kRul && (std::abs(X(e.selA) - p.x) < 6 || std::abs(X(e.selB) - p.x) < 6);
        setMouseCursor(p.y < kOv ? juce::MouseCursor::PointingHandCursor : edge || cutAt(p) >= 0 ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::IBeamCursor);
        e.s.hint(secs(juce::jlimit(0.0, e.duration(), T(p.x))) + ", ziehen wählt aus, Strg+Mausrad zoomt"_u);
    }
    void mouseWheelMove(const juce::MouseEvent& ev, const juce::MouseWheelDetails& w) override {
        const double len = e.v1 - e.v0;
        if (ev.mods.isCommandDown()) e.zoom(std::exp(w.deltaY * 1.2), T(ev.position.x));
        else { const double m = (std::abs(w.deltaX) > std::abs(w.deltaY) ? -w.deltaX : -w.deltaY) * len * .4; e.setView(e.v0 + m, e.v1 + m); }
    }
    void mouseMagnify(const juce::MouseEvent& ev, float f) override { e.zoom(f, T(ev.position.x)); }
};

/* ---------- editor ---------- */
SampleEditor::SampleEditor(Session& x, std::string sid, int64_t uid) : View(x), id(std::move(sid)), clip(uid) {
    setName("Sample-Editor"); synced = s.p().sample(id); jassert(synced); if (synced->bpm > 0) bpm = synced->bpm; hist.push_back({ "Original", synced, {}, bpm, down }); v1 = duration();
    canvas = std::make_unique<Canvas>(*this); addAndMakeVisible(*canvas);
    auto add = [this](std::vector<std::unique_ptr<Btn>>& row, const char* ic, const juce::String& t, const juce::String& tip, std::function<void()> f) { row.push_back(std::make_unique<Btn>(ic, t, tip, std::move(f))); addAndMakeVisible(*row.back()); return row.back().get(); };
    auto pop = [this](juce::PopupMenu (SampleEditor::*m)(), std::vector<std::unique_ptr<Btn>>& row, const char* ic, const juce::String& t, const juce::String& tip) { row.push_back(std::make_unique<Btn>(ic, t, tip, nullptr)); auto* b = row.back().get(); b->onClick = [this, m, b] { (this->*m)().showMenuAsync(juce::PopupMenu::Options().withTargetComponent(b)); }; addAndMakeVisible(*b); return b; };
    playB = add(row1, "play", "", "Abspielen (Eingabe)", [this] { playToggle(); });
    loopB = add(row1, "loop", "", "Auswahl wiederholen", [this] { loop = !loop; loopB->setToggleState(loop, juce::dontSendNotification); if (playing) play(); });
    undoB = add(row1, "undo", "", "Rückgängig (Strg+Z)"_u, [this] { undo(); }); redoB = add(row1, "redo", "", "Wiederholen (Strg+Y)", [this] { redo(); });
    add(row1, "minus", "", "Verkleinern", [this] { zoom(1 / 1.7); }); add(row1, "plus", "", "Vergrößern"_u, [this] { zoom(1.7); }); add(row1, "full", "", "Alles zeigen", [this] { setView(0, duration()); }); add(row1, "zoom", "", "Auf Auswahl zoomen", [this] { zoomSelection(); });
    pop(&SampleEditor::sendMenu, row1, "export", "Senden an", "Als Sampler-Channel oder in die Playlist");
    clipB = add(row1, nullptr, "Im Clip ersetzen", "Als neues Sample speichern und im Clip einsetzen", [this] { replaceInClip(); });
    add(row1, nullptr, "Speichern als …"_u, "Als neues Sample speichern", [this] { ask("Als neues Sample speichern", sampleName() + " bearbeitet", [p = juce::Component::SafePointer<SampleEditor>(this)](juce::String n) { if (p && n.trim().isNotEmpty()) p->saveAs(utf8(n.trim())); }); });
    saveB = add(row1, "save", "Speichern", "Sample überall im Projekt ersetzen"_u, [this] { save(); });
    for (auto& b : row1) b->ghost = true; saveB->ghost = false; saveB->onColour = col::btnHi;
    add(row2, nullptr, "Normalisieren", "Auf Vollpegel bringen", [this] { normalize(); });
    add(row2, nullptr, "Pegel", "Pegel ändern", [this] { ask("Pegel ändern", "-3", [p = juce::Component::SafePointer<SampleEditor>(this)](juce::String t) { if (p && t.containsAnyOf("0123456789")) p->gainDb(t.replaceCharacter(',', '.').getDoubleValue()); }, "In Dezibel, zum Beispiel -6 oder +3"); });
    add(row2, nullptr, "Einblenden", "Auswahl einblenden", [this] { fadeIn(); }); add(row2, nullptr, "Ausblenden", "Auswahl ausblenden", [this] { fadeOut(); }); add(row2, nullptr, "Umkehren", "Rückwärts abspielen"_u, [this] { reverse(); });
    add(row2, nullptr, "Zuschneiden", "Auf Auswahl zuschneiden (Strg+T)", [this] { crop(); }); add(row2, nullptr, "Stille", "Auswahl stumm machen", [this] { silenceSelection(); });
    pop(&SampleEditor::stretchMenu, row2, nullptr, "Dehnen", "Länge und Tonhöhe"_u); pop(&SampleEditor::tempoMenu, row2, nullptr, "Tempo/Tonart", "Tempo, Tonart und erste Eins erkennen"); pop(&SampleEditor::sliceMenu, row2, nullptr, "Slices", "Zerlegen"); pop(&SampleEditor::toolMenu, row2, nullptr, "Mehr", "Weitere Werkzeuge");
    for (size_t i = 0; i < 5; i++) add(row3, nullptr, " ", "", [this, i] { if (i < offered.size()) setTempo(offered[i]); });
    for (auto& b : row3) { b->onColour = col::btnHi; b->setVisible(false); }
    buildGridBar(); adoptGrid();
    setSize(860, 440); refresh(); if (song::takeCheckRequest(id)) startCheck();
}
/** half, double and the other candidates of the detector; the one closest to the project tempo is marked */
void SampleEditor::offerTempos() {
    std::vector<double> t; auto add = [&](double v) { if (v < 40 || v > 300 || t.size() >= row3.size() || std::abs(v / bpm - 1) < .02) return; for (double o : t) if (std::abs(o / v - 1) < .02) return; t.push_back(std::round(v * 100) / 100); };
    if (bpm > 0) { add(bpm / 2); add(bpm * 2); bool known = false; for (double c : candidates) known |= std::abs(c / bpm - 1) < .02 || std::abs(c / bpm - 2) < .04 || std::abs(c / bpm - .5) < .01; if (known) for (double c : candidates) add(c); }
    std::vector<double> all { bpm, bpm / 2, bpm * 2 }; const double match = tk::st::matchingTempo(all, s.p().tempo); bool relayout = offered.empty() != t.empty(); offered = t;
    for (size_t i = 0; i < row3.size(); i++) {
        auto& b = *row3[i]; const bool on = i < t.size(); relayout |= b.isVisible() != on; b.setVisible(on); if (!on) continue;
        const auto label = (std::abs(t[i] / bpm - .5) < .01 ? "½ "_u : std::abs(t[i] / bpm - 2) < .04 ? "2× "_u : juce::String()) + num(t[i]) + " BPM"; relayout |= label != b.getButtonText(); b.setButtonText(label); b.setTooltip("Tempo auf " + num(t[i]) + " BPM setzen"); b.setToggleState(std::abs(t[i] - match) < .005, juce::dontSendNotification);
    }
    if (relayout) layoutBars();
}
SampleEditor::~SampleEditor() { analysis.reset(); gridDragging.reset(); tapping.reset(); if (worker.joinable()) worker.join(); if (playing && s.stopPreview) s.stopPreview(); }
juce::Component& SampleEditor::waveArea() { return *canvas; }
int SampleEditor::waveWidth() const { return canvas->getWidth(); }
void SampleEditor::canvasRepaint() { canvas->repaint(); }
juce::String SampleEditor::sampleName() const { const auto x = s.p().sample(id); return x ? str(x->name) : str(buffer().name); }

void SampleEditor::resized() { layoutBars(); }
void SampleEditor::layoutBars() {
    auto r = getLocalBounds().reduced(6, 0); r.removeFromTop(4);
    auto flow = [&](std::vector<std::unique_ptr<Btn>>& row, std::initializer_list<Btn*> right, int h = 26) {
        int x = r.getX(), y = r.getY();
        for (auto& b : row) { if (!b->isVisible() || std::find(right.begin(), right.end(), b.get()) != right.end()) continue; const int w = b->getButtonText().isEmpty() ? 28 : b->idealWidth(); if (x + w > r.getRight()) { x = r.getX(); y += h + 3; } b->setBounds(x, y, w, h); x += w + 3; }
        int total = 0; for (auto* b : right) if (b && b->isVisible()) total += b->idealWidth() + 3;
        if (total) { if (x + total > r.getRight()) { x = r.getX(); y += h + 3; } x = std::max(x, r.getRight() - total + 3); for (auto* b : right) if (b && b->isVisible()) { const int w = std::min(b->idealWidth(), r.getRight() - x); b->setBounds(x, y, w, h); x += w + 3; } }
        r.setTop(y + h + 4);
    };
    Btn* send = row1[8].get(); Btn* as = row1[10].get(); flow(row1, { send, clipB, as, saveB }); if (gridOn) { if (check) flow(row5, {}, 40); else flow(row4, {}); } else { flow(row2, {}); if (!offered.empty()) flow(row3, {}); }
    statusArea = r.removeFromBottom(22); canvas->setBounds(r.withX(0).withWidth(getWidth()));
}
void SampleEditor::paint(juce::Graphics& g) { g.fillAll(col::panel); g.setColour(col::ink2); g.setFont(cond(12.5f)); g.drawText(status, statusArea, juce::Justification::centredLeft, true); }

void SampleEditor::refresh() {
    const auto& b = buffer(); juce::String t = secs(b.seconds()) + ", " + num(b.sampleRate / 1000, 1) + " kHz, " + (b.ch[1].empty() ? "Mono" : "Stereo");
    if (bpm > 0) t << ", " << num(bpm) << " BPM"; if (found.root >= 0) t << ", " << song::keyText(found.root, found.minor, found.confidence); if (!cuts.empty()) t << ", " << (int)cuts.size() + 1 << " Slices";
    t << (hasSelection() ? ". Auswahl " + secs(selB - selA) + " ab " + secs(selA) : ". Cursor " + secs(cursor)); if (working) t = status;
    if (gridOn) t = gridStatus(); status = t; repaint(statusArea); undoB->setEnabled(at > 0 && !working); redoB->setEnabled(at < (int)hist.size() - 1 && !working); undoB->setTooltip(at > 0 ? "Rückgängig: "_u + hist[(size_t)at].label : "Rückgängig"_u);
    const bool own = !builtin(), hasClip = clip && s.clip(clip) && s.clip(clip)->type == tk::PClip::Audio; const bool relayout = saveB->isVisible() != own || clipB->isVisible() != hasClip; saveB->setVisible(own); saveB->setEnabled(dirty()); saveB->setToggleState(dirty(), juce::dontSendNotification); clipB->setVisible(hasClip); playB->setIcon(playing ? "stop" : "play");
    if (relayout) layoutBars();
    offerTempos(); if (gridOn) { for (auto& b : row3) b->setVisible(false); undoB->setEnabled(s.undoLabel().isNotEmpty()); redoB->setEnabled(s.redoLabel().isNotEmpty()); undoB->setTooltip("Rückgängig: "_u + s.undoLabel()); } gridB->setToggleState(gridOn, juce::dontSendNotification);
    const auto title = (dirty() ? "• "_u : juce::String()) + sampleName(); if (title != getName()) { setName(title); if (auto* p = getParentComponent()) p->repaint(); }
    canvas->repaint();
}
void SampleEditor::select(double a, double b) { a = juce::jlimit(0.0, duration(), a); b = juce::jlimit(0.0, duration(), b); selA = std::min(a, b); selB = std::max(a, b); cursor = selA; refresh(); }
void SampleEditor::setView(double a, double b) { const double mn = std::min(duration(), 32 / buffer().sampleRate), len = juce::jlimit(mn, duration(), b - a); v0 = juce::jlimit(0.0, duration() - len, a); v1 = v0 + len; canvas->repaint(); }
void SampleEditor::zoom(double k, double t) { if (t < 0) t = (v0 + v1) / 2; setView(t - (t - v0) / k, t + (v1 - t) / k); }

/* ---------- history ---------- */
void SampleEditor::go(int i) {
    const double was = duration(); const bool all = v0 == 0 && std::abs(v1 - was) < 1e-6; at = i; cuts = hist[(size_t)at].cuts; bpm = hist[(size_t)at].bpm; down = hist[(size_t)at].down; canvas->invalidate(); stopPlaying();
    if (std::abs(was - duration()) > 1e-6) selA = selB = 0; cursor = std::min(cursor, duration()); if (all) setView(0, duration()); else setView(v0, v1); refresh();
}
void SampleEditor::keep() { auto& h = hist[(size_t)at]; h.cuts = cuts; h.bpm = bpm; h.down = down; }
/** a tempo found or typed now also holds for the other steps of the same length that had none */
void SampleEditor::learnTempo() { for (auto& h : hist) if (h.bpm <= 0 && h.buf->frames() == buffer().frames()) { h.bpm = bpm; h.down = down; } }
void SampleEditor::push(const juce::String& label, tk::SamplePtr b, std::vector<double> nc, const Retime& retime) {
    if (b->file) { auto bare = std::make_shared<tk::Sample>(*b); bare->file.reset(); bare->fileType.clear(); b = bare; }   // edited audio is no longer the file
    keep(); double t = bpm, d = down; if (retime) retime(t, d); hist.resize((size_t)at + 1); if (saved > at) saved = -1;
    if (hist.size() > 24) { hist.erase(hist.begin() + 1); at--; saved = saved > 1 ? saved - 1 : saved == 1 ? -1 : saved; }
    hist.push_back({ label, std::move(b), std::move(nc), t, d }); go(at + 1);
}
void SampleEditor::undo() { if (gridOn) { gridDragging.reset(); tapping.reset(); s.undo(); refresh(); return; } if (working || at <= 0) return; keep(); go(at - 1); }
void SampleEditor::redo() { if (gridOn) { s.redo(); refresh(); return; } if (working || at >= (int)hist.size() - 1) return; keep(); go(at + 1); }
/** heavy work (long songs) runs on a thread; work() returns what to do on the message thread */
void SampleEditor::job(const juce::String& label, std::function<std::function<void()>()> work) {
    if (working) return;
    if (buffer().seconds() < 20) { try { work()(); } catch (const std::exception& e) { s.toast("Das hat nicht geklappt: "_u + str(e.what())); } return; }
    if (worker.joinable()) worker.join(); working = true; status = label + " …"_u; repaint(statusArea); undoB->setEnabled(false); redoB->setEnabled(false);
    worker = std::thread([p = juce::Component::SafePointer<SampleEditor>(this), work] { std::function<void()> done; juce::String err; try { done = work(); } catch (const std::exception& e) { err = str(e.what()); } juce::MessageManager::callAsync([p, done, err] { if (!p) return; p->working = false; if (done) done(); else p->s.toast("Das hat nicht geklappt: "_u + err); p->refresh(); }); });
}
void SampleEditor::apply(const juce::String& label, Op op, bool keepCuts, Retime retime) {
    const double a = hasSelection() ? selA : 0, z = hasSelection() ? selB : duration();
    job(label, [this, label, op, keepCuts, retime, a, z, b = hist[(size_t)at].buf, c = cuts] { auto r = op(*b, a, z); return std::function<void()>([this, label, keepCuts, retime, r, c] { std::vector<double> nc; if (keepCuts) for (double t : c) if (t < r->seconds()) nc.push_back(t); push(label, r, nc, retime); }); });
}
/** run fn on the selected part only and put the result back in its place */
void SampleEditor::splice(const juce::String& label, std::function<tk::SamplePtr(const tk::Sample&)> fn, bool keepCuts, Retime retime) {
    apply(label, [fn](const tk::Sample& b, double a, double z) -> tk::SamplePtr { const long i = frameAt(b, a), j = frameAt(b, z); if (i == 0 && j == b.frames()) return fn(b); return join(b, i, *fn(*tk::st::trim(b, a, z)), j); }, keepCuts, std::move(retime));
}
void SampleEditor::normalize() { apply("Normalisieren", [](const tk::Sample& b, double a, double z) { return tk::st::normalize(b, .985f, a, z); }); }
void SampleEditor::gainDb(double db) { const float g = std::pow(10.f, (float)juce::jlimit(-80.0, 40.0, db) / 20); apply("Pegel", [g](const tk::Sample& b, double a, double z) { return tk::st::gain(b, g, a, z); }); }
void SampleEditor::invert() { apply("Phase umkehren", [](const tk::Sample& b, double a, double z) { return tk::st::gain(b, -1, a, z); }); }
void SampleEditor::fadeIn() { apply("Einblenden", [](const tk::Sample& b, double a, double z) { return tk::st::fadeIn(b, a, z); }); }
void SampleEditor::fadeOut() { apply("Ausblenden", [](const tk::Sample& b, double a, double z) { return tk::st::fadeOut(b, a, z); }); }
void SampleEditor::reverse() { splice("Umkehren", [](const tk::Sample& b) { return tk::reversed(b); }, true); }
void SampleEditor::crop() { if (!hasSelection()) return s.toast("Erst einen Bereich auswählen"_u); apply("Zuschneiden", [](const tk::Sample& b, double a, double z) { return tk::st::trim(b, a, z); }, false); }
void SampleEditor::silenceSelection() { if (!hasSelection()) return s.toast("Erst einen Bereich auswählen"_u); apply("Stille", [](const tk::Sample& b, double a, double z) { return tk::st::silence(b, a, z); }); }
void SampleEditor::copySelection() { if (!hasSelection()) return; clipboard() = tk::st::trim(buffer(), selA, selB); s.hint("Auswahl kopiert"); }
void SampleEditor::cutSelection() { if (!hasSelection() || selB - selA > duration() - .001) return; const double a = selA; apply("Löschen"_u, [](const tk::Sample& b, double x, double z) { return tk::st::cutOut(b, x, z); }, false); cursor = a; selA = selB = 0; refresh(); }
void SampleEditor::paste() { if (!clipboard()) return; const double t = cursor; apply("Einfügen"_u, [t, c = clipboard()](const tk::Sample& b, double, double) { return tk::st::insertAt(b, *c, t); }, false); }
void SampleEditor::toMono() { if (buffer().ch[1].empty()) return; apply("Zu Mono", [](const tk::Sample& b, double, double) { return tk::st::toMono(b); }); }
void SampleEditor::toStereo() { if (!buffer().ch[1].empty()) return; apply("Zu Stereo", [](const tk::Sample& b, double, double) { return tk::st::toStereo(b); }); }
void SampleEditor::swapChannels() { apply("Kanäle tauschen"_u, [](const tk::Sample& b, double, double) { return tk::st::swapStereo(b); }); }
void SampleEditor::removeDc() { apply("Gleichspannung entfernen", [](const tk::Sample& b, double, double) { return tk::st::dcRemove(b); }); }
void SampleEditor::denoise(double amount) { const bool sel = hasSelection(); apply("Rauschen mindern", [amount, sel](const tk::Sample& b, double a, double z) { return tk::st::denoise(b, amount, sel ? a : 0, sel ? z : 0); }); }
void SampleEditor::noiseGate(double db) { apply("Noise Gate", [db](const tk::Sample& b, double, double) { return tk::st::gate(b, (float)db); }); }
void SampleEditor::trimSilence() {
    apply("Stille entfernen", [](const tk::Sample& b, double, double) -> tk::SamplePtr { const float th = std::pow(10.f, -54.f / 20) * std::max(.05f, tk::st::peakLevel(b)); long a = b.frames(), z = 0; for (int c = 0; c < (b.ch[1].empty() ? 1 : 2); c++) { const auto& d = b.ch[c]; long i = 0, j = (long)d.size() - 1; while (i < (long)d.size() && std::abs(d[(size_t)i]) < th) i++; while (j > i && std::abs(d[(size_t)j]) < th) j--; a = std::min(a, i); z = std::max(z, j + 1); } return z > a ? tk::st::trim(b, (double)a / b.sampleRate, (double)z / b.sampleRate) : std::make_shared<tk::Sample>(b); }, false);
}
void SampleEditor::seamlessLoop() { apply("Nahtloser Loop", [](const tk::Sample& b, double a, double z) { return tk::st::crossfadeLoop(b, a, z, std::min(.25, (z - a) * .12)); }, false); loop = true; loopB->setToggleState(true, juce::dontSendNotification); }
void SampleEditor::stretch(double ratio, double semi) {
    ratio = juce::jlimit(.1, 10.0, ratio); semi = juce::jlimit(-36.0, 36.0, semi); const bool whole = !hasSelection() || selB - selA > duration() - 1e-4;
    splice("Dehnen", [ratio, semi](const tk::Sample& b) { return tk::stretched(b, ratio, semi); }, false, whole ? Retime([ratio](double& t, double& d) { if (t > 0) { t = std::round(t / ratio * 100) / 100; d *= ratio; } }) : Retime());
}
void SampleEditor::toProjectTempo() {
    const double to = s.p().tempo; if (bpm <= 0 || to <= 0) return; const double ratio = bpm / to; selA = selB = 0;
    splice("Auf Projekttempo", [ratio](const tk::Sample& b) { return tk::stretched(b, ratio, 0); }, false, [to, ratio](double& t, double& d) { t = to; d *= ratio; });
}
/* ---------- analysis ---------- */
void SampleEditor::detectTempo() {
    const bool sel = hasSelection(); const double a = selA, z = selB;
    job("Tempo erkennen", [this, sel, a, z, b = hist[(size_t)at].buf] { const tk::SamplePtr x = sel ? tk::st::trim(*b, a, z) : b; const auto c = tk::st::tempoCandidates(*x); const double t = c.empty() ? 0 : c[0], d = t > 0 ? tk::st::detectDownbeat(*x, t) : 0; return std::function<void()>([this, c, t, d, sel, a] { candidates = c; if (t <= 0) return s.toast("Kein eindeutiges Tempo gefunden"); bpm = t; down = std::fmod(d + (sel ? a : 0), 240 / t); learnTempo(); refresh(); s.toast("Tempo: " + num(t) + " BPM"); }); });
}
void SampleEditor::detectKey() {
    job("Tonart erkennen", [this, b = hist[(size_t)at].buf] { const auto k = tk::st::detectKey(*b); return std::function<void()>([this, k] { found = k; refresh(); if (k.root < 0) s.toast("Keine Tonart gefunden"); else s.toast(song::keyText(k.root, k.minor, k.confidence)); }); });
}
void SampleEditor::setTempo(double t) { if (t < 20 || t > 400) return; bpm = t; down = std::fmod(down, 240 / t); learnTempo(); refresh(); }
void SampleEditor::setFirstBar(double t) { if (bpm <= 0) return; down = std::fmod(t, 240 / bpm); learnTempo(); refresh(); }
void SampleEditor::cutBeforeFirstBar() {
    if (bpm <= 0) return; const double d = down; if (d < .002 || d >= duration()) return s.toast("Die erste Eins liegt schon am Anfang"); selA = selB = 0;
    apply("Auf erste Eins schneiden", [d](const tk::Sample& b, double, double) { return tk::st::trim(b, d); }, false, [](double&, double& x) { x = 0; });
}
/* ---------- slicing ---------- */
void SampleEditor::slicesAtOnsets(double sens) {
    job("Anschläge suchen"_u, [this, sens, b = hist[(size_t)at].buf] { auto t = tk::st::detectOnsets(*b, sens); std::erase_if(t, [](double v) { return v <= .01; }); return std::function<void()>([this, t] { push("Slices an Anschlägen"_u, hist[(size_t)at].buf, t); s.hint(juce::String((int)cuts.size() + 1) + " Slices"); }); });
}
void SampleEditor::slicesOnGrid(double beats) {
    auto cut = [this, beats] { const double step = 60 / bpm * beats; std::vector<double> t; for (double v = std::fmod(down, step); v < duration() - .01 && t.size() < 511; v += step) if (v > .01) t.push_back(v); push("Slices im Raster", hist[(size_t)at].buf, t); };
    if (bpm > 0) return cut();
    job("Tempo erkennen", [this, cut, b = hist[(size_t)at].buf] { const double t = tk::st::detectBpm(*b), d = t > 0 ? tk::st::detectDownbeat(*b, t) : 0; return std::function<void()>([this, cut, t, d] { bpm = t > 0 ? t : s.p().tempo; down = d; learnTempo(); cut(); }); });
}
void SampleEditor::sliceAtTime(double t) { if (t <= .001 || t >= duration() - .001) return; auto c = cuts; c.push_back(canvas->snapZero(t)); std::sort(c.begin(), c.end()); c.erase(std::unique(c.begin(), c.end()), c.end()); push("Schnitt setzen", hist[(size_t)at].buf, c); }
void SampleEditor::clearSlices() { if (!cuts.empty()) push("Schnitte entfernen", hist[(size_t)at].buf, {}); }
void SampleEditor::saveSlices() {
    if (cuts.empty()) return; const auto parts = tk::st::sliceAt(buffer(), cuts); const auto base = sampleName();
    s.edit("Slices speichern", Samples, [&](tk::Project& q) { for (size_t i = 0; i < parts.size(); i++) { auto x = std::make_shared<tk::Sample>(*parts[i]); x->id = tk::ops::freshId("s"); x->name = utf8(base + " " + juce::String((int)i + 1).paddedLeft('0', 2)); x->cat.clear(); tk::ops::addSample(q, x); } });
    s.toast(juce::String((int)parts.size()) + " Samples unter „Eigene Samples“"_u);
}
void SampleEditor::slicesToChannels() {
    if (cuts.empty()) return; if (cuts.size() > 63) return s.toast("Höchstens 64 Slices auf Channels verteilen"_u);
    const auto parts = tk::st::sliceAt(buffer(), cuts); const double k = (bpm > 0 ? bpm : s.p().tempo) / 60 * tk::kPPQ; std::vector<double> t { 0 }; t.insert(t.end(), cuts.begin(), cuts.end()); t.push_back(duration()); const auto base = sampleName(); std::string pid;
    s.edit("Slices auf Channels", Channels | Patterns | Notes | Samples, [&](tk::Project& q) {
        const int p = tk::ops::addPattern(q, utf8(base)); pid = q.patterns[(size_t)p].id;
        for (size_t i = 0; i < parts.size(); i++) {
            auto x = std::make_shared<tk::Sample>(*parts[i]); x->id = tk::ops::freshId("s"); x->name = utf8(base + " " + juce::String((int)i + 1).paddedLeft('0', 2)); x->cat.clear(); const auto nid = tk::ops::addSample(q, x);
            const int c = addSamplerChannel(q, nid, x->name); if (c < 0) return; auto& ch = q.channels[(size_t)c]; ch.color = q.patterns[(size_t)p].color;
            if (const auto* def = s.instrument("sampler")) if (const int one = def->index("one"); one >= 0) ch.params[(size_t)one] = 1;
            const double a = std::round(t[i] * k), e = std::round(t[i + 1] * k); tk::PNote n {}; n.t = a; n.d = std::max(6.0, e - a); n.key = 60; n.vel = .8f; n.uid = tk::newUid(); q.patterns[(size_t)p].notes[(size_t)c].push_back(n);
        }
    });
    s.ui.pattern = pid; s.ui.source = { tk::PClip::Pattern, pid }; s.uiChanged(); s.toast(juce::String((int)parts.size()) + " Channels und ein Pattern angelegt"); s.openView("rack");
}
void SampleEditor::openInSlicer() {
    if (cuts.empty()) return; const auto base = sampleName(); std::string cid;
    s.edit("Slicer-Channel", Channels | Samples, [&](tk::Project& q) {
        const auto sid = currentId(q); const int c = tk::ops::addChannel(q, "slicer"); if (c < 0) return; auto& ch = q.channels[(size_t)c]; ch.name = utf8(base); cid = ch.id;
        juce::Array<juce::var> a { 0.0 }; for (double t : cuts) a.add(t / duration()); auto* o = new juce::DynamicObject; o->setProperty("sample", str(sid)); o->setProperty("slices", a); ch.data = utf8(juce::JSON::toString(juce::var(o), true));
    });
    if (cid.empty()) return; s.ui.channel = cid; s.uiChanged(); s.openPlugin({ cid, -1, {} });
}

/* ---------- saving ---------- */
std::string SampleEditor::store(tk::Project& q, const juce::String& n) const { auto x = std::make_shared<tk::Sample>(buffer()); x->id = tk::ops::freshId("s"); x->name = utf8(n); x->cat.clear(); return tk::ops::addSample(q, x); }
/** the id that stands for what is on screen: the sample itself, or a new one if it was edited */
std::string SampleEditor::currentId(tk::Project& q) const { return at == 0 || (at == saved && q.sample(id)) ? id : store(q, sampleName() + " bearbeitet"); }
void SampleEditor::refit(tk::Project& q, tk::PClip& c, double sec) const {
    const double speed = c.stretch ? (c.rate > 0 ? c.rate : 1) : (c.rate > 0 ? c.rate : 1) * std::exp2(c.pitch / 12.0), len = std::round(sec * q.tempo / 60 * tk::kPPQ / speed);
    c.off = std::min(c.off, std::max(0.0, len - 6)); c.d = std::max(6.0, std::min(c.d, len - c.off)); c.fadeIn = juce::jlimit(0.0, c.d, c.fadeIn); c.fadeOut = juce::jlimit(0.0, c.d - c.fadeIn, c.fadeOut);
}
void SampleEditor::bind(tk::Project& q, const std::string& nid, bool channels) const {
    for (auto& c : q.clips) if (c.uid == clip && c.type == tk::PClip::Audio) { c.sample = nid; refit(q, c, buffer().seconds()); return; }
    if (!channels) return;
    for (auto& c : q.channels) if (c.id == s.ui.channel) { auto v = juce::JSON::parse(str(c.data)); if (auto* o = v.getDynamicObject(); o && o->getProperty("sample").toString() == str(id)) { o->setProperty("sample", str(nid)); c.data = utf8(juce::JSON::toString(v, true)); } }
}
void SampleEditor::saveAs(const std::string& n) {
    if (working) return; const bool toClip = clip && s.clip(clip); std::string nid;
    s.edit("Als neues Sample speichern", Samples | Channels | Playlist, [&](tk::Project& q) { nid = store(q, str(n)); bind(q, nid, true); });
    id = nid; synced = s.p().sample(id); hist[(size_t)at].buf = synced; saved = at; refresh(); s.toast("„"_u + str(n) + (toClip ? "“ gespeichert und im Clip eingesetzt"_u : "“ liegt unter „Eigene Samples“"_u));
}
void SampleEditor::replaceInClip() { if (clip && s.clip(clip)) saveAs(utf8(sampleName() + " bearbeitet")); }
void SampleEditor::save() {
    if (working || !dirty()) return; if (builtin()) return saveAs(utf8(sampleName() + " bearbeitet"));
    auto x = std::make_shared<tk::Sample>(buffer()); x->id = id; x->name = utf8(sampleName()); const bool len = std::abs(s.p().sample(id)->seconds() - x->seconds()) > 1e-4; int uses = 0;
    synced = x; hist[(size_t)at].buf = x; saved = at;
    s.edit("Sample speichern", Samples | Playlist, [&](tk::Project& q) { q.samples[id] = x; for (auto& c : q.clips) if (c.type == tk::PClip::Audio && c.sample == id) { uses++; if (len) refit(q, c, x->seconds()); } });
    refresh(); s.toast("„"_u + str(x->name) + (uses ? "“ gespeichert, Änderung gilt überall im Projekt"_u : "“ gespeichert"_u));
}
void SampleEditor::sendToSampler() {
    std::string cid; const auto n = sampleName(); s.edit("Sampler-Channel", Channels | Samples, [&](tk::Project& q) { const auto sid = currentId(q); const int c = addSamplerChannel(q, sid, utf8(n)); if (c >= 0) cid = q.channels[(size_t)c].id; });
    s.ui.channel = cid; s.uiChanged(); s.toast("Channel „"_u + n + "“ hinzugefügt"_u);
}
void SampleEditor::sendToPlaylist() {
    const auto n = sampleName(); std::string sid; int64_t uid = 0; s.edit("Audio-Clip einfügen"_u, Playlist | Samples, [&](tk::Project& q) { sid = currentId(q); uid = addAudioClip(q, sid, playlistTick(s)); song::intoProject(q, uid); });
    s.ui.source = { tk::PClip::Audio, sid }; s.uiChanged(); s.openView("playlist"); s.toast("„"_u + n + "“ liegt in der Playlist"_u); song::placed(s, uid);
}
void SampleEditor::selectionToSample() {
    if (!hasSelection()) return; auto x = std::make_shared<tk::Sample>(*tk::st::trim(buffer(), selA, selB)); x->id = tk::ops::freshId("s"); x->name = utf8(sampleName() + " Auswahl"); x->cat.clear();
    s.edit("Auswahl als Sample", Samples, [&](tk::Project& q) { tk::ops::addSample(q, x); }); s.toast("Auswahl liegt unter „Eigene Samples“"_u);
}
void SampleEditor::selectionToPlaylist() {
    if (!hasSelection()) return; auto x = std::make_shared<tk::Sample>(*tk::st::trim(buffer(), selA, selB)); x->id = tk::ops::freshId("s"); x->name = utf8(sampleName() + " Auswahl"); x->cat.clear(); std::string sid;
    s.edit("Auswahl in die Playlist", Playlist | Samples, [&](tk::Project& q) { sid = tk::ops::addSample(q, x); addAudioClip(q, sid, playlistTick(s)); });
    s.ui.source = { tk::PClip::Audio, sid }; s.uiChanged(); s.openView("playlist"); s.toast("Auswahl liegt in der Playlist");
}
/** the selection, or everything, gets this length */
void SampleEditor::stretchToSeconds(double seconds) { const double len = hasSelection() ? selB - selA : duration(); if (seconds > 0 && len > 0) stretch(seconds / len, 0); }
void SampleEditor::stretchTempo(double from, double to) { if (from > 0 && to > 0) stretch(from / to, 0); }
void SampleEditor::reload() { synced = s.p().sample(id); adoptGrid(); hist = { { "Original", synced, {}, bpm, down } }; at = saved = 0; cuts.clear(); selA = selB = cursor = 0; v0 = 0; v1 = duration(); canvas->invalidate(); refresh(); }
void SampleEditor::changed(uint32_t w) {
    if ((w & State) && song::takeCheckRequest(id)) startCheck();
    if (!(w & (Samples | Whole | Playlist | State))) return; const auto x = s.p().sample(id);
    if (x && x != synced) { if (synced && x->ch[0] == synced->ch[0] && x->ch[1] == synced->ch[1]) synced = x; else if (!dirty()) reload(); else { synced = x; saved = -1; } }   // changed elsewhere (undo, another editor)
    else if (!x && synced) { synced = nullptr; saved = -1; }
    refresh();
}

/* ---------- playback ---------- */
void SampleEditor::play() {
    if (!s.previewSample) return; const bool sel = hasSelection(); playFrom = sel ? selA : loop || cursor > duration() - .01 ? 0 : cursor; playTo = sel ? selB : duration();
    s.previewSample(previewBuffer(playFrom, playTo)); playStart = juce::Time::getMillisecondCounter(); playing = true; playB->setIcon("stop");
}
void SampleEditor::stopPlaying() { if (!playing) return; playing = false; canvas->playX = -10; if (s.stopPreview) s.stopPreview(); playB->setIcon("play"); canvas->repaint(); }
void SampleEditor::playToggle() { playing ? stopPlaying() : play(); }
void SampleEditor::frame(double, bool) {
    gridFrame(); if (!playing) return; double t = playFrom + (juce::Time::getMillisecondCounter() - playStart) * .001;
    if (t >= playTo) { if (!loop) return stopPlaying(); play(); t = playFrom; }
    const int x = (int)canvas->X(t); if (x != canvas->playX) { canvas->repaint(canvas->playX - 1, kOv, 4, canvas->getHeight()); canvas->playX = x; canvas->repaint(x - 1, kOv, 4, canvas->getHeight()); }
}

/* ---------- keyboard and menus ---------- */
bool SampleEditor::key(const juce::KeyPress& k) {
    const auto m = k.getModifiers(); const int c = k.getKeyCode();
    if (check && c == juce::KeyPress::spaceKey) return tapAlong(juce::Time::getMillisecondCounterHiRes(), playPosition()), true;
    if (m.isCommandDown()) { if (c == 'A') return selectAll(), true; if (c == 'C') return copySelection(), true; if (c == 'X') return copySelection(), cutSelection(), true; if (c == 'V') return paste(), true; if (c == 'Z') return m.isShiftDown() ? redo() : undo(), true; if (c == 'Y') return redo(), true; if (c == 'T') return crop(), true; return false; }
    if (c == juce::KeyPress::deleteKey || c == juce::KeyPress::backspaceKey) return cutSelection(), true; if (c == juce::KeyPress::returnKey) return playToggle(), true; if (c == juce::KeyPress::homeKey) return cursor = 0, setView(0, v1 - v0), refresh(), true;
    if (k.getTextCharacter() == '+' || k.getTextCharacter() == '-') return zoom(k.getTextCharacter() == '+' ? 1.5 : 1 / 1.5, cursor), true;
    if (c == juce::KeyPress::leftKey || c == juce::KeyPress::rightKey) { const double d = (v1 - v0) * (c == juce::KeyPress::leftKey ? -.02 : .02); if (m.isShiftDown()) { const double a = hasSelection() ? selA : cursor, b = (hasSelection() ? selB : cursor) + d; select(a, std::max(a, b)); } else { cursor = juce::jlimit(0.0, duration(), cursor + d); selA = selB = 0; refresh(); } return true; }
    return false;
}
#define ITEM(menu, text, ...) menu.item(text, [p = juce::Component::SafePointer<SampleEditor>(this)] { if (auto* e = p.getComponent()) e->__VA_ARGS__; })
#define ITEM_IF(menu, on, text, ...) menu.item(text, [p = juce::Component::SafePointer<SampleEditor>(this)] { if (auto* e = p.getComponent()) e->__VA_ARGS__; }, on)
juce::PopupMenu SampleEditor::toolMenu() {
    Menu m, dn; const bool st = !buffer().ch[1].empty();
    ITEM_IF(m, st, "Zu Mono mischen", toMono()); ITEM_IF(m, !st, "Zu Stereo machen", toStereo()); ITEM_IF(m, st, "Links und rechts tauschen", swapChannels()); ITEM(m, "Phase umkehren", invert()); m.sep();
    ITEM(m, "Gleichspannung entfernen", removeDc()); ITEM(dn, "Leicht", denoise(.35)); ITEM(dn, "Mittel", denoise(.65)); ITEM(dn, "Stark", denoise(1)); dn.head("Eine Auswahl dient als Rauschprobe"); m.sub("Rauschen mindern", dn.m);
    m.item("Noise Gate …"_u, [p = juce::Component::SafePointer<SampleEditor>(this)] { ask("Noise Gate", "-45", [p](juce::String t) { if (p && t.containsAnyOf("0123456789")) p->noiseGate(t.replaceCharacter(',', '.').getDoubleValue()); }, "Schwelle in Dezibel"); });
    ITEM(m, "Ränder von Stille befreien"_u, trimSilence()); m.sep(); ITEM(m, "Nahtloser Loop (Überblendung)"_u, seamlessLoop());
    return m.m;
}
juce::PopupMenu SampleEditor::stretchMenu() {
    Menu m, p; const juce::Component::SafePointer<SampleEditor> self(this); const double to = s.p().tempo;
    ITEM_IF(m, bpm > 0 && std::abs(bpm - to) > .005, bpm > 0 ? "Auf Projekttempo (" + num(bpm) + " → "_u + num(to) + " BPM)" : "Auf Projekttempo (erst Tempo erkennen)"_u, toProjectTempo());
    m.item("Länge in Prozent …"_u, [self] { ask("Länge in Prozent"_u, "100", [self](juce::String t) { const double v = t.replaceCharacter(',', '.').getDoubleValue(); if (self && v > 0) self->stretch(v / 100, 0); }, "200 = doppelt so lang, Tonhöhe bleibt"_u); });
    const double len = hasSelection() ? selB - selA : duration();
    m.item("Länge in Sekunden …"_u, [self, len] { ask("Länge in Sekunden"_u, num(len, 3), [self](juce::String t) { if (self) self->stretchToSeconds(t.replaceCharacter(',', '.').getDoubleValue()); }, "Tonhöhe bleibt"_u); });
    m.item("Von BPM auf BPM …"_u, [self, from = bpm, to] {
        auto* w = new juce::AlertWindow("Von BPM auf BPM", "Tonhöhe bleibt"_u, juce::MessageBoxIconType::NoIcon); w->addTextEditor("from", from > 0 ? num(from) : juce::String(), "Von"); w->addTextEditor("to", num(to), "Auf"); w->addButton("OK", 1, juce::KeyPress(juce::KeyPress::returnKey)); w->addButton("Abbrechen", 0, juce::KeyPress(juce::KeyPress::escapeKey));
        w->enterModalState(true, juce::ModalCallbackFunction::create([w, self](int r) { if (r == 1 && self) self->stretchTempo(w->getTextEditorContents("from").replaceCharacter(',', '.').getDoubleValue(), w->getTextEditorContents("to").replaceCharacter(',', '.').getDoubleValue()); }), true);
    });
    ITEM(m, "Halbe Länge"_u, stretch(.5, 0)); ITEM(m, "Doppelte Länge"_u, stretch(2, 0)); m.sep();
    for (int st : { 1, -1, 2, -2, 12, -12 }) p.item((st > 0 ? "+" : "") + juce::String(st) + " Halbtöne"_u, [self, st] { if (self) self->stretch(1, st); });
    p.item("Anderer Wert …"_u, [self] { ask("Tonhöhe in Halbtönen"_u, "0", [self](juce::String t) { if (self && t.containsAnyOf("0123456789")) self->stretch(1, t.replaceCharacter(',', '.').getDoubleValue()); }); }); m.sub("Tonhöhe"_u, p.m);
    return m.m;
}
juce::PopupMenu SampleEditor::tempoMenu() {
    Menu m; ITEM(m, "Tempo und erste Eins erkennen", detectTempo()); ITEM(m, "Tonart erkennen", detectKey()); m.sep();
    ITEM_IF(m, bpm > 0, "Tempo halbieren", setTempo(e->bpm / 2)); ITEM_IF(m, bpm > 0, "Tempo verdoppeln", setTempo(e->bpm * 2));
    m.item("Tempo eingeben …"_u, [p = juce::Component::SafePointer<SampleEditor>(this), t = bpm] { ask("Tempo in BPM", t > 0 ? num(t) : juce::String(), [p](juce::String v) { if (p) p->setTempo(v.replaceCharacter(',', '.').getDoubleValue()); }); });
    ITEM_IF(m, bpm > 0 && hasSelection(), "Erste Eins auf Auswahlanfang", setFirstBar(e->selA)); ITEM_IF(m, bpm > 0 && down > .002, "Vor der ersten Eins abschneiden", cutBeforeFirstBar());
    return m.m;
}
juce::PopupMenu SampleEditor::sliceMenu() {
    Menu m, grid; m.head("Schnitte setzen"); ITEM(m, "An Anschlägen, wenige"_u, slicesAtOnsets(.2)); ITEM(m, "An Anschlägen"_u, slicesAtOnsets(.5)); ITEM(m, "An Anschlägen, viele"_u, slicesAtOnsets(.85));
    ITEM(grid, "1 Takt", slicesOnGrid(4)); ITEM(grid, "1 Beat", slicesOnGrid(1)); ITEM(grid, "1/2 Beat", slicesOnGrid(.5)); ITEM(grid, "1/4 Beat", slicesOnGrid(.25)); m.sub("Im Raster", grid.m);
    ITEM(m, "Am Cursor", sliceAtTime(e->cursor)); ITEM_IF(m, !cuts.empty(), "Alle entfernen", clearSlices()); m.sep();
    ITEM_IF(m, !cuts.empty(), "Als einzelne Samples speichern", saveSlices()); ITEM_IF(m, !cuts.empty(), "Als Channels mit Pattern", slicesToChannels()); ITEM_IF(m, !cuts.empty(), "Im Slicer-Instrument öffnen"_u, openInSlicer());
    return m.m;
}
juce::PopupMenu SampleEditor::sendMenu() { Menu m; ITEM(m, "Neuer Sampler-Channel", sendToSampler()); ITEM(m, "Playlist", sendToPlaylist()); ITEM_IF(m, hasSelection(), "Auswahl in die Playlist", selectionToPlaylist()); ITEM_IF(m, hasSelection(), "Auswahl als neues Sample", selectionToSample()); return m.m; }
juce::PopupMenu SampleEditor::contextMenu(double t) {
    Menu m; const auto self = juce::Component::SafePointer<SampleEditor>(this); const bool sel = hasSelection();
    m.item("Schnitt hier setzen", [self, t] { if (self) self->sliceAtTime(t); }); ITEM_IF(m, sel, "Auf Auswahl zoomen", zoomSelection()); m.item("Alles auswählen"_u, [self] { if (self) self->selectAll(); }, true, false, "Strg+A"); m.sep();
    m.item("Ausschneiden", [self] { if (self) { self->copySelection(); self->cutSelection(); } }, sel, false, "Strg+X"); m.item("Kopieren", [self] { if (self) self->copySelection(); }, sel, false, "Strg+C"); m.item("Einfügen"_u, [self] { if (self) self->paste(); }, clipboard() != nullptr, false, "Strg+V"); m.item("Löschen"_u, [self] { if (self) self->cutSelection(); }, sel, false, "Entf"); m.sep();
    m.sub("Weitere Werkzeuge", toolMenu()); return m.m;
}
} // namespace ui
