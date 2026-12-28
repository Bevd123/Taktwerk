#include "Browser.h"
#include "SampleEditor.h"
#include "tk/stems.h"
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
namespace ui {
std::unique_ptr<View> makeBrowser(Session& s) { return std::make_unique<Browser>(s); }

/* ---------- actions ---------- */
int addSamplerChannel(tk::Project& q, const std::string& sid, const std::string& name) {
    const int i = tk::ops::addChannel(q, "sampler"); if (i < 0) return i; auto& c = q.channels[(size_t)i]; c.name = name;
    auto v = juce::JSON::parse(str(c.data)); if (!v.getDynamicObject()) v = juce::var(new juce::DynamicObject); v.getDynamicObject()->setProperty("sample", str(sid)); c.data = utf8(juce::JSON::toString(v, true)); return i;
}
int64_t addAudioClip(tk::Project& q, const std::string& sid, double t) {
    const auto x = q.sample(sid); if (!x) return 0; tk::PClip c {}; c.type = tk::PClip::Audio; c.ref = -1; c.sample = sid; c.t = t; c.d = std::max(1.0, std::round(x->seconds() * q.tempo / 60 * tk::kPPQ)); c.gain = 1; c.rate = 1; c.uid = tk::newUid();
    c.track = tk::ops::freeTrack(q, t, c.d); tk::ops::growTracks(q, c.track + 1); const auto uid = c.uid; q.clips.push_back(std::move(c)); return uid;
}
double playlistTick(const Session& s) { const double bar = s.p().barTicks(); return s.ui.song ? std::floor(s.tick() / bar) * bar : 0; }
void addInstrument(Session& s, const std::string& type, int preset, bool replace) {
    const auto* def = vst::lookup(s, type); if (!def) return; const tk::Preset* pr = preset >= 0 && preset < (int)def->presets.size() ? &def->presets[(size_t)preset] : nullptr; const auto name = pr ? pr->name : def->name;
    if (replace && s.curChannel() >= 0) {
        const auto cid = s.ui.channel; vst::syncState(s); s.edit("Instrument ersetzen", Channels, [&](tk::Project& q) { for (auto& c : q.channels) if (c.id == cid) { tk::ops::setModule(c, type); c.name = name; if (pr) tk::ops::applyPreset(c, *def, *pr); } for (auto& a : q.autos) a.addr = q.resolve(a.target); });
        return s.toast("Channel spielt jetzt „"_u + str(name) + "“"_u);
    }
    std::string cid; s.edit("Channel hinzufügen"_u, Channels, [&](tk::Project& q) { const int i = tk::ops::addChannel(q, type); if (i < 0) return; auto& c = q.channels[(size_t)i]; c.name = name; if (pr) tk::ops::applyPreset(c, *def, *pr); cid = c.id; });
    s.ui.channel = cid; s.uiChanged(); s.toast("Channel „"_u + str(name) + "“ hinzugefügt"_u);
}
void addEffect(Session& s, const std::string& type, int preset) {
    const auto* def = vst::lookup(s, type); const int i = s.ui.insert; if (!def || i < 0 || i >= (int)s.p().inserts.size()) return; const auto& ins = s.p().inserts[(size_t)i]; const auto where = str(ins.name);
    int slot = -1; for (int k = 0; k < (int)ins.fx.size() && slot < 0; k++) if (ins.fx[(size_t)k].type.empty()) slot = k; if (slot < 0) return s.toast("Alle Effekt-Slots von „"_u + where + "“ sind belegt"_u);
    s.edit("Effekt hinzufügen"_u, Mixer, [&](tk::Project& q) { auto f = tk::ops::newFx(type); if (preset >= 0 && preset < (int)def->presets.size()) tk::ops::applyPreset(f, *def, def->presets[(size_t)preset]); q.inserts[(size_t)i].fx[(size_t)slot] = std::move(f); });
    s.toast(str(def->name) + " in „"_u + where + "“, Slot "_u + juce::String(slot + 1));
}
void addSampler(Session& s, const std::string& sid) {
    const auto x = s.p().sample(sid); if (!x) return; std::string cid; s.edit("Sampler-Channel", Channels, [&](tk::Project& q) { const int i = addSamplerChannel(q, sid, x->name); if (i >= 0) cid = q.channels[(size_t)i].id; });
    s.ui.channel = cid; s.uiChanged(); s.toast("Channel „"_u + str(x->name) + "“ hinzugefügt"_u);
}
void addToPlaylist(Session& s, const std::string& sid) {
    const auto x = s.p().sample(sid); if (!x) return; const double t = playlistTick(s); int64_t uid = 0; s.edit("Audio-Clip einfügen"_u, Playlist | Samples, [&](tk::Project& q) { uid = addAudioClip(q, sid, t); song::intoProject(q, uid); });
    s.ui.source = { tk::PClip::Audio, sid }; s.uiChanged(); s.openView("playlist"); s.toast("„"_u + str(x->name) + "“ liegt in der Playlist"_u); song::placed(s, uid);
}
std::vector<juce::String> sampleUses(const tk::Project& p, const std::string& id) {
    const auto q = "\"" + id + "\""; std::vector<juce::String> out; for (auto& c : p.channels) if (c.data.find(q) != std::string::npos) out.push_back(str(c.name));
    for (auto& m : p.inserts) for (auto& f : m.fx) if (!f.type.empty() && f.data.find(q) != std::string::npos) out.push_back(str(m.name));
    int n = 0; for (auto& c : p.clips) if (c.type == tk::PClip::Audio && c.sample == id) n++; if (n) out.push_back(juce::String(n) + (n == 1 ? " Playlist-Clip" : " Playlist-Clips")); return out;
}

namespace {
constexpr double kSong = 10;            // seconds: from here on a sample counts as a song and is analysed by itself
const char* const kAudio = "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3;*.m4a;*.mp4";
juce::String length(double t) { if (t < 1) return juce::String(juce::roundToInt(t * 1000)) + " ms"; if (t < 60) return juce::String(t, 2).replaceCharacter('.', ',') + " s"; const int n = juce::roundToInt(t); return juce::String(n / 60) + ":" + juce::String(n % 60).paddedLeft('0', 2); }
juce::String describe(const SongInfo& i) { return i.done ? song::describe(i.song, i.seconds) : "wird analysiert …"_u; }
juce::String fileId(const juce::File& f) { return "f:" + f.getFullPathName(); }
/** the one import path (Session's loadSample); null and the reason if the file cannot be read */
tk::SamplePtr readFile(const juce::File& f, juce::String* why = nullptr) {
    try { return loadSample(f); } catch (const std::exception& e) { if (why) *why = str(e.what()); return nullptr; }
}
}

/** two background threads: one reads files (fast lane, for listening), one analyses and indexes */
struct Browser::Worker {
    struct Lane : juce::Thread {
        std::mutex m; std::deque<std::function<void()>> q; std::atomic<bool> running { false };
        explicit Lane(Priority p) : Thread("Browser") { startThread(p); }
        ~Lane() override { signalThreadShouldExit(); notify(); stopThread(60000); }
        void run() override { while (!threadShouldExit()) { std::function<void()> f; { std::lock_guard l(m); if (!q.empty()) { f = std::move(q.front()); q.pop_front(); running = true; } else running = false; } if (!f) { wait(-1); continue; } try { f(); } catch (const std::exception&) {} } }
        void post(std::function<void()> f) { { std::lock_guard l(m); q.push_back(std::move(f)); running = true; } notify(); }
        bool busy() { std::lock_guard l(m); return running || !q.empty(); }
    };
    std::atomic<bool> stop { false }, stopFolder { false }; std::atomic<int> done { 0 }, total { 0 };
    Lane files { juce::Thread::Priority::normal }, analysis { juce::Thread::Priority::low }, folder { juce::Thread::Priority::background }; ~Worker() { stop = true; stopFolder = true; }
};

struct Browser::Wave final : juce::Component {
    Browser& b; int playX = -10; explicit Wave(Browser& x) : b(x) { setTitle("Vorschau"); setMouseCursor(juce::MouseCursor::PointingHandCursor); }
    void paint(juce::Graphics& g) override {
        g.setColour(col::well); g.fillRoundedRectangle(getLocalBounds().toFloat(), 3); if (!b.preview) { g.setColour(col::ink3); g.setFont(cond(12)); g.drawText(b.pendingLoad.isNotEmpty() ? "wird geladen …"_u : juce::String(), getLocalBounds(), juce::Justification::centred); return; }
        drawWave(g, b.previewPeaks, getLocalBounds().toFloat().reduced(0, 3), 0, (double)b.previewPeaks.frames / std::max(1, getWidth()), 1.f, col::cool);
        const auto it = b.infos.find(b.shown); if (it != b.infos.end() && it->second.bpm > 0) { g.setColour(col::warn.withAlpha(.6f)); const double bar = 240 / it->second.bpm, len = b.preview->seconds(), every = std::max(1.0, std::ceil(len / bar * 6 / std::max(1, getWidth()))); for (double t = it->second.downbeat; t < len; t += bar * every) g.fillRect((float)(t / len * getWidth()), (float)getHeight() - 5, 1.f, 4.f); }
        if (b.playing && playX >= 0) { g.setColour(col::acc); g.fillRect((float)playX, 0.f, 1.5f, (float)getHeight()); }
    }
    void mouseDown(const juce::MouseEvent& e) override { if (b.preview) b.play(juce::jlimit(0.0, 1.0, (double)e.position.x / getWidth()) * b.preview->seconds()); }
    void mouseMove(const juce::MouseEvent&) override { b.s.hint("Klick spielt ab dieser Stelle"); }
};

struct Browser::Tree final : juce::Component {
    Browser& b; int hover = -1; bool pressed = false, dragging = false, cancelled = false; juce::String pressId, fileDrag;
    explicit Tree(Browser& x) : b(x) { setTitle("Browser-Inhalt"); setWantsKeyboardFocus(false); }
    int rowAt(int y) const { auto i = std::upper_bound(b.list.begin(), b.list.end(), y, [](int v, const Row& r) { return v < r.y; }); if (i == b.list.begin()) return -1; --i; return y < i->y + i->h ? (int)(i - b.list.begin()) : -1; }
    juce::Rectangle<int> moreRect(const Row& r) const { return { getWidth() - 24, r.y + (r.h - 22) / 2, 22, 22 }; }
    static bool hasMenu(const Row& r) { return r.kind != Kind::Hint && !(r.kind == Kind::Group && r.id != "user" && r.id != "computer" && r.id != "plugins"); }
    /** the + of a group row */
    static const char* action(const Row& r) { return r.id == "user" || r.id == "computer" || r.id == "plugins" ? "plus" : nullptr; }
    void paint(juce::Graphics& g) override {
        const auto clip = g.getClipBounds(); if (b.list.empty()) { g.setColour(col::ink3); g.setFont(font(13)); g.drawFittedText(b.onlyFav && b.query.isEmpty() ? "Noch keine Favoriten. Der Stern steht im Menü jedes Eintrags."_u : "Nichts gefunden."_u, getLocalBounds().removeFromTop(70).reduced(12, 8), juce::Justification::topLeft, 4); return; }
        auto it = std::upper_bound(b.list.begin(), b.list.end(), clip.getY(), [](int v, const Row& r) { return v < r.y; }); if (it != b.list.begin()) --it;
        for (; it != b.list.end() && it->y < clip.getBottom(); ++it) {
            const Row& r = *it; const int i = (int)(it - b.list.begin()); auto a = juce::Rectangle<int>(0, r.y, getWidth(), r.h); const bool isSel = r.id == b.sel, over = i == hover;
            if (isSel || over) { g.setColour(isSel ? col::btnHi : col::panel2); g.fillRect(a); }
            if (r.kind == Kind::Hint) { g.setColour(col::ink3); g.setFont(font(12)); g.drawFittedText(r.label, a.withTrimmedLeft(20 + r.depth * 13).withTrimmedRight(8), juce::Justification::centredLeft, 2, 1.f); continue; }
            a.removeFromLeft(3 + r.depth * 13); auto tw = a.removeFromLeft(14); if (r.kids) icon(g, r.open ? "down" : "right", tw.withSizeKeepingCentre(12, 12).toFloat(), col::ink3); a.removeFromLeft(4);
            const bool top = r.depth == 0 && b.query.isEmpty() && !b.onlyFav;
            if (!r.colour.isTransparent()) { g.setColour(r.colour); g.fillRoundedRectangle(a.removeFromLeft(9).withSizeKeepingCentre(9, 9).toFloat(), 2); a.removeFromLeft(6); }
            else if (r.ic) { const int z = top ? 16 : 14; icon(g, r.ic, a.removeFromLeft(z).withSizeKeepingCentre(z, z).toFloat(), top ? col::ink2 : col::ink3); a.removeFromLeft(6); }
            a.removeFromRight(4);
            if (hasMenu(r) && (over || isSel)) { a.removeFromRight(22); icon(g, "dots", moreRect(r).withSizeKeepingCentre(14, 14).toFloat(), col::ink2); }
            if (const char* ac = action(r)) icon(g, ac, a.removeFromRight(22).withSizeKeepingCentre(15, 15).toFloat(), col::ink2);
            if (r.fav) icon(g, "star", a.removeFromRight(16).withSizeKeepingCentre(12, 12).toFloat(), col::warn);
            if (r.note.isNotEmpty()) { g.setFont(cond(12)); const int w = std::min((int)std::ceil(juce::GlyphArrangement::getStringWidth(cond(12), r.note)) + 4, a.getWidth() * 42 / 100); g.setColour(col::ink3); g.drawText(r.note, a.removeFromRight(w), juce::Justification::centredRight, true); a.removeFromRight(4); }
            g.setColour(col::ink); g.setFont(font(13, top));
            if (r.sub.isEmpty()) g.drawText(r.label, a, juce::Justification::centredLeft, true);
            else { auto up = a.removeFromTop(r.h / 2 + 2); g.drawText(r.label, up.withTrimmedTop(2), juce::Justification::centredLeft, true); g.setColour(col::ink3); g.setFont(cond(12)); g.drawText(r.sub, a.withTrimmedBottom(2), juce::Justification::centredLeft, true); }
        }
    }
    void mouseMove(const juce::MouseEvent& e) override { const int i = rowAt(e.y); if (i != hover) { hover = i; repaint(); } }
    void mouseExit(const juce::MouseEvent&) override { if (hover >= 0) { hover = -1; repaint(); } }
    void mouseDown(const juce::MouseEvent& e) override {
        b.grabKeyboardFocus(); pressed = dragging = false; const int i = rowAt(e.y); if (i < 0) return; const Row r = b.list[(size_t)i]; pressId = r.id;
        const auto popup = [&] { b.menuFor(r.id).showMenuAsync(juce::PopupMenu::Options()); };
        if (e.mods.isPopupMenu()) { b.select(r.id, false); if (hasMenu(r)) popup(); return; }
        if (action(r) && e.x >= getWidth() - 50 && e.x < getWidth() - 4 - (hover == i || r.id == b.sel ? 22 : 0)) { if (r.id == "plugins") b.menuFor(r.id).showMenuAsync(juce::PopupMenu::Options()); else r.id == "user" ? b.chooseFiles(false) : b.chooseFolder(); return; }
        if (hasMenu(r) && e.x >= getWidth() - 26) { b.select(r.id, false); popup(); return; }
        if (r.kids && (e.x < 3 + r.depth * 13 + 18 || r.kind == Kind::Group || r.kind == Kind::Folder)) { b.sel = r.id; b.toggle(r.id); return; }
        pressed = true; b.select(r.id, true);
    }
    void mouseDrag(const juce::MouseEvent& e) override {
        if (dragging) { if (fileDrag.isNotEmpty()) follow(e, false); return; }
        if (!pressed || e.getDistanceFromDragStart() < 6) return; dragging = true;
        auto* c = juce::DragAndDropContainer::findParentDragContainerFor(this); const auto* r = b.find(pressId); if (!c || !r) return; const auto label = r->label; const auto v = b.dragPayload(pressId); if (v.isVoid()) return;
        fileDrag = dnd::is(v, "file") ? dnd::id(v) : juce::String(); cancelled = false;
        const int w = std::min(220, (int)std::ceil(juce::GlyphArrangement::getStringWidth(font(13), label)) + 22); juce::Image img(juce::Image::ARGB, w * 2, 48, true); { juce::Graphics g(img); g.addTransform(juce::AffineTransform::scale(2)); g.setColour(col::panel2.withAlpha(.95f)); g.fillRoundedRectangle(0, 0, (float)w, 24, 4); g.setColour(col::acc); g.fillRoundedRectangle(0, 0, 4, 24, 2); g.setColour(col::ink); g.setFont(font(13)); g.drawText(label, 10, 0, w - 14, 24, juce::Justification::centredLeft, true); }
        const juce::Point<int> off(-8, -12); c->startDragging(v, this, juce::ScaledImage(img, 2.0), false, &off);
        if (fileDrag.isNotEmpty()) follow(e, false);
    }
    /** a file of the computer is not in the project yet, so no view takes it as an internal drag: it is offered to the views like a file from the desktop, and they import and place it in one step */
    void follow(const juce::MouseEvent& e, bool release) {
        auto* c = juce::DragAndDropContainer::findParentDragContainerFor(this); if (!release && c && !c->isDragAndDropActive()) cancelled = true;   // Esc
        auto* top = b.getTopLevelComponent(); b.fileDragAt(cancelled ? juce::String() : fileDrag, *top, top->getLocalPoint(nullptr, e.getScreenPosition()), release);
    }
    void mouseUp(const juce::MouseEvent& e) override { if (dragging && fileDrag.isNotEmpty()) follow(e, true); fileDrag.clear(); pressed = dragging = false; }
    void mouseDoubleClick(const juce::MouseEvent& e) override { const int i = rowAt(e.y); if (i < 0 || e.mods.isPopupMenu()) return; const Row r = b.list[(size_t)i]; if (r.kind != Kind::Group && r.kind != Kind::Folder && e.x >= 3 + r.depth * 13 + 18 && e.x < getWidth() - 26) b.activate(r.id); }
};

/* ---------- construction ---------- */
Browser::Browser(Session& x, const juce::File& settings) : View(x) {
    setName("Browser"); juce::PropertiesFile::Options o; o.applicationName = "Taktwerk"; o.filenameSuffix = ".browser"; o.folderName = "Taktwerk"; o.osxLibrarySubFolder = "Application Support"; o.millisecondsBeforeSaving = 0;
    const char* env = std::getenv("TK_SETTINGS"); settingsFile = settings != juce::File() ? settings : env ? juce::File(str(env)).getChildFile("browser.xml") : o.getDefaultFile(); props = std::make_unique<juce::PropertiesFile>(settingsFile, o);
    auto lines = [this](const char* k) { juce::StringArray a; a.addLines(props->getValue(k)); a.removeEmptyStrings(); return a; };
    for (auto& v : lines("open")) opened.insert(v); if (!props->containsKey("open")) opened = { "project", "project/channels" }; for (auto& v : lines("fav")) favs.insert(v); dirs = lines("folders"); autoPlay = props->getBoolValue("auto", true); onlyFav = props->getBoolValue("onlyFav", false);
    demos = juce::File(str(tk::assetsDir())).getChildFile("demos").findChildFiles(juce::File::findFiles, false, "*.json"); demos.sort();
    for (auto& f : demos) { const auto v = juce::JSON::parse(f.loadFileAsString()); demoTitles.add(v.getProperty("title", f.getFileNameWithoutExtension()).toString()); }
    order = (Sort)juce::jlimit(0, 3, props->getIntValue("sort", 0)); song::followTempo = props->getBoolValue("followTempo", true);
    song::cache().open(settingsFile.getSiblingFile(settingsFile.getFileNameWithoutExtension() + "-songs.json"));
    worker = std::make_unique<Worker>();
    search.setTextToShowWhenEmpty("Suchen", col::ink3); search.setFont(font(13)); search.setTitle("Browser durchsuchen"); search.setIndents(8, 5); search.onTextChange = [this] { query = search.getText().trim(); rebuild(); }; search.onEscapeKey = [this] { search.setText({}, true); grabKeyboardFocus(); }; search.onReturnKey = [this] { grabKeyboardFocus(); step(1); }; addAndMakeVisible(search);
    auto btn = [this](std::unique_ptr<Btn>& b, const char* ic, const juce::String& t, const juce::String& tip, std::function<void()> f) { b = std::make_unique<Btn>(ic, t, tip, std::move(f)); b->ghost = true; b->onColour = col::btnHi; addAndMakeVisible(*b); };
    btn(stemsB, "import", "Stems", "Stems importieren: eine .stem.mp4 oder mehrere Audiodateien", [this] { chooseFiles(true); }); stemsB->ghost = false;
    btn(viewB, "menu", "", "Sortieren, Passt zu, Songs", [this] { viewMenu().showMenuAsync(juce::PopupMenu::Options().withTargetComponent(viewB.get())); });
    btn(stopB, "close", "", "Analyse abbrechen", [this] { cancelFolder(); }); stopB->setVisible(false);
    btn(favB, "star", "", "Nur Favoriten", [this] { setOnlyFavourites(!onlyFav); }); favB->setToggleState(onlyFav, juce::dontSendNotification);
    btn(playB, "play", "", "Vorhören"_u, [this] { playing ? stopPlaying() : play(0); });
    btn(autoB, nullptr, "Auto", "Beim Anklicken automatisch vorhören"_u, [this] { autoPlay = !autoPlay; autoB->setToggleState(autoPlay, juce::dontSendNotification); save(); }); autoB->setToggleState(autoPlay, juce::dontSendNotification);
    btn(editB, "wave", "", "Im Sample-Editor öffnen"_u, [this] { if (const auto* r = find(shown)) if (const auto sid = sampleOf(*r); !sid.empty() && openSampleEditorHook) openSampleEditorHook(s, sid, 0); });
    btn(useB, "plus", "", "Sample verwenden", [this] { menuFor(shown).showMenuAsync(juce::PopupMenu::Options().withTargetComponent(useB.get())); });
    tree = std::make_unique<Tree>(*this); port = std::make_unique<juce::Viewport>(); port->setViewedComponent(tree.get(), false); port->setScrollBarsShown(true, false); port->setScrollBarThickness(9); addAndMakeVisible(*port);
    wave = std::make_unique<Wave>(*this); addChildComponent(*wave);
    plugins = vst::Service::of(s); vst::Catalog::get().addChangeListener(this);
    indexFolders(); setSize(236, 700); rebuild(); vst::Catalog::get().scan();   // only new and changed files
}
Browser::~Browser() { vst::Catalog::get().removeChangeListener(this); stopTimer(); worker.reset(); song::stopJobs(); if (playing && s.stopPreview) s.stopPreview(); save(); song::cache().flush(); }
juce::Component& Browser::treeArea() { return *tree; }
int Browser::rowY(const juce::String& id) const { const auto* r = find(id); return r ? r->y + r->h / 2 : -1; }
void Browser::save() {
    auto join = [](const std::set<juce::String>& v) { juce::StringArray a; for (auto& x : v) a.add(x); return a.joinIntoString("\n"); };
    props->setValue("open", join(opened)); props->setValue("fav", join(favs)); props->setValue("folders", dirs.joinIntoString("\n")); props->setValue("auto", autoPlay); props->setValue("onlyFav", onlyFav); props->setValue("sort", (int)order); props->setValue("followTempo", song::followTempo); props->saveIfNeeded();
}
void Browser::resized() {
    auto r = getLocalBounds(); auto h = r.removeFromTop(34).reduced(5, 4); viewB->setBounds(h.removeFromRight(26)); favB->setBounds(h.removeFromRight(26)); h.removeFromRight(3); stemsB->setBounds(h.removeFromRight(getWidth() < 240 ? 28 : stemsB->idealWidth())); stemsB->setButtonText(getWidth() < 240 ? "" : "Stems"); h.removeFromRight(3); search.setBounds(h);
    const bool show = preview != nullptr || pendingLoad.isNotEmpty(); for (juce::Component* c : { (juce::Component*)wave.get(), (juce::Component*)playB.get(), (juce::Component*)autoB.get(), (juce::Component*)editB.get(), (juce::Component*)useB.get() }) c->setVisible(show); editB->setVisible(show && openSampleEditorHook != nullptr);
    foot = show ? r.removeFromBottom(108) : juce::Rectangle<int>();
    if (show) { auto f = foot.reduced(6, 5); wave->setBounds(f.removeFromTop(44)); f.removeFromTop(2); f.removeFromTop(26); auto b = f.removeFromTop(24); playB->setBounds(b.removeFromLeft(28)); useB->setBounds(b.removeFromRight(28)); if (editB->isVisible()) editB->setBounds(b.removeFromRight(28)); b.removeFromRight(4); autoB->setBounds(b.removeFromRight(autoB->idealWidth())); }
    const bool folder = worker && worker->total > 0; strip = folder ? r.removeFromBottom(26) : juce::Rectangle<int>(); stopB->setVisible(folder); if (folder) stopB->setBounds(strip.withLeft(strip.getRight() - 28).reduced(3));
    port->setBounds(r); const int w = port->getMaximumVisibleWidth(); tree->setSize(w, std::max(port->getHeight(), list.empty() ? 0 : list.back().y + list.back().h + 10)); tree->setSize(port->getMaximumVisibleWidth(), tree->getHeight());
}
void Browser::paint(juce::Graphics& g) {
    g.fillAll(col::panel);
    if (!strip.isEmpty()) { const int done = worker->done, total = std::max(1, (int)worker->total); g.setColour(col::panel2); g.fillRect(strip); g.setColour(col::cool.withAlpha(.25f)); g.fillRect(strip.withWidth(strip.getWidth() * done / total)); g.setColour(col::ink); g.setFont(cond(12)); g.drawText("Analyse " + juce::String(done) + "/" + juce::String(total), strip.reduced(8, 0), juce::Justification::centredLeft, true); }
    if (!foot.isEmpty()) { g.setColour(col::panel2); g.fillRect(foot); g.setColour(col::line); g.fillRect(foot.withHeight(1));
        auto t = foot.reduced(8, 5).withTrimmedTop(46).withHeight(26); const auto* r = find(shown); const auto it = infos.find(shown); juce::String name = preview ? str(preview->name) : r ? r->label : juce::String();
        g.setColour(col::ink); g.setFont(cond(12.5f, true)); g.drawText(name, t.removeFromTop(13), juce::Justification::centredLeft, true); g.setColour(col::ink2); g.setFont(cond(12)); const auto known = r ? songOf(*r) : std::optional<SongInfo>(); g.drawText(known ? describe(*known) : it != infos.end() ? describe(it->second) : preview ? length(preview->seconds()) : juce::String(), t, juce::Justification::centredLeft, true); }
}

/* ---------- tree model ---------- */
namespace {
struct Builtin { juce::String id, name, cat; };
const std::vector<Builtin>& builtins() {
    static const std::vector<Builtin> list = [] { std::vector<Builtin> out; const auto v = juce::JSON::parse(juce::File(str(tk::assetsDir())).getChildFile("samples/index.json").loadFileAsString()); if (auto* a = v.getArray()) for (auto& x : *a) out.push_back({ x.getProperty("id", {}).toString(), x.getProperty("name", {}).toString(), x.getProperty("cat", "Weitere").toString() }); return out; }();
    return list;
}
/** name sorted, categories in a fixed order */
std::vector<const tk::ModuleDef*> modules(const std::unordered_map<std::string, tk::ModuleDef>& m, std::initializer_list<const char*> cats) {
    std::vector<const tk::ModuleDef*> v; for (auto& [k, d] : m) v.push_back(&d); auto rank = [&](const std::string& c) { int i = 0; for (const char* x : cats) { if (c == x) return i; i++; } return i; };
    std::sort(v.begin(), v.end(), [&](auto* a, auto* b) { const int x = rank(a->cat), y = rank(b->cat); return x != y ? x < y : a->name < b->name; }); return v;
}
auto instruments() { return modules(tk::Defs::get().instruments, { "Drums", "Sampler", "Synth" }); }
auto effects() { return modules(tk::Defs::get().effects, { "EQ & Filter", "Dynamik", "Raum", "Modulation", "Verzerrung", "Werkzeuge" }); }
std::vector<std::pair<std::string, tk::SamplePtr>> userSamples(const tk::Project& p) { std::vector<std::pair<std::string, tk::SamplePtr>> v(p.samples.begin(), p.samples.end()); std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return str(a.second->name).compareNatural(str(b.second->name)) < 0; }); return v; }
using Row = Browser::Row; using Kind = Browser::Kind;
Row row(const juce::String& id, const juce::String& label, Kind k, const char* ic = nullptr, std::string ref = {}, int preset = -1) { Row r; r.id = id; r.label = label; r.kind = k; r.ic = ic; r.ref = std::move(ref); r.preset = preset; return r; }
Row group(const juce::String& id, const juce::String& label, const char* ic = nullptr, const juce::String& note = {}) { auto r = row(id, label, Kind::Group, ic); r.kids = true; r.note = note; return r; }
Row instrumentRow(const tk::ModuleDef& d) { return row("i:" + str(d.id), str(d.name), Kind::Instrument, "keys", d.id); }
Row effectRow(const tk::ModuleDef& d) { auto r = row("e:" + str(d.id), str(d.name), Kind::Effect, "fx", d.id); r.kids = !d.presets.empty(); return r; }
Row presetRow(const tk::ModuleDef& d, int i, bool fx) { const auto& pr = d.presets[(size_t)i]; auto r = row((fx ? "ep:" : "ip:") + str(d.id) + ":" + str(pr.name), str(pr.name), fx ? Kind::Effect : Kind::Instrument, fx ? "fx" : "keys", d.id, i); r.note = str(pr.cat.empty() ? d.name : pr.cat); return r; }
Row pluginRow(const vst::Info& x) { auto r = row((x.instrument ? "vi:" : "ve:") + str(x.type), x.name, x.instrument ? Kind::Instrument : Kind::Effect, x.instrument ? "keys" : "fx", x.type); r.note = x.maker; return r; }
Row sampleRow(const juce::String& sid, const juce::String& name) { return row("s:" + sid, name, Kind::Sample, "wave", utf8(sid)); }
Row fileRow(const juce::File& f) { return row(fileId(f), f.getFileName(), Kind::File, "wave", utf8(f.getFullPathName())); }
Row channelRow(const tk::PChannel& c) { auto r = row("pc:" + str(c.id), str(c.name), Kind::Channel, nullptr, c.id); r.colour = hex(c.color); return r; }
Row patternRow(const tk::PPattern& c) { auto r = row("pp:" + str(c.id), str(c.name), Kind::Pattern, nullptr, c.id); r.colour = hex(c.color); return r; }
Row autoRow(const tk::PAuto& c) { auto r = row("pa:" + str(c.id), str(c.name), Kind::Auto, nullptr, c.id); r.colour = hex(c.color); return r; }
}

/** length, and tempo and key of songs; sample rows ask for it */
void Browser::leafInfo(Row& r) {
    if (r.kind == Kind::Sample) {
        const auto x = s.p().sample(r.ref); if (!x || s.p().samples.count(r.ref) == 0) return;
        if (x->seconds() < kSong) { if (r.note.isEmpty()) r.note = length(x->seconds()); return; }
        analyse(r.id); if (const auto i = songOf(r)) r.sub = describe(*i);
    } else if (r.kind == Kind::File) { if (song::cache().find(juce::File(str(r.ref)))) analyse(r.id); if (const auto i = songOf(r)) r.sub = describe(*i); }
}
/** what is known about a sample or file row; a grid edited in the project wins over the analysis */
std::optional<SongInfo> Browser::songOf(const Row& r) const {
    std::optional<SongInfo> out; if (auto i = infos.find(r.id); i != infos.end()) out = i->second;
    if (r.kind == Kind::Sample) if (auto g = s.p().songs.find(r.ref); g != s.p().songs.end()) if (const auto x = s.p().sample(r.ref)) { SongInfo v; v.done = true; v.reliable = g->second.gridSure >= song::kSureGrid; v.song = g->second; v.seconds = x->seconds(); v.bpm = v.song.bpm; v.downbeat = v.song.first; v.key = { v.song.root, v.song.minor, v.song.keySure }; out = v; }
    return out;
}
void Browser::everything(std::vector<Row>& out) {
    const auto& p = s.p(); auto add = [&](Row r, const juce::String& note) { r.note = note; r.kids = false; out.push_back(std::move(r)); };
    for (auto& c : p.channels) add(channelRow(c), "Channel"); for (auto& c : p.patterns) add(patternRow(c), "Pattern"); for (auto& c : p.autos) add(autoRow(c), "Automation");
    for (auto* d : instruments()) { add(instrumentRow(*d), "Instrument"); for (int i = 0; i < (int)d->presets.size(); i++) add(presetRow(*d, i, false), str(d->name)); }
    for (auto* d : effects()) { add(effectRow(*d), "Effekt"); for (int i = 0; i < (int)d->presets.size(); i++) add(presetRow(*d, i, true), str(d->name)); }
    for (auto& x : vst::Catalog::get().plugins()) add(pluginRow(x), x.maker + (x.instrument ? " · Instrument"_u : " · Effekt"_u));
    for (auto& [id, x] : userSamples(p)) add(sampleRow(str(id), str(x->name)), "Eigenes");
    for (auto& b : builtins()) add(sampleRow(b.id, b.name), b.cat);
    for (int i = 0; i < demos.size(); i++) add(row("d:" + demos[i].getFileName(), demoTitles[i], Kind::Demo, "play", utf8(demos[i].getFullPathName())), "Demo");
    for (auto& f : indexed) add(fileRow(f), f.getParentDirectory().getFileName());
}
const juce::Array<juce::File>& Browser::listing(const juce::File& d) {
    const auto k = d.getFullPathName(); if (auto i = cache.find(k); i != cache.end()) return i->second;
    auto sub = d.findChildFiles(juce::File::findDirectories | juce::File::ignoreHiddenFiles, false), files = d.findChildFiles(juce::File::findFiles | juce::File::ignoreHiddenFiles, false, kAudio);
    struct Natural { static int compareElements(const juce::File& a, const juce::File& b) { return a.getFileName().compareNatural(b.getFileName()); } } order; sub.sort(order); files.sort(order); sub.addArray(files); return cache[k] = sub;
}
void Browser::build(std::vector<Row>& out) {
    const auto& p = s.p();
    // add a row; returns true if it is an open group whose children follow
    auto add = [&](Row r, int depth) { r.depth = depth; r.open = r.kids && opened.count(r.id); r.fav = favs.count(r.id) > 0; if (r.kind == Kind::Sample || r.kind == Kind::File) leafInfo(r); const bool o = r.open; out.push_back(std::move(r)); return o; };
    auto hintRow = [&](const juce::String& id, const juce::String& text, int depth) { add(row(id, text, Kind::Hint), depth); };
    if (!favs.empty() && add(group("fav", "Favoriten", "star"), 0)) { std::vector<Row> all; everything(all); for (auto& r : all) if (favs.count(r.id)) add(r, 1); }
    if (add(group("project", "Aktuelles Projekt", "open"), 0)) {
        if (add(group("project/channels", "Channels", "rack", juce::String((int)p.channels.size())), 1)) for (auto& c : p.channels) add(channelRow(c), 2);
        if (add(group("project/patterns", "Patterns", "piano", juce::String((int)p.patterns.size())), 1)) for (auto& c : p.patterns) add(patternRow(c), 2);
        if (add(group("project/autos", "Automationen", "auto", juce::String((int)p.autos.size())), 1)) for (auto& c : p.autos) add(autoRow(c), 2);
        int n = 0; for (auto& m : p.inserts) for (auto& f : m.fx) n += !f.type.empty();
        if (add(group("project/fx", "Verwendete Effekte", "fx", juce::String(n)), 1)) for (int i = 0; i < (int)p.inserts.size(); i++) for (auto& f : p.inserts[(size_t)i].fx) if (!f.type.empty()) { auto r = row("pf:" + str(f.id), vst::moduleName(f), Kind::UsedFx, nullptr, f.id); r.insert = i; r.note = str(p.inserts[(size_t)i].name); r.colour = hex(p.inserts[(size_t)i].color); add(r, 2); }
        if (add(group("project/inserts", "Mixer-Inserts", "mixer", juce::String((int)p.inserts.size())), 1)) for (int i = 0; i < (int)p.inserts.size(); i++) { auto r = row("pi:" + juce::String(i), str(p.inserts[(size_t)i].name), Kind::Insert); r.insert = i; r.colour = hex(p.inserts[(size_t)i].color); add(r, 2); }
    }
    if (add(group("presets", "Presets", "dice"), 0)) for (auto* d : instruments()) if (!d->presets.empty() && add(group("presets/" + str(d->id), str(d->name), nullptr, juce::String((int)d->presets.size())), 1)) for (int i = 0; i < (int)d->presets.size(); i++) add(presetRow(*d, i, false), 2);
    if (add(group("inst", "Instrumente", "keys"), 0)) { std::string cat; bool open = false; for (auto* d : instruments()) { if (d->cat != cat) { cat = d->cat; open = add(group("inst/" + str(cat), str(cat)), 1); } if (open) add(instrumentRow(*d), 2); } }
    if (add(group("fx", "Effekte", "fx"), 0)) { std::string cat; bool open = false; for (auto* d : effects()) { if (d->cat != cat) { cat = d->cat; open = add(group("fx/" + str(cat), str(cat)), 1); } if (open && add(effectRow(*d), 2)) for (int i = 0; i < (int)d->presets.size(); i++) add(presetRow(*d, i, true), 3); } }
    pluginRows(add);
    if (add(group("samples", "Samples", "wave"), 0)) { juce::StringArray cats; for (auto& b : builtins()) cats.addIfNotAlreadyThere(b.cat); for (auto& c : cats) { int n = 0; for (auto& b : builtins()) n += b.cat == c; if (add(group("samples/" + c, c, nullptr, juce::String(n)), 1)) for (auto& b : builtins()) if (b.cat == c) add(sampleRow(b.id, b.name), 2); } }
    if (add(group("user", "Eigene Samples", "import", juce::String((int)p.samples.size())), 0)) { if (p.samples.empty()) hintRow("user/hint", "Audiodateien hierher ziehen oder mit + importieren", 1); else { std::vector<Row> own; for (auto& [id, x] : userSamples(p)) own.push_back(sampleRow(str(id), str(x->name))); if (order != Sort::Name) for (auto& r : own) leafInfo(r); arrange(own); for (auto& r : own) add(r, 1); } }
    if (add(group("computer", "Computer", "save", juce::String(dirs.size())), 0)) {
        if (dirs.isEmpty()) hintRow("computer/hint", "Mit + einen Musikordner hinzufügen", 1);
        std::function<void(const juce::File&, int)> walk = [&](const juce::File& d, int depth) {
            const auto& l = listing(d); if (l.isEmpty()) hintRow("empty:" + d.getFullPathName(), d.isDirectory() ? "Keine Audiodateien" : "Ordner nicht gefunden", depth);
            std::vector<Row> here; int n = 0; bool more = false; for (auto& f : l) { if (++n > 2000) { more = true; break; } if (f.isDirectory()) { auto r = row("dir:" + f.getFullPathName(), f.getFileName(), Kind::Folder, "open", utf8(f.getFullPathName())); r.kids = true; here.push_back(r); } else here.push_back(fileRow(f)); }
            if (order != Sort::Name) for (auto& r : here) if (r.kind == Kind::File) leafInfo(r); arrange(here);
            for (auto& r : here) if (add(r, depth) && r.kind == Kind::Folder) walk(juce::File(str(r.ref)), depth + 1);
            if (more) hintRow("more:" + d.getFullPathName(), "Weitere Dateien findet die Suche", depth);
        };
        for (auto& path : dirs) { const juce::File d(path); auto r = row("dir:" + path, d.getFileName().isEmpty() ? path : d.getFileName(), Kind::Folder, "open", utf8(path)); r.kids = true; if (add(r, 1)) walk(d, 2); }
    }
    if (add(group("demos", "Demo-Projekte", "play"), 0)) for (int i = 0; i < demos.size(); i++) add(row("d:" + demos[i].getFileName(), demoTitles[i], Kind::Demo, "play", utf8(demos[i].getFullPathName())), 1);
}
/** installed plug-ins by kind and maker, the blocked ones, and how far the search is */
void Browser::pluginRows(const std::function<bool(Row, int)>& add) {
    auto& c = vst::Catalog::get(); const auto all = c.plugins(); const auto blocked = c.blocked();
    if (!add(group("plugins", "Plug-ins", "link", juce::String((int)all.size())), 0)) return;
    auto hint = [&](const juce::String& id, const juce::String& text) { add(row(id, text, Kind::Hint), 1); };
    if (c.scanning()) { const auto q = c.progress(); hint("plugins/progress", q.total ? "Suche läuft: "_u + juce::String(std::min(q.done + 1, q.total)) + " von " + juce::String(q.total) + " · "_u + q.current : "Suche läuft …"_u); }
    else if (all.empty()) hint("plugins/hint", "Keine VST3-Plug-ins gefunden. Mit + suchen oder einen Ordner hinzufügen."_u);
    for (const bool instruments : { true, false }) {
        std::map<juce::String, std::vector<const vst::Info*>> makers; int n = 0; for (auto& x : all) if (x.instrument == instruments) { makers[x.maker.isEmpty() ? juce::String("Ohne Hersteller") : x.maker].push_back(&x); n++; }
        const juce::String id = instruments ? "plugins/inst" : "plugins/fx"; if (!n || !add(group(id, instruments ? "Instrumente" : "Effekte", nullptr, juce::String(n)), 1)) continue;
        for (auto& [maker, list_] : makers) if (add(group(id + "/" + maker, maker, nullptr, juce::String((int)list_.size())), 2)) for (auto* x : list_) add(pluginRow(*x), 3);
    }
    if (!blocked.empty() && add(group("plugins/blocked", "Blockiert", nullptr, juce::String((int)blocked.size())), 1))
        for (auto& b : blocked) { auto r = row("vb:" + b.file, juce::File(b.file).getFileNameWithoutExtension(), Kind::Blocked, "lock", utf8(b.file)); r.sub = b.reason; add(r, 2); }
}
void Browser::changeListenerCallback(juce::ChangeBroadcaster*) { rebuild(); repaint(); }
void Browser::rebuild() {
    std::vector<Row> out;
    if (matchMode && query.isEmpty() && !onlyFav) ranked(out);
    else if (query.isNotEmpty() || onlyFav) {
        std::vector<Row> all; everything(all); juce::StringArray words; words.addTokens(query.toLowerCase(), " ", "");
        for (auto& r : all) { if (onlyFav && !favs.count(r.id)) continue; const auto hay = (r.label + " " + r.note).toLowerCase(); bool ok = true; for (auto& w : words) ok = ok && hay.contains(w); if (!ok) continue; r.fav = favs.count(r.id) > 0; if (r.kind == Kind::Sample || r.kind == Kind::File) leafInfo(r); out.push_back(r); if (out.size() >= 300) break; }
    } else build(out);
    int y = 0; for (auto& r : out) { r.h = r.sub.isNotEmpty() || r.id == "match" ? 36 : r.depth == 0 && query.isEmpty() && !onlyFav ? 28 : 24; r.y = y; y += r.h; }
    list = std::move(out); sig = signature(); tree->setSize(tree->getWidth(), std::max(port->getHeight(), y + 10)); tree->hover = -1; resized(); tree->repaint();
}
juce::String Browser::signature() const {
    const auto& p = s.p(); juce::String x; for (auto& c : p.channels) x << str(c.id + c.name + c.color) << ';'; x << '|'; for (auto& c : p.patterns) x << str(c.id + c.name + c.color) << ';'; x << '|'; for (auto& c : p.autos) x << str(c.id + c.name + c.color) << ';'; x << '|';
    for (auto& m : p.inserts) { x << str(m.name + m.color); for (auto& f : m.fx) x << str(f.id + f.type); x << ';'; } x << '|'; for (auto& [id, v] : p.samples) x << str(id + v->name) << juce::String::toHexString((juce::pointer_sized_int)v.get()) << ';'; for (auto& [id, g] : p.songs) x << str(id) << g.bpm << ',' << g.root << (g.minor ? 'm' : 'd') << ';'; if (matchMode || order == Sort::Fit) x << str(s.ui.source.id) << p.tempo; return x;
}
const Browser::Row* Browser::find(const juce::String& id) const { for (auto& r : list) if (r.id == id) return &r; return nullptr; }
void Browser::changed(uint32_t w) {
    if (!(w & (Channels | Patterns | Autos | Mixer | Samples | Whole | Playlist)) && !((matchMode || order == Sort::Fit) && (w & (State | Params)))) return;
    if (signature() != sig) {
        if (shown.startsWith("s:")) { const auto x = s.p().sample(utf8(shown.substring(2))); if (!x) { preview = nullptr; shown.clear(); stopPlaying(); } else if (x != preview) { preview = x; previewPeaks = makePeaks(*x); wave->repaint(); } }
        rebuild(); repaint();
    }
}

/* ---------- selection and actions ---------- */
void Browser::toggle(const juce::String& id) { if (!opened.erase(id)) opened.insert(id); else if (id.startsWith("dir:")) cache.erase(id.substring(4)); save(); rebuild(); }
void Browser::select(const juce::String& id, bool audition) {
    const auto* found = find(id); if (!found) return; const Row r = *found; sel = id; tree->repaint();
    switch (r.kind) {
        case Kind::Sample: showPreview(id, audition && autoPlay); s.hint(r.label + ": Doppelklick legt einen Sampler-Channel an, Ziehen setzt es in die Playlist"); break;
        case Kind::File: showPreview(id, audition && autoPlay); analyse(id); s.hint(r.label + ": Doppelklick importiert als Sampler-Channel, Ziehen setzt es in die Playlist"); break;
        case Kind::Channel: s.ui.channel = r.ref; s.uiChanged(); break;
        case Kind::Pattern: s.ui.pattern = r.ref; s.ui.source = { tk::PClip::Pattern, r.ref }; s.flush(); s.uiChanged(); break;
        case Kind::Auto: s.ui.source = { tk::PClip::Auto, r.ref }; s.uiChanged(); break;
        case Kind::Insert: s.ui.insert = r.insert; s.uiChanged(); break;
        case Kind::Instrument: s.hint("Doppelklick legt einen neuen Channel an"); break;
        case Kind::Blocked: s.hint(r.label + ": " + r.sub + ". Im Menü: erneut versuchen"); break;
        case Kind::Effect: if (s.ui.insert >= 0 && s.ui.insert < (int)s.p().inserts.size()) s.hint("Doppelklick lädt den Effekt in „"_u + str(s.p().inserts[(size_t)s.ui.insert].name) + "“"_u); break;
        default: break;
    }
}
std::string Browser::sampleOf(const Row& r) { return r.kind == Kind::Sample ? r.ref : r.kind == Kind::File ? importOne(juce::File(str(r.ref))) : std::string(); }
std::string Browser::importOne(const juce::File& f) {
    const auto k = f.getFullPathName(); if (auto i = imported.find(k); i != imported.end() && s.p().samples.count(i->second)) return i->second;
    tk::SamplePtr read; juce::String why; if (auto i = loaded.find(fileId(f)); i != loaded.end()) read = i->second; else read = readFile(f, &why);
    if (!read) { s.toast(why); return {}; }
    auto x = std::make_shared<tk::Sample>(*read); x->id = tk::ops::freshId("s"); std::string id; s.edit("Sample importieren", Samples, [&](tk::Project& q) { id = tk::ops::addSample(q, x); }); if (const auto a = song::cache().find(f)) song::cache().put(s.p().sample(id), *a);
    if (!id.empty()) imported[k] = id; return id;
}
void Browser::activate(const juce::String& id) {
    const auto* found = find(id); if (!found) return; const Row r = *found;
    switch (r.kind) {
        case Kind::Instrument: addInstrument(s, r.ref, r.preset); break;
        case Kind::Effect: addEffect(s, r.ref, r.preset); break;
        case Kind::Sample: addSampler(s, r.ref); break;
        case Kind::File: use(r, false); break;
        case Kind::Channel: s.openPlugin({ r.ref, -1, {} }); break;
        case Kind::Pattern: select(id, false); s.openView("pianoroll"); break;
        case Kind::Auto: select(id, false); s.openView("playlist"); break;
        case Kind::UsedFx: s.openPlugin({ {}, r.insert, r.ref }); break;
        case Kind::Insert: select(id, false); s.openView("mixer"); break;
        case Kind::Demo: openDemo(juce::File(str(r.ref))); break;
        case Kind::Group: case Kind::Folder: toggle(id); break;
        default: break;
    }
}
/** sampler channel or playlist clip from a sample or a file: one undo step, also when the file has to be imported first */
void Browser::use(const Row& r, bool playlist) {
    tk::SamplePtr fresh; std::string sid = r.kind == Kind::Sample ? r.ref : std::string(); const auto path = str(r.ref);
    if (r.kind == Kind::File) {
        if (auto i = imported.find(path); i != imported.end() && s.p().samples.count(i->second)) sid = i->second;
        else { tk::SamplePtr x; juce::String why; if (auto j = loaded.find(r.id); j != loaded.end()) x = j->second; else x = readFile(juce::File(path), &why); if (!x) return s.toast(why); auto y = std::make_shared<tk::Sample>(*x); y->id = tk::ops::freshId("s"); fresh = y; }
    }
    if (!fresh) return playlist ? addToPlaylist(s, sid) : addSampler(s, sid);
    const double t = playlistTick(s); std::string cid; int64_t uid = 0; const juce::File file(path);
    s.edit(playlist ? "Audio-Clip einfügen"_u : "Sampler-Channel"_u, Samples | (playlist ? Playlist : Channels), [&](tk::Project& q) { sid = tk::ops::addSample(q, fresh); if (playlist) { uid = addAudioClip(q, sid, t); return song::intoProject(q, uid, file); } const int i = addSamplerChannel(q, sid, fresh->name); if (i >= 0) cid = q.channels[(size_t)i].id; });
    imported[path] = sid; if (playlist) { s.ui.source = { tk::PClip::Audio, sid }; s.uiChanged(); s.openView("playlist"); } else { s.ui.channel = cid; s.uiChanged(); } s.toast("„"_u + str(fresh->name) + (playlist ? "“ liegt in der Playlist"_u : "“ als Channel hinzugefügt"_u));
    if (uid) song::placed(s, uid, file);
}
void Browser::takeApart(const Row& r) {
    if (r.kind == Kind::Sample) return song::takeApartSample(s, s.p().sample(r.ref));
    const juce::File f(str(r.ref)); tk::SamplePtr x; juce::String why; if (auto j = loaded.find(r.id); j != loaded.end()) x = j->second; else x = readFile(f, &why); if (!x) return s.toast(why);
    auto y = std::make_shared<tk::Sample>(*x); y->id = tk::ops::freshId("s"); if (const auto a = song::cache().find(f)) song::cache().put(y, *a); song::takeApartSample(s, y);
}
void Browser::openDemo(const juce::File& f) {
    const auto go = [this, f] { if (s.openFile(f)) s.setSong(true); };
    if (!s.dirty()) return go(); sure("Änderungen verwerfen?"_u, "Das offene Projekt hat ungespeicherte Änderungen."_u, "Verwerfen", [p = juce::Component::SafePointer<Browser>(this), go] { if (p) go(); });
}
juce::PopupMenu Browser::menuFor(const juce::String& id) {
    const auto* found = find(id); Row r; if (found) r = *found; else if (id == shown && preview) r = id.startsWith("s:") ? sampleRow(id.substring(2), str(preview->name)) : fileRow(juce::File(id.substring(2))); else return {};
    Menu m; m.head(r.label); const juce::Component::SafePointer<Browser> self(this);
    auto item = [&](const juce::String& text, std::function<void(Browser&)> f, bool enabled = true, const juce::String& key = {}) { m.item(text, [self, f] { if (self) f(*self); }, enabled, false, key); };
    const bool usable = r.kind == Kind::Sample || r.kind == Kind::File;
    if (usable) {
        item("Vorhören"_u, [r](Browser& b) { b.showPreview(r.id, true); });
        item("Als neuer Sampler-Channel", [r](Browser& b) { b.use(r, false); }, true, "Eingabe");
        item("In die Playlist", [r](Browser& b) { b.use(r, true); });
        if (const int c = s.curChannel(); c >= 0 && s.p().channels[(size_t)c].data.find("\"sample\"") != std::string::npos) item("In „"_u + str(s.p().channels[(size_t)c].name) + "“ laden"_u, [r, cid = s.ui.channel](Browser& b) { const auto sid = b.sampleOf(r); if (sid.empty()) return; b.s.edit("Sample wechseln", Channels, [&](tk::Project& q) { for (auto& ch : q.channels) if (ch.id == cid) { auto v = juce::JSON::parse(str(ch.data)); if (auto* o = v.getDynamicObject()) { o->setProperty("sample", str(sid)); ch.data = utf8(juce::JSON::toString(v, true)); } } }); });
        if (r.kind == Kind::File) item("Ins Projekt importieren", [r](Browser& b) { if (!b.sampleOf(r).empty()) b.s.toast("„"_u + r.label + "“ liegt unter „Eigene Samples“"_u); });
        if (openSampleEditorHook) item("Im Sample-Editor öffnen"_u, [r](Browser& b) { if (const auto sid = b.sampleOf(r); !sid.empty()) openSampleEditorHook(b.s, sid, 0); });
        const auto known = songOf(r); const double secs = r.kind == Kind::Sample ? (s.p().sample(r.ref) ? s.p().sample(r.ref)->seconds() : 0) : known ? known->seconds : kSong;
        if (secs >= kSong && song::canTakeApart()) item(song::kTakeApartName, [r](Browser& b) { b.takeApart(r); });
        if (secs >= kSong && openSampleEditorHook) item("Raster prüfen"_u, [r](Browser& b) { if (const auto sid = b.sampleOf(r); !sid.empty()) song::checkGrid(b.s, sid); });
        if (known && known->done && song::canMatch()) item("Passt zu diesem Song", [r](Browser& b) { b.setMatching(true, r.id); });
        if (r.kind == Kind::Sample && s.p().samples.count(r.ref)) {
            m.sep();
            item("Umbenennen …"_u, [r](Browser& b) { ask("Sample umbenennen", r.label, [p = juce::Component::SafePointer<Browser>(&b), sid = r.ref](juce::String v) { if (p && v.trim().isNotEmpty()) p->renameSample(sid, v.trim()); }); }, true, "F2");
            item("Löschen …"_u, [r](Browser& b) { const auto uses = sampleUses(b.s.p(), r.ref); juce::StringArray a; for (auto& u : uses) a.add(u); sure("„"_u + r.label + "“ löschen?"_u, uses.empty() ? "Das Sample wird aus dem Projekt entfernt."_u : "Das Sample wird noch benutzt: "_u + a.joinIntoString(", ") + ". Diese Stellen bleiben danach stumm, Audio-Clips werden entfernt.", "Löschen"_u, [p = juce::Component::SafePointer<Browser>(&b), sid = r.ref] { if (p) p->removeSample(sid); }); }, true, "Entf");
        }
    }
    if (r.kind == Kind::Instrument) { item("Als neuer Channel", [r](Browser& b) { addInstrument(b.s, r.ref, r.preset); }, true, "Eingabe"); if (const int c = s.curChannel(); c >= 0) item("Channel „"_u + str(s.p().channels[(size_t)c].name) + "“ ersetzen"_u, [r](Browser& b) { addInstrument(b.s, r.ref, r.preset, true); }); }
    if (r.kind == Kind::Effect && s.ui.insert >= 0 && s.ui.insert < (int)s.p().inserts.size()) item("In „"_u + str(s.p().inserts[(size_t)s.ui.insert].name) + "“ laden"_u, [r](Browser& b) { addEffect(b.s, r.ref, r.preset); }, true, "Eingabe");
    if (r.kind == Kind::Channel) { item("Instrument öffnen"_u, [r](Browser& b) { b.s.openPlugin({ r.ref, -1, {} }); }); item("Im Piano Roll öffnen"_u, [r](Browser& b) { b.s.ui.channel = r.ref; b.s.uiChanged(); b.s.openView("pianoroll"); }); }
    if (r.kind == Kind::Pattern) {
        item("Im Piano Roll öffnen"_u, [r](Browser& b) { b.activate(r.id); });
        item("Ans Ende der Playlist", [r](Browser& b) { const int i = b.s.pattern(r.ref); if (i < 0) return; b.s.edit("Clip einfügen"_u, Playlist, [&](tk::Project& q) { tk::PClip c {}; c.type = tk::PClip::Pattern; c.ref = i; c.t = q.clips.empty() ? 0 : std::ceil(q.songLen() / q.barTicks()) * q.barTicks(); c.d = q.patLen(q.patterns[(size_t)i]); c.gain = c.rate = 1; c.uid = tk::newUid(); c.track = tk::ops::freeTrack(q, c.t, c.d); tk::ops::growTracks(q, c.track + 1); q.clips.push_back(c); }); b.s.openView("playlist"); });
    }
    if (r.kind == Kind::Auto) item("In der Playlist malen", [r](Browser& b) { b.activate(r.id); });
    if (r.kind == Kind::UsedFx) item("Effekt öffnen"_u, [r](Browser& b) { b.activate(r.id); });
    if (r.kind == Kind::Insert) item("Im Mixer zeigen", [r](Browser& b) { b.activate(r.id); });
    if (r.kind == Kind::Blocked) item("Erneut versuchen", [r](Browser&) { vst::Catalog::get().retry(str(r.ref)); });
    if (r.id == "plugins") {
        auto& c = vst::Catalog::get();
        item("Nach neuen Plug-ins suchen", [](Browser&) { vst::Catalog::get().scan(); }, !c.scanning());
        item("Alle neu prüfen"_u, [](Browser&) { vst::Catalog::get().scan(true); }, !c.scanning());
        item("Plug-in-Ordner hinzufügen …"_u, [](Browser& b) { b.pluginChooser = std::make_unique<juce::FileChooser>("Ordner mit VST3-Plug-ins"); b.pluginChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories, [](const juce::FileChooser& f) { if (f.getResult().isDirectory()) { vst::Catalog::get().addFolder(f.getResult()); vst::Catalog::get().scan(); } }); });
        for (auto& d : c.folders()) item("Ordner entfernen: "_u + juce::File(d).getFileName(), [d](Browser&) { vst::Catalog::get().removeFolder(juce::File(d)); vst::Catalog::get().scan(); });
    }
    if (r.kind == Kind::Demo) item("Demo laden", [r](Browser& b) { b.activate(r.id); });
    if (r.id == "user") { item("Audiodateien importieren …"_u, [](Browser& b) { b.chooseFiles(false); }); item("Stems importieren …"_u, [](Browser& b) { b.chooseFiles(true); }); }
    if (r.id == "computer") item("Musikordner hinzufügen …"_u, [](Browser& b) { b.chooseFolder(); });
    if (r.kind == Kind::Folder) { item("Ganzen Ordner analysieren", [r](Browser& b) { b.analyseFolder(juce::File(str(r.ref))); });
        item("Neu einlesen", [](Browser& b) { b.cache.clear(); b.indexFolders(); b.rebuild(); }); if (dirs.contains(str(r.ref))) item("Ordner aus der Liste entfernen", [r](Browser& b) { b.removeFolder(juce::File(str(r.ref))); }); }
    if (usable || r.kind == Kind::Instrument || r.kind == Kind::Effect || r.kind == Kind::Demo) { m.sep(); item(favs.count(r.id) ? "Aus Favoriten entfernen" : "Zu Favoriten", [r](Browser& b) { b.toggleFavourite(r.id); }); }
    return m.m;
}
void Browser::toggleFavourite(const juce::String& id) { if (!favs.erase(id)) favs.insert(id); save(); rebuild(); }
void Browser::setOnlyFavourites(bool b) { onlyFav = b; favB->setToggleState(b, juce::dontSendNotification); save(); rebuild(); }
void Browser::setQuery(const juce::String& q) { search.setText(q, false); query = q.trim(); rebuild(); }

/* ---------- own samples and music folders ---------- */
std::vector<std::string> Browser::importFiles(const juce::Array<juce::File>& files) {
    std::vector<tk::SamplePtr> read; std::vector<std::string> ids;
    for (auto& f : files) {
        if (tk::isStemFile(utf8(f.getFileName()))) { s.importStems({ f }, playlistTick(s)); continue; }
        juce::String why; auto x = readFile(f, &why); if (!x) { s.toast(why); continue; }
        auto y = std::make_shared<tk::Sample>(*x); y->id = tk::ops::freshId("s"); read.push_back(y);
    }
    if (read.empty()) return ids;
    s.edit("Sample importieren", Samples, [&](tk::Project& q) { for (auto& x : read) ids.push_back(tk::ops::addSample(q, x)); });
    opened.insert("user"); save(); rebuild(); select("s:" + str(ids.back()), false); if (const int y = rowY(sel); y >= 0) port->setViewPosition(0, std::max(0, y - port->getHeight() / 2));
    s.toast(ids.size() == 1 ? "„"_u + str(read[0]->name) + "“ importiert"_u : juce::String((int)ids.size()) + " Samples importiert"); return ids;
}
void Browser::renameSample(const std::string& id, const juce::String& name) { s.edit("Sample umbenennen", Samples, [&](tk::Project& q) { auto i = q.samples.find(id); if (i == q.samples.end()) return; auto x = std::make_shared<tk::Sample>(*i->second); x->name = utf8(name); i->second = x; }); }
void Browser::removeSample(const std::string& id) { s.edit("Sample löschen"_u, Samples | Playlist, [&](tk::Project& q) { tk::ops::removeSample(q, id); }); }
void Browser::addFolder(const juce::File& d) { if (!d.isDirectory()) return; dirs.addIfNotAlreadyThere(d.getFullPathName()); opened.insert("computer"); opened.insert("dir:" + d.getFullPathName()); cache.clear(); save(); indexFolders(); rebuild(); }
void Browser::removeFolder(const juce::File& d) { dirs.removeString(d.getFullPathName()); cache.clear(); save(); indexFolders(); rebuild(); }
juce::StringArray Browser::folders() const { return dirs; }
void Browser::indexFolders() {
    worker->analysis.post([p = juce::Component::SafePointer<Browser>(this), list = dirs, stop = &worker->stop] {
        juce::Array<juce::File> found; for (auto& d : list) for (const auto& e : juce::RangedDirectoryIterator(juce::File(d), true, kAudio, juce::File::findFiles | juce::File::ignoreHiddenFiles)) { if (*stop || found.size() >= 5000) break; found.add(e.getFile()); }
        juce::MessageManager::callAsync([p, found] { if (p) { p->indexed = found; if (p->query.isNotEmpty()) p->rebuild(); } });
    });
}
void Browser::chooseFiles(bool stems) {
    chooser = std::make_unique<juce::FileChooser>(stems ? "Stems: eine .stem.mp4 oder mehrere Audiodateien"_u : "Audiodateien importieren"_u, juce::File(), kAudio);
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::canSelectMultipleItems, [this, stems](const juce::FileChooser& c) { if (c.getResults().isEmpty()) return; if (stems) s.importStems(c.getResults(), playlistTick(s)); else importFiles(c.getResults()); });
}
void Browser::chooseFolder() {
    chooser = std::make_unique<juce::FileChooser>("Musikordner hinzufügen"_u, juce::File::getSpecialLocation(juce::File::userMusicDirectory));
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories, [this](const juce::FileChooser& c) { if (c.getResult().isDirectory()) addFolder(c.getResult()); });
}
void Browser::filesDropped(const juce::StringArray& names, int, int) {
    juce::Array<juce::File> files; for (auto& n : names) { const juce::File f(n); if (f.isDirectory()) addFolder(f); else if (!f.hasFileExtension("json;mid;midi")) files.add(f); } if (!files.isEmpty()) importFiles(files);
}
void Browser::fileDragEnter(const juce::StringArray&, int, int) { s.hint("Loslassen: Audiodateien importieren, Ordner zur Liste hinzufügen"_u); }
void Browser::fileDragExit(const juce::StringArray&) {}

/* ---------- drag out ---------- */
juce::var Browser::dragPayload(const juce::String& id) {
    const auto* found = find(id); if (!found) return {}; const Row r = *found;
    switch (r.kind) {
        case Kind::Sample: return dnd::make("sample", str(r.ref));
        case Kind::Instrument: return dnd::make("instrument", str(r.ref), r.preset);
        case Kind::Effect: return dnd::make("effect", str(r.ref), r.preset);
        case Kind::Pattern: return dnd::make("pattern", str(r.ref));
        case Kind::Auto: return dnd::make("auto", str(r.ref));
        case Kind::Channel: return dnd::make("channel", str(r.ref));
        case Kind::File: return dnd::make("file", str(r.ref));     // nothing touches the project before the drop
        default: return {};
    }
}
void Browser::fileDragAt(const juce::String& path, juce::Component& top, juce::Point<int> at, bool release) {
    juce::FileDragAndDropTarget* target = nullptr; juce::Component* where = nullptr; const juce::StringArray files { path };
    if (path.isNotEmpty() && top.getLocalBounds().contains(at)) for (auto* c = top.getComponentAt(at); c; c = c->getParentComponent()) {
        if (c == this || dynamic_cast<juce::DragAndDropContainer*>(c)) break;          // the window itself would import a file dropped anywhere
        if (auto* t = dynamic_cast<juce::FileDragAndDropTarget*>(c); t && t->isInterestedInFileDrag(files)) { target = t; where = c; break; }
    }
    if (over && over != where) if (auto* t = dynamic_cast<juce::FileDragAndDropTarget*>(over.getComponent())) t->fileDragExit(files);
    const bool entered = over == where; over = release ? nullptr : where; if (!target) return; const auto p = where->getLocalPoint(&top, at);
    if (release) return target->filesDropped(files, p.x, p.y);
    if (!entered) target->fileDragEnter(files, p.x, p.y); target->fileDragMove(files, p.x, p.y);
}

/* ---------- preview and analysis ---------- */
void Browser::showPreview(const juce::String& id, bool doPlay) {
    if (id.startsWith("s:")) { const auto x = s.p().sample(utf8(id.substring(2))); if (!x) return; stopPlaying(); shown = id; pendingLoad.clear(); preview = x; previewPeaks = makePeaks(*x); }
    else if (auto i = loaded.find(id); i != loaded.end()) { stopPlaying(); shown = id; pendingLoad.clear(); preview = i->second; previewPeaks = makePeaks(*preview); }
    else { stopPlaying(); shown = id; preview = nullptr; load(juce::File(id.substring(2)), doPlay); resized(); repaint(); wave->repaint(); return; }
    resized(); repaint(); wave->repaint(); if (doPlay) play(0);
}
void Browser::load(const juce::File& f, bool audition) {
    pendingLoad = fileId(f);
    worker->files.post([p = juce::Component::SafePointer<Browser>(this), f, audition] {
        juce::String why; auto x = readFile(f, &why); auto pk = x ? std::make_shared<Peaks>(makePeaks(*x)) : nullptr;
        juce::MessageManager::callAsync([p, f, audition, x, pk, why] {
            if (!p) return; const auto id = fileId(f); if (x) { if (p->loaded.size() >= 6) p->loaded.clear(); p->loaded[id] = x; } if (p->pendingLoad != id) return; p->pendingLoad.clear();
            if (!x) { p->shown.clear(); p->resized(); p->repaint(); return p->s.toast(why); }
            p->preview = x; p->previewPeaks = *pk; p->resized(); p->repaint(); p->wave->repaint(); if (audition) p->play(0);
        });
    });
}
void Browser::play(double from) {
    if (!preview || !s.previewSample) return; from = juce::jlimit(0.0, preview->seconds(), from); s.previewSample(from > 0 ? tk::st::trim(*preview, from) : preview); playFrom = from; playStart = juce::Time::getMillisecondCounter(); playing = true; playB->setIcon("stop");
}
void Browser::stopPlaying() { if (!playing) return; playing = false; if (s.stopPreview) s.stopPreview(); wave->playX = -10; wave->repaint(); playB->setIcon("play"); }
void Browser::frame(double, bool) {
    if (!playing || !preview) return; const double t = playFrom + (juce::Time::getMillisecondCounter() - playStart) * .001; if (t >= preview->seconds()) return stopPlaying();
    const int x = (int)(t / preview->seconds() * wave->getWidth()); if (x != wave->playX) { wave->repaint(wave->playX - 1, 0, 4, wave->getHeight()); wave->playX = x; wave->repaint(x - 1, 0, 4, wave->getHeight()); }
}
const SongInfo* Browser::info(const juce::String& id) const { auto i = infos.find(id); return i == infos.end() ? nullptr : &i->second; }
bool Browser::analysing() const { if (pendingLoad.isNotEmpty() || worker->analysis.busy() || worker->files.busy()) return true; for (auto& [k, v] : infos) if (!v.done) return true; return false; }
void Browser::setInfo(const juce::String& id, const song::Analysis& a) { infos[id] = { a.seconds, a.song.bpm, a.song.first, { a.song.root, a.song.minor, a.song.keySure }, true, a.reliable, a.song }; }
void Browser::analyse(const juce::String& id) {
    tk::SamplePtr x; juce::File file;
    if (id.startsWith("s:")) {
        x = s.p().sample(utf8(id.substring(2))); if (!x) return;
        if (auto i = analysed.find(id); i != analysed.end() && (i->second == x || i->second->ch[0] == x->ch[0])) { i->second = x; return; }
        analysed[id] = x; if (const auto a = song::cache().find(x)) return setInfo(id, *a);
    } else { if (infos.count(id)) return; file = juce::File(id.substring(2)); if (const auto a = song::cache().find(file)) return setInfo(id, *a); }
    SongInfo pending; pending.seconds = x ? x->seconds() : 0; infos[id] = pending;
    worker->analysis.post([p = juce::Component::SafePointer<Browser>(this), id, x, file, stop = &worker->stop] {
        const tk::SamplePtr y = x ? x : readFile(file);
        const auto a = y ? song::analyse(*y, [stop](double) { return !*stop; }) : song::Analysis(); if (*stop) return;
        juce::MessageManager::callAsync([p, id, a, x, file] {
            if (!p) return; p->setInfo(id, a); if (x) song::cache().put(x, a); else { song::cache().put(file, a); song::cache().flush(); }
            p->rebuild(); p->repaint(); p->wave->repaint();
        });
    });
}

/* ---------- whole folders in the background ---------- */
void Browser::analyseFolder(const juce::File& dir) {
    if (worker->total > worker->done) return s.toast("Es läuft schon eine Ordner-Analyse"_u);
    std::vector<juce::File> todo; for (const auto& e : juce::RangedDirectoryIterator(dir, true, kAudio, juce::File::findFiles | juce::File::ignoreHiddenFiles)) { if (todo.size() >= 5000) break; if (!song::cache().find(e.getFile())) todo.push_back(e.getFile()); }
    if (todo.empty()) return s.toast("Alle Dateien in diesem Ordner sind schon analysiert");
    worker->stopFolder = false; worker->done = 0; worker->total = (int)todo.size(); startTimer(200); resized(); repaint();
    worker->folder.post([p = juce::Component::SafePointer<Browser>(this), todo, stop = &worker->stopFolder, done = &worker->done] {
        for (auto& f : todo) {
            if (*stop) return; const auto y = readFile(f); const auto a = y ? song::analyse(*y, [stop](double) { return !*stop; }) : song::Analysis(); if (*stop) return;
            juce::MessageManager::callAsync([p, f, a, done] { if (!p) return; song::cache().put(f, a); p->setInfo(fileId(f), a); ++*done; });
        }
    });
}
void Browser::cancelFolder() { worker->stopFolder = true; worker->done = 0; worker->total = 0; timerCallback(); }
std::pair<int, int> Browser::folderProgress() const { return { worker->done, worker->total }; }
void Browser::timerCallback() {
    const int done = worker->done, total = worker->total; const bool over = done >= total;
    if (over) { stopTimer(); worker->total = 0; worker->done = 0; song::cache().flush(); if (total) s.toast(juce::String(total) + " Songs analysiert"); resized(); rebuild(); repaint(); return; }
    if (done != shownDone) { shownDone = done; song::cache().flush(); rebuild(); } repaint(strip);
}

/* ---------- order and matching ---------- */
/** rows of one list (files of a folder, own samples), in the chosen order; folders stay first */
void Browser::arrange(std::vector<Row>& v) const {
    if (order == Sort::Name) return;
    juce::String unused; const auto ref = reference(unused);
    auto value = [&](const Row& r) -> std::pair<int, double> {
        if (r.kind == Kind::Folder) return { 0, 0 }; const auto i = songOf(r); if (!i || !i->done) return { 2, 0 };
        if (order == Sort::Tempo) return { i->song.bpm > 0 ? 1 : 2, i->song.bpm };
        if (order == Sort::Key) { const auto c = i->song.keySure < song::kMaybeKey ? std::string() : tk::st::camelot({ i->song.root, i->song.minor, 1 }); return { c.empty() ? 2 : 1, c.empty() ? 0 : std::atoi(c.c_str()) * 2 + (c.back() == 'B') }; }
        return { 1, -(double)song::match(ref, i->song).score };
    };
    std::vector<std::pair<std::pair<int, double>, Row>> t; for (auto& r : v) t.push_back({ value(r), r });
    std::stable_sort(t.begin(), t.end(), [](auto& a, auto& b) { return a.first < b.first; }); for (size_t i = 0; i < v.size(); i++) v[i] = t[i].second;
}
tk::PSong Browser::reference(juce::String& name) const {
    auto ofSample = [&](const std::string& id) -> std::optional<tk::PSong> {
        if (auto g = s.p().songs.find(id); g != s.p().songs.end()) return g->second; if (const auto x = s.p().sample(id)) if (const auto a = song::cache().find(x)) return a->song; return {};
    };
    if (matchRow.startsWith("s:")) { if (const auto g = ofSample(utf8(matchRow.substring(2)))) { name = str(s.p().sample(utf8(matchRow.substring(2)))->name); return *g; } }
    else if (matchRow.startsWith("f:")) { const juce::File f(matchRow.substring(2)); if (const auto a = song::cache().find(f)) { name = f.getFileNameWithoutExtension(); return a->song; } }
    if (s.ui.source.type == tk::PClip::Audio) if (const auto g = ofSample(s.ui.source.id)) { name = str(s.p().sample(s.ui.source.id)->name); return *g; }
    tk::PSong g; g.bpm = s.p().tempo; name = "Projekttempo"; return g;
}
void Browser::ranked(std::vector<Row>& out) {
    juce::String name; const auto ref = reference(name); Row head = row("match", "Passt zu: " + name, Kind::Hint); head.note = describe({ 0, ref.bpm, 0, {}, true, false, ref }); head.label << "  (" << juce::String(ref.bpm, 1).replaceCharacter('.', ',') << " BPM"; if (ref.root >= 0) head.label << ", " << song::keyText(ref.root, ref.minor, ref.keySure); head.label << ")"; out.push_back(head);
    std::vector<std::pair<float, Row>> found; std::set<juce::String> names;
    auto add = [&](Row r, const SongInfo& i) { if (r.id == matchRow || (r.kind == Kind::Sample && r.ref == s.ui.source.id && matchRow.isEmpty()) || i.song.bpm <= 0) return; const auto m = song::match(ref, i.song); r.note = juce::String(juce::roundToInt(m.score * 100)) + " %"; r.sub = describe(i); if (!m.text.empty()) r.sub << " · "_u << str(m.text); found.push_back({ m.score, r }); };
    for (auto& [id, x] : userSamples(s.p())) { if (x->seconds() < kSong) continue; auto r = sampleRow(str(id), str(x->name)); analyse(r.id); if (const auto i = songOf(r); i && i->done) { names.insert(r.label); add(r, *i); } }
    for (auto& [f, a] : song::cache().files()) { if (a.seconds < kSong || names.count(f.getFileNameWithoutExtension())) continue; auto r = fileRow(f); setInfo(r.id, a); add(r, infos[r.id]); }
    std::stable_sort(found.begin(), found.end(), [](auto& a, auto& b) { return a.first > b.first; });
    for (auto& [sc, r] : found) { r.fav = favs.count(r.id) > 0; out.push_back(r); if (out.size() > 300) break; }
    if (found.empty()) out.push_back(row("match/none", "Noch keine analysierten Songs. Ordner analysieren oder Songs importieren.", Kind::Hint));
}
void Browser::setSort(Sort v) { order = v; save(); rebuild(); }
void Browser::setMatching(bool on, const juce::String& rowId) { matchMode = on; matchRow = on ? rowId : juce::String(); rebuild(); repaint(); }
juce::PopupMenu Browser::viewMenu() {
    Menu m, by; const juce::Component::SafePointer<Browser> self(this);
    auto entry = [&](Sort v, const juce::String& text) { by.item(text, [self, v] { if (self) self->setSort(v); }, true, order == v); };
    entry(Sort::Name, "Name"); entry(Sort::Tempo, "Tempo"); entry(Sort::Key, "Tonart (Camelot)"); if (song::canMatch()) entry(Sort::Fit, "Passung"); m.sub("Sortieren nach", by.m);
    if (song::canMatch()) m.item("Passt zu …"_u, [self] { if (self) self->setMatching(!self->matchMode); }, true, matchMode);
    m.sep().item("Neue Songs folgen dem Projekttempo", [self] { song::followTempo = !song::followTempo; if (self) self->save(); }, true, song::followTempo);
    return m.m;
}

/* ---------- keyboard ---------- */
void Browser::step(int d) {
    if (list.empty()) return; int i = -1; for (int k = 0; k < (int)list.size(); k++) if (list[(size_t)k].id == sel) i = k;
    for (int n = i < 0 ? 0 : i + d; n >= 0 && n < (int)list.size(); n += d) if (list[(size_t)n].kind != Kind::Hint) { const auto id = list[(size_t)n].id; const Row r = list[(size_t)n]; if (r.kind == Kind::Group || r.kind == Kind::Folder) { sel = id; tree->repaint(); } else select(id, true); const int top = port->getViewPositionY(), y = r.y; if (y < top) port->setViewPosition(0, y); else if (y + r.h > top + port->getHeight()) port->setViewPosition(0, y + r.h - port->getHeight()); return; }
}
bool Browser::key(const juce::KeyPress& k) {
    const int c = k.getKeyCode(); if (k.getModifiers().isCommandDown()) { if (c == 'F') return search.grabKeyboardFocus(), true; return false; }
    const auto* found = find(sel); Row r; if (found) r = *found;
    if (c == juce::KeyPress::downKey) return step(1), true; if (c == juce::KeyPress::upKey) return step(-1), true;
    if (c == juce::KeyPress::rightKey && r.kids) { r.open ? step(1) : toggle(r.id); return true; }
    if (c == juce::KeyPress::leftKey && found) { if (r.open) toggle(r.id); else { for (int i = 0; i < (int)list.size(); i++) if (list[(size_t)i].id == r.id) { while (--i >= 0) if (list[(size_t)i].depth < r.depth) { sel = list[(size_t)i].id; tree->repaint(); break; } break; } } return true; }
    if (c == juce::KeyPress::returnKey && found) return activate(r.id), true;
    if (c == juce::KeyPress::escapeKey && query.isNotEmpty()) return setQuery({}), true;
    const bool own = found && r.kind == Kind::Sample && s.p().samples.count(r.ref);
    if (own && (c == juce::KeyPress::deleteKey || c == juce::KeyPress::backspaceKey)) { sure("„"_u + r.label + "“ löschen?"_u, sampleUses(s.p(), r.ref).empty() ? "Das Sample wird aus dem Projekt entfernt."_u : "Das Sample wird noch benutzt. Die Stellen bleiben danach stumm, Audio-Clips werden entfernt."_u, "Löschen"_u, [p = juce::Component::SafePointer<Browser>(this), id = r.ref] { if (p) p->removeSample(id); }); return true; }
    if (own && c == juce::KeyPress::F2Key) return ask("Sample umbenennen", r.label, [p = juce::Component::SafePointer<Browser>(this), id = r.ref](juce::String v) { if (p && v.trim().isNotEmpty()) p->renameSample(id, v.trim()); }), true;
    return false;
}
} // namespace ui
