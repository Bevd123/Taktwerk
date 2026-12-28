#include <map>
#include "vst/Ui.h"
#include "Session.h"
#include "tk/archive.h"
#include "tk/stems.h"
namespace ui {
juce::String str(const std::string& s) { return juce::String::fromUTF8(s.data(), (int)s.size()); }
std::string utf8(const juce::String& s) { return s.toStdString(); }
std::pair<float, float> Peaks::range(int a, int b) const {
    if (levels.empty() || b <= a) return { 0, 0 }; size_t l = 0; int step = kStep; while (l + 1 < levels.size() && (b - a) >= step * 8) { l++; step *= 4; }
    const auto& v = levels[l]; const int i0 = juce::jlimit(0, (int)v.size(), a / step), i1 = juce::jlimit(0, (int)v.size(), (b + step - 1) / step); std::pair<float, float> r { 0, 0 }; for (int i = i0; i < i1; i++) { r.first = std::min(r.first, v[(size_t)i].first); r.second = std::max(r.second, v[(size_t)i].second); } return r;
}
Session::Session() { formats.registerBasicFormats(); installDecoder(); cur = saved = tk::Project::empty(); fixState(); startTimer(25); }
Session::~Session() { stopTimer(); }
void Session::notify(uint32_t w) { listeners.call([w](Listener& l) { l.changed(w); }); }
void Session::set(tk::ProjectPtr n, uint32_t w) { cur = std::move(n); fixState(); stale = true; if (juce::Time::getMillisecondCounter() - flushed > 25) flush(); notify(w); }
void Session::flush() { if (!stale || !eng) return; stale = false; flushed = juce::Time::getMillisecondCounter(); try { eng->setProject(cur); sentMode = -1; syncMode(); } catch (const std::exception& e) { toast(str(e.what())); } }
void Session::syncMode() { if (!eng || stale) return; const int pat = std::max(0, curPattern()), m = ui.song ? 0 : pat + 1; if (m == sentMode) return; sentMode = m; eng->setMode(ui.song ? tk::Sequencer::Song : tk::Sequencer::Pattern, pat); }
void Session::timerCallback() { flush(); }
void Session::edit(const juce::String& label, uint32_t what, const std::function<void(tk::Project&)>& f) { if (active) active->commit(); auto n = std::make_shared<tk::Project>(*cur); f(*n); if (*n == *cur) return; undos.emplace_back(label, clean(cur)); if (undos.size() > 300) undos.erase(undos.begin()); redos.clear(); set(n, what); }
Session::Gesture::Gesture(Session& x, juce::String l) : s(x), label(std::move(l)) { if (s.active) s.active->commit(); begin = s.cur; s.active = this; }
std::unique_ptr<Session::Gesture> Session::gesture(const juce::String& l) { return std::unique_ptr<Gesture>(new Gesture(*this, l)); }
void Session::Gesture::fromStart(uint32_t w, const std::function<void(tk::Project&)>& f) { if (over) return; auto n = std::make_shared<tk::Project>(*begin); f(*n); touched |= w; s.set(n, w); }
void Session::Gesture::add(uint32_t w, const std::function<void(tk::Project&)>& f) { if (over) return; auto n = std::make_shared<tk::Project>(*s.cur); f(*n); touched |= w; s.set(n, w); }
void Session::Gesture::cancel() { if (over) return; over = true; if (s.active == this) s.active = nullptr; if (s.cur != begin) s.set(begin, touched | Whole); }
Session::Gesture::~Gesture() { commit(); }
void Session::Gesture::commit() { if (s.active == this) s.active = nullptr; if (over) return; over = true; if (silent || s.cur == begin) return; if (*s.cur == *begin) return s.set(begin, touched);   // dragged away and back: no undo step, redo stays
    s.undos.emplace_back(label, s.clean(begin)); if (s.undos.size() > 300) s.undos.erase(s.undos.begin()); s.redos.clear(); s.notify(State); }
void Session::amend(uint32_t w, const std::function<void(tk::Project&)>& f) {
    std::map<tk::ProjectPtr, tk::ProjectPtr> done;   // states appear several times: keep them the same object
    auto fix = [&](tk::ProjectPtr& p) { auto& q = done[p]; if (!q) { auto n = std::make_shared<tk::Project>(*p); f(*n); q = *n == *p ? p : tk::ProjectPtr(n); } p = q; };
    for (auto& u : undos) fix(u.second); for (auto& u : redos) fix(u.second); if (active) fix(active->begin); auto n = cur; fix(n); if (n != cur) set(n, w);
}
void Session::quiet(uint32_t w, const std::function<void(tk::Project&)>& f) { auto n = std::make_shared<tk::Project>(*cur); f(*n); if (*n == *cur) return; redos.clear(); set(n, w); }
void Session::undo() { if (locked) return toast("Während der Aufnahme nicht möglich."_u); if (active) return active->cancel(); if (undos.empty()) return; auto u = undos.back(); undos.pop_back(); redos.emplace_back(u.first, cur); set(u.second, Whole); }
void Session::redo() { if (locked || active || redos.empty()) return; auto u = redos.back(); redos.pop_back(); undos.emplace_back(u.first, cur); set(u.second, Whole); }
juce::String Session::undoLabel() const { return undos.empty() ? juce::String() : undos.back().first; } juce::String Session::redoLabel() const { return redos.empty() ? juce::String() : redos.back().first; }
void Session::fixState() {
    auto& q = *cur; if (channel(ui.channel) < 0) ui.channel = q.channels.empty() ? "" : q.channels[0].id; if (pattern(ui.pattern) < 0) ui.pattern = q.patterns.empty() ? "" : q.patterns[0].id; if (ui.insert >= (int)q.inserts.size()) ui.insert = 0;
    const auto& s = ui.source; const bool ok = s.type == tk::PClip::Pattern ? pattern(s.id) >= 0 : s.type == tk::PClip::Auto ? autom(s.id) >= 0 : q.sample(s.id) != nullptr; if (!ok) ui.source = { tk::PClip::Pattern, ui.pattern };
}
void Session::open(tk::ProjectPtr n, const juce::File& f) { if (active) active->cancel(); stop(); allNotesOff(); undos.clear(); redos.clear(); docs++; saved = n; path = f; peakCache.clear(); ui.channel.clear(); ui.pattern.clear(); ui.source = {}; ui.insert = std::min(1, (int)n->inserts.size() - 1); ui.song = !n->clips.empty(); set(n, Whole); flush(); seek(0); }
bool Session::openFile(const juce::File& f) {
    try {
        tk::LoadReport r; auto p = tk::Project::loadFile(utf8(f.getFullPathName()), &r); if (r.lost.empty()) { open(std::move(p), f); return true; }
        // rescued: no file and unsaved, so that saving asks for a new name and never replaces the damaged original
        open(std::move(p), {}); saved = nullptr; notify(State); juce::StringArray l; for (auto& x : r.lost) l.add(str(x)); if (l.size() > 12) { const int n = l.size() - 11; l.removeRange(11, n); l.add("und "_u + juce::String(n) + " weitere"); }
        const auto text = "Die Datei „"_u + f.getFileName() + "“ ist beschädigt. Alles Lesbare wurde geöffnet, das hier fehlt:\n\n"_u + l.joinIntoString("\n") + "\n\nBeim Speichern wählst du einen neuen Namen, die beschädigte Datei bleibt unverändert."_u; if (warn) warn("Projekt teilweise gerettet"_u, text); else toast(text); return true;
    } catch (const std::exception& e) { toast(str(e.what())); return false; }
}
bool Session::saveFile(const juce::File& f) { try { ui::vst::syncState(*this); const auto p = settled(); p->saveFile(utf8(f.getFullPathName())); saved = p; path = f; notify(State); return true; } catch (const std::exception& e) { toast(str(e.what())); return false; } }
namespace {
tk::Audio readAll(std::unique_ptr<juce::AudioFormatReader> r, const juce::String& name) {
    if (!r || r->lengthInSamples <= 0) throw std::runtime_error(utf8("Dieses Audioformat kann hier nicht gelesen werden: "_u + name)); if (r->lengthInSamples > 48000LL * 3600) throw std::runtime_error(utf8("Die Datei ist länger als eine Stunde: "_u + name));
    juce::AudioBuffer<float> b(2, (int)r->lengthInSamples); r->read(&b, 0, b.getNumSamples(), 0, true, true); tk::Audio a; a.sampleRate = r->sampleRate; a.l.assign(b.getReadPointer(0), b.getReadPointer(0) + b.getNumSamples()); if (r->numChannels > 1) a.r.assign(b.getReadPointer(1), b.getReadPointer(1) + b.getNumSamples()); else a.r = a.l; return a;
}
/** archives hold the original files of imported songs: decode them the same way as the import does. Called from several threads */
tk::Audio decodeBytes(const std::vector<uint8_t>& d, const std::string&) { juce::AudioFormatManager m; m.registerBasicFormats(); return readAll(std::unique_ptr<juce::AudioFormatReader>(m.createReaderFor(std::make_unique<juce::MemoryInputStream>(d.data(), d.size(), false))), "Song im Projekt"); }
}
tk::ProjectPtr Session::newProject() { auto p = std::make_shared<tk::Project>(*tk::Project::empty()); if (auto f = tk::ops::newFx("limiter"); !f.type.empty() && !p->inserts.empty() && !p->inserts[0].fx.empty()) p->inserts[0].fx.back() = std::move(f); return p; }
void Session::installDecoder() { tk::setAudioDecoder(decodeBytes); }
tk::Audio Session::decode(const juce::File& f) { return readAll(std::unique_ptr<juce::AudioFormatReader>(formats.createReaderFor(f)), f.getFileName()); }
std::shared_ptr<tk::Sample> loadSample(const juce::File& f) {
    auto s = std::make_shared<tk::Sample>(); tk::Audio a; bool done = false;
    // compressed songs stay in the project as they are; WAV and AIFF pack better with the archive's own codec. They are decoded from the very bytes that are kept,
    // by the same function that will open the project later: the content decides, not the file name
    if (f.hasFileExtension("mp3;m4a;aac;mp4;ogg;oga;wma;flac") && f.getSize() < (juce::int64)1 << 30) {
        juce::MemoryBlock raw; if (f.loadFileAsData(raw) && raw.getSize() > 0) { const auto* p = static_cast<const uint8_t*>(raw.getData()); auto bytes = std::make_shared<const std::vector<uint8_t>>(p, p + raw.getSize()); const auto type = utf8(f.getFileExtension().substring(1).toLowerCase()); try { a = decodeBytes(*bytes, type); s->file = std::move(bytes); s->fileType = type; done = true; } catch (const std::exception&) {} }   // readable only as a file: the audio itself is stored
    }
    if (!done) { juce::AudioFormatManager m; m.registerBasicFormats(); a = readAll(std::unique_ptr<juce::AudioFormatReader>(m.createReaderFor(f)), f.getFileName()); }
    s->id = tk::ops::freshId("s"); s->name = utf8(f.getFileNameWithoutExtension()); s->sampleRate = a.sampleRate; const bool mono = a.l == a.r; s->ch[0] = std::move(a.l); if (!mono) s->ch[1] = std::move(a.r); return s;
}
std::string Session::importAudio(const juce::File& f) {
    try { const auto s = loadSample(f); std::string id; edit("Sample importieren", Samples, [&](tk::Project& q) { id = tk::ops::addSample(q, s); }); return id; }
    catch (const std::exception& e) { toast(str(e.what())); return {}; }
}
bool Session::importStems(const juce::Array<juce::File>& list, double t) {
    try {
        std::vector<std::string> paths; for (auto& f : list) paths.push_back(utf8(f.getFullPathName()));
        auto parts = tk::readStems(paths, [this](const std::vector<uint8_t>& aac) { juce::TemporaryFile x(".aac"); x.getFile().replaceWithData(aac.data(), aac.size()); try { return decode(x.getFile()); } catch (const std::exception&) { throw std::runtime_error("Der Ton in .stem.mp4 (AAC) kann hier noch nicht gelesen werden. Bitte einzelne WAV-Dateien verwenden."); } }, [this](const std::string& x) { return decode(juce::File(str(x))); });
        const auto n = parts.size(); std::vector<int64_t> made; edit("Stems importieren", Playlist | Mixer | Samples, [&](tk::Project& q) { const auto old = q.clips.size(); q = *tk::addStems(q, std::move(parts), t); for (size_t i = old; i < q.clips.size(); i++) { auto& c = q.clips[i]; if (!c.uid) c.uid = tk::newUid(); auto& tr = q.tracks[(size_t)c.track]; const auto& m = q.inserts[(size_t)c.insert]; tr.name = m.name; tr.color = q.inserts[(size_t)c.insert].color = c.color = tk::ops::kPalette[(i - old) * 3 % 10]; made.push_back(c.uid); } const auto g = tk::ops::freshId("g"); if (made.size() > 1) for (size_t i = old; i < q.clips.size(); i++) q.clips[i].group = g; });
        if (stemsPlaced) stemsPlaced(made, list.size() == 1 ? list[0] : juce::File()); setSong(true); toast(juce::String((int)n) + " Stems importiert"); return true;
    } catch (const std::exception& e) { toast(str(e.what())); return false; }
}
std::shared_ptr<const Peaks> Session::peaks(const std::string& id) {
    const auto s = cur->sample(id); if (!s) return nullptr; auto& e = peakCache[id]; if (e.first == s) return e.second; auto p = std::make_shared<Peaks>(); p->frames = s->frames(); const float *l = s->left(), *r = s->right(); std::vector<std::pair<float, float>> v((size_t)(p->frames / Peaks::kStep + 1));
    for (int i = 0; i < p->frames; i++) { auto& q = v[(size_t)(i / Peaks::kStep)]; const float lo = std::min(l[i], r[i]), hi = std::max(l[i], r[i]); q.first = std::min(q.first, lo); q.second = std::max(q.second, hi); } p->levels.push_back(v);
    while (v.size() > 64) { std::vector<std::pair<float, float>> w((v.size() + 3) / 4); for (size_t i = 0; i < v.size(); i++) { w[i / 4].first = std::min(w[i / 4].first, v[i].first); w[i / 4].second = std::max(w[i / 4].second, v[i].second); } p->levels.push_back(w); v = std::move(w); } e = { s, p }; return p;
}
float Session::value(const std::string& x) const { return tk::ops::value(*cur, cur->resolve(x)); }
float Session::shown(const std::string& x) const {
    if (!ridden.count(x) && playing() && ui.song) { const double t = tick(); const tk::PClip* best = nullptr; for (auto& c : cur->clips) if (c.type == tk::PClip::Auto && !c.mute && c.ref >= 0 && cur->autos[(size_t)c.ref].target == x && c.t <= t && (!best || c.t > best->t)) best = &c; if (best) { const auto& a = cur->autos[(size_t)best->ref]; return a.addr.def.denorm(a.value(std::min(t, best->t + best->d) - best->t + best->off)); } } return value(x);
}
void Session::setValue(const std::string& x, float v, Gesture* g) { const auto a = cur->resolve(x); if (a.kind == tk::ParamAddr::None) return; if (eng) eng->setParam(a, a.def.options.empty() ? juce::jlimit(a.def.min, a.def.max, v) : v); if (ride && ride(x, v)) { if (g) g->silent = true; return; } auto f = [&](tk::Project& q) { tk::ops::setValue(q, a, v); }; g ? g->add(Params, f) : edit(str(tk::ops::displayName(*cur, a)), Params, f); }
template <class T> static int find(const std::vector<T>& v, const std::string& id) { for (size_t i = 0; i < v.size(); i++) if (v[i].id == id) return (int)i; return -1; }
int Session::channel(const std::string& i) const { return find(cur->channels, i); } int Session::pattern(const std::string& i) const { return find(cur->patterns, i); } int Session::autom(const std::string& i) const { return find(cur->autos, i); } int Session::curChannel() const { return channel(ui.channel); } int Session::curPattern() const { return pattern(ui.pattern); }
const tk::PClip* Session::clip(int64_t u) const { for (auto& c : cur->clips) if (c.uid == u) return &c; return nullptr; }
const tk::ModuleDef* Session::instrument(const std::string& t) const { if (tk::isExternal(t)) return ui::vst::lookup(const_cast<Session&>(*this), t); auto& m = tk::Defs::get().instruments; auto i = m.find(t); return i == m.end() ? nullptr : &i->second; } const tk::ModuleDef* Session::effect(const std::string& t) const { if (tk::isExternal(t)) return ui::vst::lookup(const_cast<Session&>(*this), t); auto& m = tk::Defs::get().effects; auto i = m.find(t); return i == m.end() ? nullptr : &i->second; }
void Session::setEngine(std::unique_ptr<tk::Engine> e) { if (eng) ui::vst::syncState(*this); eng = std::move(e); sentMode = -1; held.clear(); if (eng) { eng->setLoop(ui.loop); stale = true; flush(); } notify(Transport); }
bool Session::playing() const { return eng && eng->playing(); } double Session::tick() const { return eng ? eng->tick() : 0; }
void Session::prepareTransport() { if (!eng) return; flush(); syncMode(); eng->setLoop(ui.song ? ui.loop && cur->loopOn : true); }
void Session::play() { if (!eng) return toast("Kein Audiogerät gefunden."_u); prepareTransport(); eng->play(); notify(Transport); }
void Session::reportRender(const std::vector<std::string>& w) {
    if (w.empty()) return; juce::StringArray l; for (auto& x : w) l.add(str(x)); const auto text = l.joinIntoString("\n");
    if (warn) warn("Nicht alles ist zu hören"_u, text); else toast(text);
}
void Session::stop() { if (eng) eng->stop(); notify(Transport); } void Session::seek(double t) { if (eng) eng->seek(std::max(0.0, t)); notify(Transport); }
void Session::setSong(bool s) { if (ui.song == s) return; const bool was = playing(); if (was) stop(); ui.song = s; stale = true; flush(); seek(0); if (was) play(); notify(State); }
void Session::noteOn(const std::string& c, float k, float v) { const int i = channel(c); if (i < 0 || !eng) return; noteOff(c, k); const auto id = liveId++; held[{ c, (int)std::lround(k) }] = id; eng->noteOn(i, { id, k, v, 0, 0 }); }
void Session::noteOff(const std::string& c, float k) { auto h = held.find({ c, (int)std::lround(k) }); if (h == held.end()) return; const int i = channel(c); if (i >= 0 && eng) eng->noteOff(i, h->second); held.erase(h); }
void Session::allNotesOff() { while (!held.empty()) { auto k = held.begin()->first; noteOff(k.first, (float)k.second); held.erase(k); } }
} // namespace ui
