#include "BrowserSongs.h"
#include "SampleEditor.h"
#include "tk/sampletools.h"
#include "tk/stems.h"
#include <cmath>
namespace ui::song {
namespace {
constexpr double kShort = 20;   // seconds: only songs get a grid of their own when they are placed
}
bool followTempo = true;
std::function<tk::PSong(const tk::Sample&, std::function<bool(double)>)> analyser = [](const tk::Sample& s, std::function<bool(double)> p) { return tk::st::analyseSong(s, std::move(p)); };
Analysis analyse(const tk::Sample& s, const std::function<bool(double)>& progress) {
    bool stopped = false; auto step = [&](double p) { if (progress && !progress(p)) stopped = true; return !stopped; };
    Analysis a; a.seconds = s.seconds(); if (a.seconds < 1.5 || !step(0)) return a;
    a.song = analyser(s, step); if (stopped || !step(1)) return { {}, a.seconds, false };
    a.reliable = a.song.gridSure >= kSureGrid; return a;
}
juce::String keyText(int root, bool minor, float sure) {
    if (root < 0) return {}; if (sure < kMaybeKey) return "Tonart unklar"; const tk::st::Key k { root, minor, 1 };
    return (sure < kSureKey ? "vermutlich " : "") + str(tk::st::keyName(k)) + " " + str(tk::st::camelot(k));
}
tk::mix::Match match(const tk::PSong& a, const tk::PSong& b) {
    auto x = a, y = b; const bool known = a.root >= 0 && b.root >= 0; const float sure = std::min(a.keySure, b.keySure); if (known && sure < kMaybeKey) x.root = y.root = -1;
    auto m = tk::mix::match(x, y); if (known && sure < kSureKey) m.text += sure < kMaybeKey ? " (Tonart unklar)" : " (Tonart vermutlich)"; return m;
}
juce::String describe(const tk::PSong& g, double sec) {
    juce::StringArray a; if (g.bpm > 0) a.add(juce::String(g.bpm, 2).trimCharactersAtEnd("0").trimCharactersAtEnd(".").replaceCharacter('.', ',') + " BPM");
    if (g.root >= 0) a.add(keyText(g.root, g.minor, g.keySure));
    const int n = juce::roundToInt(sec); if (sec >= 60) a.add(juce::String(n / 60) + ":" + juce::String(n % 60).paddedLeft('0', 2)); else a.add(juce::String(sec, 2).replaceCharacter('.', ',') + " s");
    if (g.bpm > 0 && g.gridSure < kSureGrid) a.add("Raster prüfen"_u);
    return a.joinIntoString(" · "_u);
}

/* ---------- cache ---------- */
Cache& cache() { static Cache c; return c; }
juce::String Cache::key(const juce::File& f) { return f.getFullPathName() + "|" + juce::String(f.getSize()) + "|" + juce::String(f.getLastModificationTime().toMilliseconds()); }
std::optional<Analysis> Cache::find(const juce::File& f) const { if (f == juce::File()) return {}; const auto i = byFile.find(key(f)); return i == byFile.end() ? std::optional<Analysis>() : i->second; }
void Cache::put(const juce::File& f, const Analysis& a) { byFile[key(f)] = a; changed = true; }
std::optional<Analysis> Cache::find(const tk::SamplePtr& s) const { for (auto& [w, a] : bySample) if (w.lock() == s) return a; return {}; }
void Cache::put(const tk::SamplePtr& s, const Analysis& a) { std::erase_if(bySample, [&](auto& e) { auto x = e.first.lock(); return !x || x == s; }); bySample.push_back({ s, a }); }
std::vector<std::pair<juce::File, Analysis>> Cache::files() const {
    std::vector<std::pair<juce::File, Analysis>> out; for (auto& [k, a] : byFile) { const juce::File f(k.upToLastOccurrenceOf("|", false, false).upToLastOccurrenceOf("|", false, false)); if (f.existsAsFile() && key(f) == k) out.push_back({ f, a }); } return out;
}
void Cache::open(const juce::File& f) {
    flush(); path = f; byFile.clear(); changed = false; const auto v = juce::JSON::parse(f.loadFileAsString()); const auto* o = v.getDynamicObject(); if (!o) return;
    for (const auto& p : o->getProperties()) {
        const auto& x = p.value; if (!x.hasProperty("gs")) continue;   // from before the analysis said how sure it is: look again
        Analysis a; a.seconds = x["len"]; a.song.gridSure = (float)(double)x["gs"]; a.song.keySure = (float)(double)x["ks"]; a.reliable = a.song.gridSure >= kSureGrid; a.song.bpm = x["bpm"]; a.song.first = x["first"]; a.song.root = (int)x["root"]; a.song.minor = x["minor"]; a.song.beatsPerBar = std::max(1, (int)x.getProperty("sig", 4));
        if (const auto* m = x["marks"].getArray()) for (int i = 0; i + 1 < m->size(); i += 2) a.song.marks.push_back({ (double)(*m)[i], (double)(*m)[i + 1] });
        if (const auto* m = x["sections"].getArray()) for (int i = 0; i + 1 < m->size(); i += 2) a.song.sections.push_back({ (double)(*m)[i], utf8((*m)[i + 1].toString()) });
        byFile[p.name.toString()] = a;
    }
}
void Cache::flush() {
    if (!changed || path == juce::File()) return; changed = false; auto* o = new juce::DynamicObject; const juce::var root(o);
    for (auto& [k, a] : byFile) {
        auto* x = new juce::DynamicObject; x->setProperty("len", a.seconds); x->setProperty("gs", a.song.gridSure); x->setProperty("ks", a.song.keySure); x->setProperty("bpm", a.song.bpm); x->setProperty("first", a.song.first); x->setProperty("root", a.song.root); x->setProperty("minor", a.song.minor); x->setProperty("sig", a.song.beatsPerBar);
        juce::Array<juce::var> m, sec; for (auto& w : a.song.marks) { m.add(w.sec); m.add(w.beat); } for (auto& c : a.song.sections) { sec.add(c.beat); sec.add(str(c.name)); } x->setProperty("marks", m); x->setProperty("sections", sec); o->setProperty(juce::Identifier(k), juce::var(x));
    }
    path.getParentDirectory().createDirectory(); path.replaceWithText(juce::JSON::toString(root, true));
}

/* ---------- into the project ---------- */
namespace {
void follow(tk::Project& p, tk::PClip& c, const Analysis& a, bool force = false) {
    const auto s = p.sample(c.sample); if (!s) return; p.songs.emplace(c.sample, a.song);      // a grid that was edited before stays
    const auto& g = p.songs[c.sample]; if (!(force || (followTempo && g.gridSure >= kSureGrid)) || c.warp || g.bpm <= 0 || c.off != 0) return;
    const double head = tk::beatAt(g, 0), beats = tk::beatAt(g, s->seconds()) - head, bar = p.barTicks();
    // the first bar line of the song lands on a bar line of the project, at or after the drop
    const double lead = -head * tk::kPPQ; double t = std::ceil(c.t / bar - 1e-6) * bar - lead; while (t < c.t - 1e-6) t += bar;
    c.warp = true; c.stretch = false; c.rate = 1; c.t = std::max(0.0, std::round(t)); c.d = std::max(1.0, std::round(beats * tk::kPPQ));
    for (auto& o : p.clips) if (&o != &c && o.track == c.track && o.t < c.t + c.d && o.t + o.d > c.t) { c.track = tk::ops::freeTrack(p, c.t, c.d, c.track); tk::ops::growTracks(p, c.track + 1); break; }
}
tk::PClip* clipOf(tk::Project& p, int64_t uid) { for (auto& c : p.clips) if (c.uid == uid && c.type == tk::PClip::Audio) return &c; return nullptr; }
std::optional<Analysis> known(const tk::Project& p, const std::string& id, const juce::File& file) {
    const auto s = p.sample(id); if (!s) return {};
    if (auto i = p.songs.find(id); i != p.songs.end()) return Analysis { i->second, s->seconds(), i->second.gridSure >= kSureGrid };
    if (auto a = cache().find(file)) return a; return cache().find(s);
}
/** background analysis: work() runs on the thread, done() afterwards on the message thread */
struct Later : juce::Thread {
    std::atomic<bool> running { true }; std::function<Analysis(const std::function<bool(double)>&)> work; std::function<void(const Analysis&)> done;
    Later(decltype(work) w, decltype(done) d) : Thread("Songanalyse"), work(std::move(w)), done(std::move(d)) {}
    ~Later() override { stopThread(60000); masterReference.clear(); }
    void run() override { const auto a = work([this](double) { return !threadShouldExit(); }); if (threadShouldExit()) return; juce::MessageManager::callAsync([w = juce::WeakReference<Later>(this), a] { if (auto* me = w.get()) { me->running = false; me->done(a); } }); }
    JUCE_DECLARE_WEAK_REFERENCEABLE(Later)
};
std::vector<std::unique_ptr<Later>>& waiting() { static std::vector<std::unique_ptr<Later>> v; return v; }
void offerTempo(Session& s, const tk::PSong& g) {
    if (g.bpm <= 0 || g.gridSure < kSureGrid || std::abs(g.bpm - s.p().tempo) < .005) return; const double bpm = g.bpm;
    sure("Tempo übernehmen?"_u, "Der erste Song hat "_u + juce::String(bpm, 2).trimCharactersAtEnd("0").trimCharactersAtEnd(".") + " BPM. Soll das Projekt dieses Tempo bekommen?", "Tempo übernehmen"_u, [&s, bpm] { s.setValue("tempo", (float)bpm); });
}
bool only(const tk::Project& p, int64_t uid) { for (auto& c : p.clips) if (c.uid != uid) return false; return true; }
void note(Session& s, int64_t uid) {
    if (const auto* c = s.clip(uid); c && needsGridCheck(s.p(), *c)) if (const auto x = s.p().sample(c->sample)) s.toast("„"_u + str(x->name) + "“ liegt unverändert in der Playlist: Raster prüfen"_u);
}
void start(decltype(Later::work) work, decltype(Later::done) done) {
    std::erase_if(waiting(), [](auto& l) { return !l->running; }); waiting().push_back(std::make_unique<Later>(std::move(work), std::move(done))); waiting().back()->startThread(juce::Thread::Priority::low);
}
/* ---------- stems ---------- */
using Members = std::vector<std::pair<int64_t, tk::SamplePtr>>;
/** the parts added up; parts with another rate are resampled */
tk::SamplePtr mixDown(const Members& m) {
    auto out = std::make_shared<tk::Sample>(); out->sampleRate = m[0].second->sampleRate;
    for (auto& [uid, part] : m) {
        const tk::SamplePtr x = part->sampleRate == out->sampleRate ? part : tk::st::resample(*part, out->sampleRate);
        for (int c = 0; c < 2; c++) { auto& d = out->ch[c]; const float* in = c ? x->right() : x->left(); if ((int)d.size() < x->frames()) d.resize((size_t)x->frames(), 0.f); for (int i = 0; i < x->frames(); i++) d[(size_t)i] += in[i]; }
    }
    return out;
}
/** the first track of a .stem.mp4; null if there is none or this system cannot decode it */
tk::SamplePtr fullMix(const juce::File& f) {
    if (!f.existsAsFile() || !tk::isStemFile(utf8(f.getFileName()))) return {};
    try {
        juce::MemoryBlock raw; if (!f.loadFileAsData(raw)) return {}; const auto* p = static_cast<const uint8_t*>(raw.getData()); const auto m = tk::demuxStems({ p, p + raw.getSize() }); if (m.tracks.empty() || m.tracks[0].adts.empty()) return {};
        juce::TemporaryFile t(".aac"); t.getFile().replaceWithData(m.tracks[0].adts.data(), m.tracks[0].adts.size()); return loadSample(t.getFile());
    } catch (const std::exception&) { return {}; }
}
/** one grid for all parts; they move and warp together or not at all */
void followStems(tk::Project& p, const Members& m, const Analysis& a, bool force = false) {
    std::vector<tk::PClip*> l; for (auto& [uid, x] : m) if (auto* c = clipOf(p, uid); c && p.sample(c->sample) == x) l.push_back(c);
    if (l.empty()) return; for (auto* c : l) p.songs.emplace(c->sample, a.song);
    const auto g = p.songs[l[0]->sample]; if (!(force || (followTempo && g.gridSure >= kSureGrid)) || g.bpm <= 0) return;
    for (auto* c : l) if (c->warp || c->off != 0 || c->t != l[0]->t) return;           // edited meanwhile: leave the clips as they are
    double seconds = 0; for (auto* c : l) seconds = std::max(seconds, p.sample(c->sample)->seconds());
    const double head = tk::beatAt(g, 0), lead = -head * tk::kPPQ, bar = p.barTicks(), d = std::max(1.0, std::round((tk::beatAt(g, seconds) - head) * tk::kPPQ)), was = l[0]->t;
    double t = std::ceil(was / bar - 1e-6) * bar - lead; while (t < was - 1e-6) t += bar; t = std::max(0.0, std::round(t));
    for (auto* c : l) { c->warp = true; c->stretch = false; c->rate = 1; c->t = t; c->d = d; }
    auto own = [&](const tk::PClip& o) { return std::find(l.begin(), l.end(), &o) != l.end(); }; int lo = l[0]->track, hi = lo; for (auto* c : l) { lo = std::min(lo, c->track); hi = std::max(hi, c->track); }
    auto taken = [&](int shift) { for (const auto& o : p.clips) if (!own(o) && o.track >= lo + shift && o.track <= hi + shift && o.t < t + d && o.t + o.d > t) return true; return false; };
    int shift = 0; while (taken(shift)) shift++; if (shift) { for (auto* c : l) c->track += shift; tk::ops::growTracks(p, hi + shift + 1); }   // the longer clips need room
}
void applyStems(Session& s, const Members& m, const Analysis& a, bool first) {
    bool alive = false; for (auto& [uid, x] : m) if (const auto* c = s.clip(uid)) alive |= s.p().sample(c->sample) == x;
    if (!alive || a.song.bpm <= 0) return; s.amend(Playlist | Samples, [&](tk::Project& p) { followStems(p, m, a); }); note(s, m[0].first); if (first) offerTempo(s, a.song);
}
}
void intoProject(tk::Project& p, int64_t uid, const juce::File& file) {
    auto* c = clipOf(p, uid); if (!c) return; const auto s = p.sample(c->sample); if (!s || s->seconds() < kShort) return; if (auto a = known(p, c->sample, file)) follow(p, *c, *a);
}
void placed(Session& s, int64_t uid, const juce::File& file) {
    const auto* c = s.clip(uid); if (!c || c->type != tk::PClip::Audio) return; const auto x = s.p().sample(c->sample); if (!x || x->seconds() < kShort) return; const bool first = only(s.p(), uid);
    if (auto i = s.p().songs.find(c->sample); i != s.p().songs.end()) { note(s, uid); if (first) offerTempo(s, i->second); return; }
    start([x](const std::function<bool(double)>& go) { return analyse(*x, go); }, [&s, x, uid, first, file](const Analysis& a) {
        cache().put(x, a); if (file != juce::File()) { cache().put(file, a); cache().flush(); }
        const auto* k = s.clip(uid); if (!k || s.p().sample(k->sample) != x || a.song.bpm <= 0) return;
        s.amend(Playlist | Samples, [&](tk::Project& p) { if (auto* q = clipOf(p, uid)) follow(p, *q, a); }); note(s, uid); if (first) offerTempo(s, a.song);
    });
}

bool needsGridCheck(const tk::Project& p, const tk::PClip& c) {
    if (c.type != tk::PClip::Audio || c.warp) return false; const auto i = p.songs.find(c.sample); const auto x = p.sample(c.sample); return i != p.songs.end() && x && x->seconds() >= kShort && i->second.bpm > 0 && i->second.gridSure < kSureGrid;
}
namespace { std::string& asked() { static std::string s; return s; } }
void checkGrid(Session& s, const std::string& id) { if (!openSampleEditorHook || !s.p().sample(id)) return; asked() = id; openSampleEditorHook(s, id, 0); s.uiChanged(); }
bool takeCheckRequest(const std::string& id) { if (asked() != id) return false; asked().clear(); return true; }
void confirmed(tk::Project& p, const std::string& id, tk::PSong g) {
    g.gridSure = 1; p.songs[id] = g; std::vector<int64_t> uids; for (auto& c : p.clips) if (c.type == tk::PClip::Audio && c.sample == id) uids.push_back(c.uid);
    for (auto uid : uids) {
        auto* c = clipOf(p, uid); if (!c || c->warp) continue; const auto x = p.sample(id); if (!x) return; const Analysis a { g, x->seconds(), true };
        if (c->group.empty()) { follow(p, *c, a, true); continue; }
        Members m; for (auto& o : p.clips) if (o.type == tk::PClip::Audio && o.group == c->group && o.t == c->t) if (auto y = p.sample(o.sample); y && std::abs(y->seconds() - x->seconds()) <= .5) { m.push_back({ o.uid, y }); p.songs[o.sample] = g; }
        followStems(p, m, a, true);
    }
}

bool looksLikeStems(const std::vector<double>& v) { if (v.size() < 2) return false; const auto [lo, hi] = std::minmax_element(v.begin(), v.end()); return *hi - *lo <= .5; }
void placedStems(Session& s, const std::vector<int64_t>& uids, const juce::File& file) {
    Members m; for (auto uid : uids) if (const auto* c = s.clip(uid); c && c->type == tk::PClip::Audio) if (auto x = s.p().sample(c->sample); x && x->frames() > 0) m.push_back({ uid, x });
    if (m.empty()) return; double seconds = 0; for (auto& [uid, x] : m) seconds = std::max(seconds, x->seconds()); if (seconds < kShort) return;
    bool first = true; for (auto& c : s.p().clips) first &= std::any_of(m.begin(), m.end(), [&](auto& e) { return e.first == c.uid; });
    for (auto& [uid, x] : m) if (auto i = s.p().songs.find(s.clip(uid)->sample); i != s.p().songs.end()) return applyStems(s, m, { i->second, seconds, i->second.gridSure >= kSureGrid }, first);
    start([m, file](const std::function<bool(double)>& go) { auto x = fullMix(file); if (!x) x = mixDown(m); return analyse(*x, go); }, [&s, m, first](const Analysis& a) { applyStems(s, m, a, first); });
}

/* ---------- taking apart ---------- */
namespace { tk::st::Parts realSeparate(const tk::Sample& s, std::function<bool(double)> f) { return tk::st::separate(s, std::move(f)); } std::vector<int64_t> realParts(tk::Project& p, int64_t c, const tk::st::Parts& q) { return tk::remix::toParts(p, c, q); } int probed = -1; }
Separator separator = realSeparate; PartsMaker partsMaker = realParts;
void setSplitters(Separator a, PartsMaker b) { separator = a ? std::move(a) : Separator(realSeparate); partsMaker = b ? std::move(b) : PartsMaker(realParts); probed = -1; }
bool canTakeApart() {
    if (probed < 0) {
        auto x = std::make_shared<tk::Sample>(); x->id = "probe"; x->ch[0].assign(22050, 0.f); for (size_t i = 0; i < x->ch[0].size(); i++) x->ch[0][i] = (i % 5000 < 200 ? .5f : .1f) * (float)std::sin((double)i * .03);
        const auto parts = separator(*x, {}); probed = 0;
        if (parts.drums) { tk::Project p = *tk::Project::empty(); p.samples["probe"] = x; tk::PClip c {}; c.type = tk::PClip::Audio; c.ref = -1; c.sample = "probe"; c.d = 96; c.gain = c.rate = 1; c.uid = tk::newUid(); p.clips.push_back(c); probed = !partsMaker(p, c.uid, parts).empty(); }
    }
    return probed > 0;
}
bool canMatch() { tk::PSong a; a.bpm = 128; a.root = 9; a.minor = true; return tk::mix::match(a, a).score > 0; }
namespace {
struct Split : juce::ThreadWithProgressWindow {
    Session& s; tk::SamplePtr x; std::string id; int64_t uid; tk::st::Parts parts; bool finished = false;
    Split(Session& session, tk::SamplePtr sample, std::string sid, int64_t u) : ThreadWithProgressWindow("In Teile zerlegen: "_u + str(sample->name), true, true, 60000, "Abbrechen"), s(session), x(std::move(sample)), id(std::move(sid)), uid(u) {}
    void run() override { setStatusMessage("Drums, Bass, Stimme und Rest werden getrennt.\n\n"_u + juce::String::fromUTF8(kTakeApartHint).replace(". ", ".\n")); parts = separator(*x, [this](double p) { setProgress(p); return !threadShouldExit(); }); }
    void threadComplete(bool cancelled) override {
        finished = true; if (cancelled || !parts.drums) return; const bool fresh = s.p().sample(id) != x; if (fresh && uid) return; bool done = false;
        s.edit("In Teile zerlegen", Playlist | Mixer | Samples, [&](tk::Project& p) {
            auto c = uid; const tk::Project keep = p; if (fresh) id = tk::ops::addSample(p, x);
            if (!c) { tk::PClip k {}; k.type = tk::PClip::Audio; k.ref = -1; k.sample = id; k.gain = k.rate = 1; k.uid = c = tk::newUid(); k.d = std::max(1.0, std::round(x->seconds() * p.tempo / 60 * tk::kPPQ)); k.t = s.ui.song ? std::floor(s.tick() / p.barTicks()) * p.barTicks() : 0; k.track = tk::ops::freeTrack(p, k.t, k.d); tk::ops::growTracks(p, k.track + 1); p.clips.push_back(k); intoProject(p, c); }
            if (!clipOf(p, c)) return; done = !partsMaker(p, c, parts).empty(); if (!done) p = keep;
        });
        if (done) { s.setSong(true); s.openView("playlist"); s.toast("Zerlegt in Drums, Bass, Stimme und Rest"); } else s.toast("Das Zerlegen hat nicht geklappt");
    }
};
std::shared_ptr<int>& session() { static std::shared_ptr<int> t = std::make_shared<int>(0); return t; }   // a question that is still open when the views go must not act
std::unique_ptr<Split>& split() { static std::unique_ptr<Split> j; return j; }
void launch(Session& s, tk::SamplePtr x, const std::string& id, int64_t uid) {
    if (takingApart()) return s.toast("Es wird schon ein Song zerlegt"_u);
    split() = std::make_unique<Split>(s, x, id, uid); split()->launchThread(juce::Thread::Priority::low);
}
void startSplit(Session& s, tk::SamplePtr x, const std::string& id, int64_t uid) {
    if (!x) return; if (x->seconds() <= kTakeApartLong) return launch(s, x, id, uid);
    const auto mb = juce::roundToInt(4.0 * x->frames() * (x->ch[1].empty() ? 1 : 2) * sizeof(float) / 1e6);
    sure("Langen Song zerlegen?"_u, "„"_u + str(x->name) + "“ ist "_u + juce::String(juce::roundToInt(x->seconds() / 60)) + " Minuten lang. Die vier Teile belegen etwa "_u + juce::String(mb) + " MB Arbeitsspeicher und machen die Projektdatei entsprechend groß.\n\n"_u + juce::String::fromUTF8(kTakeApartHint), "Trotzdem zerlegen", [&s, x, id, uid, alive = std::weak_ptr<int>(session())] { if (!alive.expired()) launch(s, x, id, uid); });
}
}
void takeApart(Session& s, int64_t uid) { if (const auto* c = s.clip(uid); c && c->type == tk::PClip::Audio) startSplit(s, s.p().sample(c->sample), c->sample, uid); }
void takeApartSample(Session& s, tk::SamplePtr x) { if (x) startSplit(s, x, x->id, 0); }
bool takingApart() { return split() && !split()->finished; }
void stopJobs() { session() = std::make_shared<int>(0); split().reset(); waiting().clear(); }
}
