#include "Ui.h"

namespace ui::vst {
namespace {
std::map<Session*, std::weak_ptr<Service>> services;
std::shared_ptr<Provider> shared() {
    static std::weak_ptr<Provider> w; auto p = w.lock();
    static bool guarding = false; if (!std::exchange(guarding, true)) guard::start(dataDir());
    if (!p) { p = std::make_shared<Provider>(); w = p; }
    return p;
}
juce::var parsed(const std::string& d) { return juce::JSON::parse(str(d)); }
/** the channel or effect with this id */
template <class P> auto findModule(P& p, const std::string& id) {
    struct R { decltype(&p.channels[0]) c = nullptr; decltype(&p.inserts[0].fx[0]) f = nullptr; int insert = -1; } r;
    for (auto& c : p.channels) if (c.id == id) r.c = &c;
    for (int i = 0; i < (int)p.inserts.size(); i++) for (auto& f : p.inserts[(size_t)i].fx) if (f.id == id && !f.type.empty()) { r.f = &f; r.insert = i; }
    return r;
}
}

Service::Service(Session& x) : s(x), host(shared()) {
    tk::setExternalProvider(host); s.addListener(this); Catalog::get().addChangeListener(this);
    ask = [this](const guard::Suspect& q) {
        sure("Plug-in nicht geladen"_u, "„"_u + q.name + "“ hat Taktwerk beim letzten Mal zum Absturz gebracht. Das Projekt ist ohne dieses Plug-in geöffnet: es bleibt stumm, seine Einstellungen bleiben erhalten."_u,
             "Trotzdem laden", [w = std::weak_ptr<Service>(services[&s]), t = q.type] { if (auto p = w.lock()) p->allow(t); });
    };
    startTimerHz(30);
}
Service::~Service() {
    stopTimer(); gesture.reset(); settle.reset(); Catalog::get().removeChangeListener(this); s.removeListener(this);
    // with the last session gone, instances kept for later go while JUCE still runs
    if (std::all_of(services.begin(), services.end(), [](auto& e) { return e.second.expired(); })) { host->dropSpares(); tk::setExternalProvider(nullptr); }
}
std::shared_ptr<Service> Service::of(Session& s) {
    auto& w = services[&s]; auto p = w.lock();
    if (!p) { std::erase_if(services, [&](auto& e) { return e.first != &s && e.second.expired(); }); p = std::make_shared<Service>(s); services[&s] = p; }
    return p;
}
Service::Touched Service::last(const std::string& id) const { auto i = touched.find(id); return i == touched.end() ? Touched() : i->second; }

/** state and values of a running plug-in into p */
bool Service::pull(tk::Project& p, const std::string& id) { return s.engine() && s.engine()->captureExternal(p, id); }
/** the project may hold an older state than the running plug-in (its window changes things without telling): every remembered
 *  state that had the same data gets the current one, so that undoing the next step returns to what was really heard */
void Service::sync(const std::string& id) {
    tk::Project now = s.p(); if (!pull(now, id)) return;
    const auto a = findModule(s.p(), id); const auto b = findModule(std::as_const(now), id);
    const std::string before = a.c ? a.c->data : a.f ? a.f->data : std::string(), after = b.c ? b.c->data : b.f ? b.f->data : std::string();
    const std::vector<float> was = a.c ? a.c->params : a.f ? a.f->params : std::vector<float>(), is = b.c ? b.c->params : b.f ? b.f->params : std::vector<float>();
    if (before.empty() || (before == after && was == is)) return;
    s.amend(Channels | Mixer | Params, [&](tk::Project& q) {
        auto m = findModule(q, id); if (m.c && m.c->data == before && m.c->params == was) { m.c->data = after; m.c->params = is; } if (m.f && m.f->data == before && m.f->params == was) { m.f->data = after; m.f->params = is; }
    });
}
void Service::change(const std::string& id, const juce::String& label, const std::function<void()>& apply, int ms) {
    finish(); sync(id); settle = s.gesture(label); settling = id; settleAt = juce::Time::getMillisecondCounter() + (juce::uint32)ms; apply();
    if (ms <= 0) finish();
}
void Service::finish() {
    gesture.reset(); open = 0;
    if (settle) { if (!settle->done()) settle->add(Channels | Mixer | Params, [this](tk::Project& p) { pull(p, settling); }); settle.reset(); }
}
void Service::handle(const tk::ExternalEvent& e) {
    const auto name = [&] { const auto a = s.p().resolve(e.path); return a.kind == tk::ParamAddr::None ? juce::String("Plug-in-Regler") : str(tk::ops::displayName(s.p(), a)); };
    switch (e.kind) {
        case tk::ExternalEvent::ParamBegin: if (gesture && gesture->done()) gesture.reset(); open++; break;
        case tk::ExternalEvent::ParamChange: {
            if (e.path.empty()) return;
            const auto a = s.p().resolve(e.path); if (a.kind == tk::ParamAddr::None) return;
            touched[e.id] = { e.id, e.path, name() };
            if (settle) { if (!settle->done()) s.setValue(e.path, e.value, settle.get()); return; }
            // the step is opened by the first real change: an echo must neither leave one nor end a drag of the user
            if (std::abs(a.def.norm(e.value) - a.def.norm(s.value(e.path))) < 1e-6f) return;
            if (!gesture || gesture->done()) { gesture.reset(); gesture = s.gesture(name()); }
            s.setValue(e.path, e.value, gesture.get()); break;
        }
        case tk::ExternalEvent::ParamEnd:
            if (open > 0) open--;
            if (!open) gesture.reset();
            break;
        case tk::ExternalEvent::StateChanged:
            if (settle || gesture) return;                                  // part of that step
            s.edit("Plug-in-Zustand", Channels | Mixer | Params, [&](tk::Project& p) { pull(p, e.id); }); break;
        case tk::ExternalEvent::Failed: s.toast(str(e.message)); break;
        case tk::ExternalEvent::Latency: break;
    }
}
void Service::tick() {
    if (auto* eng = s.engine()) {
        for (auto& e : eng->pollExternal()) handle(e);
    }
    if (settle && juce::Time::getMillisecondCounter() >= settleAt) finish();
    for (auto& q : host->takeAsked()) if (ask) ask(q);
}
void Service::allow(const std::string& type) {
    guard::trust(type); host->forget(type);
    // the channels and effects of this type were left out: build them now
    s.amend(Channels | Mixer, tk::ops::relinkExternal);
    s.flush();
}
void Service::relink() {
    bool any = false; for (auto& c : s.p().channels) any = any || tk::moduleMissing(c); for (auto& m : s.p().inserts) for (auto& f : m.fx) any = any || tk::moduleMissing(f);
    if (any) s.amend(Channels | Mixer, tk::ops::relinkExternal);
}
void Service::changeListenerCallback(juce::ChangeBroadcaster*) { if (!Catalog::get().scanning()) relink(); }

// ---------------------------------------------------------------- names, menus, saving
const tk::ModuleDef* lookup(Session& s, const std::string& type) {
    if (!isExternal(type)) { if (auto* d = s.instrument(type)) return d; return s.effect(type); }
    static std::map<std::string, std::shared_ptr<const tk::ModuleDef>> kept;   // callers hold the plain pointer
    const auto p = Service::of(s); auto d = p->provider().def(type, {}); if (!d) return nullptr;
    auto& k = kept[type]; if (k != d) k = std::move(d); return k.get();
}
juce::String storedName(const std::string& d) { const auto n = parsed(d).getProperty("name", {}).toString(); return n.isNotEmpty() ? n : juce::String("Plug-in"); }
juce::String storedMaker(const std::string& d) { return parsed(d).getProperty("maker", {}).toString(); }
template <class M> static juce::String nameOf(const M& m) {
    const auto* d = tk::moduleDef(m);
    if (isExternal(m.type)) return tk::moduleMissing(m) ? storedName(m.data) + " (fehlt)" : d ? str(d->name) : storedName(m.data);
    return d ? str(d->name) : str(m.type);
}
juce::String moduleName(const tk::PChannel& c) { return nameOf(c); }
juce::String moduleName(const tk::PFx& f) { return nameOf(f); }
void addPluginMenu(juce::PopupMenu& m, bool instruments, const std::function<void(std::string)>& run) {
    std::map<juce::String, juce::PopupMenu> makers;
    for (auto& p : Catalog::get().plugins()) if (p.instrument == instruments) makers[p.maker.isEmpty() ? juce::String("Ohne Hersteller") : p.maker].addItem(p.name, [run, t = p.type] { run(t); });
    if (makers.empty()) return;
    juce::PopupMenu sub; for (auto& [name, x] : makers) sub.addSubMenu(name, x); m.addSubMenu("Plug-ins", sub);
}
void syncState(Session& s) {
    std::vector<std::string> ids;
    for (auto& c : s.p().channels) if (isExternal(c.type)) ids.push_back(c.id); for (auto& m : s.p().inserts) for (auto& f : m.fx) if (isExternal(f.type)) ids.push_back(f.id);
    if (ids.empty()) return;
    const auto service = Service::of(s); for (auto& id : ids) service->sync(id);
}

// ---------------------------------------------------------------- own presets
static juce::File presetXml() { return dataDir().getChildFile("presets.xml"); }
static std::unique_ptr<juce::XmlElement> readPresets() { auto x = juce::parseXML(presetXml()); if (!x || !x->hasTagName("presets")) { if (presetXml().existsAsFile()) presetXml().moveFileTo(presetXml().getSiblingFile("presets.xml.bak").getNonexistentSibling()); x = std::make_unique<juce::XmlElement>("presets"); } return x; }
std::vector<OwnPreset> ownPresets(const std::string& type) {
    std::vector<OwnPreset> out; const auto x = readPresets(); for (auto* e : x->getChildIterator()) if (e->getStringAttribute("type") == juce::String(type)) out.push_back({ e->getStringAttribute("name"), e->getStringAttribute("state") }); return out;
}
void removePreset(const std::string& type, const juce::String& name) {
    auto x = readPresets(); for (auto* e = x->getFirstChildElement(); e;) { auto* next = e->getNextElement(); if (e->getStringAttribute("type") == juce::String(type) && e->getStringAttribute("name") == name) x->removeChildElement(e, true); e = next; }
    writeText(presetXml(), x->toString());
}
bool savePreset(const std::string& type, const juce::String& name, const juce::String& state) {
    removePreset(type, name); auto x = readPresets(); auto* e = x->createNewChildElement("preset"); e->setAttribute("type", juce::String(type)); e->setAttribute("name", name); e->setAttribute("state", state); return writeText(presetXml(), x->toString());
}
} // namespace ui::vst
