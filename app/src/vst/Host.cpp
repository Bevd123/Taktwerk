#include "Host.h"
#include <cmath>

namespace ui::vst {
namespace {
constexpr int kBlock = tk::kMaxBlock;

/** the leading number of a value text and what follows it */
bool number(const juce::String& text, double& v, juce::String& unit, double& step) {
    auto t = text.trim().replaceCharacter(',', '.'); int i = 0; if (i < t.length() && (t[i] == '-' || t[i] == '+')) i++;
    int digits = 0, decimals = 0; bool dot = false; for (; i < t.length(); i++) { const auto c = t[i]; if (c >= '0' && c <= '9') { digits++; if (dot) decimals++; } else if (c == '.' && !dot) dot = true; else break; }
    if (!digits) return false;
    v = t.substring(0, i).getDoubleValue(); unit = t.substring(i).trim(); step = std::pow(10.0, -decimals); return true;
}
/** finds min, max, curve and unit from the plug-in's own value texts; false if they are no such simple scale */
bool fit(juce::AudioProcessorParameter& p, tk::ParamDef& d) {
    double v[5], tol = 0; juce::String unit, u; double st = 0;
    for (int i = 0; i < 5; i++) { if (!number(p.getText((float)i / 4, 64), v[i], u, st)) return false; if (i == 0) unit = u; else if (u != unit) return false; tol = std::max(tol, st); if (i && v[i] <= v[i - 1]) return false; }
    const double range = v[4] - v[0]; tol = std::max(tol * .75, range * .002);
    auto matches = [&](auto f) { for (int i = 1; i < 4; i++) if (std::abs(f(i / 4.0) - v[i]) > tol) return false; return true; };
    if (matches([&](double t) { return v[0] + t * range; })) d.curve = tk::ParamDef::Lin;
    else if (v[0] > 0 && matches([&](double t) { return v[0] * std::pow(v[4] / v[0], t); })) d.curve = tk::ParamDef::Exp;
    else if (matches([&](double t) { return v[0] + t * t * t * range; })) d.curve = tk::ParamDef::Pow;
    else return false;
    d.unit = unit.isNotEmpty() ? unit.toStdString() : p.getLabel().toStdString(); const float k = d.unit == "%" ? .01f : 1.f;   // "%" means a fraction, as for the built-in modules
    d.min = (float)v[0] * k; d.max = (float)v[4] * k; return true;
}
}

/** the parameter a plug-in with programs offers for choosing one: the preset menu does that */
static bool isPrograms(juce::AudioPluginInstance& x, juce::AudioProcessorParameter& p) {
    const int n = x.getNumPrograms(); if (n < 2 || p.getNumSteps() != n) return false;
    for (int i = 0; i < n; i++) if (p.getText((float)i / (float)(n - 1), 128) != x.getProgramName(i)) return false;
    return true;
}
tk::ParamDef describe(juce::AudioProcessorParameter& p) {
    tk::ParamDef d; d.name = p.getName(64).trim().toStdString(); if (auto* h = dynamic_cast<juce::HostedAudioProcessorParameter*>(&p)) d.id = h->getParameterID().toStdString();
    if (d.name.empty()) d.name = "Parameter " + d.id;
    const int steps = p.isDiscrete() || p.isBoolean() ? p.getNumSteps() : 0;
    if (steps >= 2 && steps <= 64) {
        std::vector<std::string> texts; std::vector<double> num; bool numeric = true; juce::String unit, u; double st = 0, x = 0;
        for (int i = 0; i < steps; i++) { const auto t = p.getText((float)i / (float)(steps - 1), 64); texts.push_back(t.toStdString()); if (numeric && number(t, x, u, st) && (i == 0 || u == unit)) { num.push_back(x); unit = u; } else numeric = false; }
        bool even = numeric && steps > 2; for (int i = 1; even && i < steps; i++) even = num[(size_t)i] > num[(size_t)i - 1] && std::abs(num[(size_t)i] - num[0] - i * (num[1] - num[0])) < 1e-6;
        if (even) { const float k = unit == "%" ? .01f : 1.f; d.min = (float)num[0] * k; d.max = (float)num.back() * k; d.step = (float)(num[1] - num[0]) * k; d.unit = unit.toStdString(); }
        else { if (texts == std::vector<std::string> { "Off", "On" }) texts = { "Aus", "An" }; d.options = texts; d.min = 0; d.max = (float)(steps - 1); d.step = 1; }
    } else if (!fit(p, d)) { d.min = 0; d.max = 1; d.unit = "%"; d.curve = tk::ParamDef::Lin; }
    d.def = d.denorm(p.getDefaultValue());
    return d;
}

void onMessageThread(const std::function<void()>& f) {
    auto* mm = juce::MessageManager::getInstanceWithoutCreating();
    if (!mm || mm->isThisTheMessageThread() || mm->currentThreadHasLockedMessageManager()) return f();
    struct Call { std::function<void()> f; juce::WaitableEvent done; std::atomic<int> state { 0 }; };
    auto c = std::make_shared<Call>(); c->f = f;
    juce::MessageManager::callAsync([c] { int idle = 0; if (c->state.compare_exchange_strong(idle, 1)) { c->f(); c->done.signal(); } });
    if (c->done.wait(20000)) return;
    int idle = 0; if (c->state.compare_exchange_strong(idle, 2)) return;    // the message thread is stuck: give up, it must not run later
    c->done.wait(-1);
}

// ---------------------------------------------------------------- one loaded plug-in
Plug::Plug(std::unique_ptr<juce::AudioPluginInstance> x, const Info& i) : info(i), inst(std::move(x)) { guard::makeTag(tag, info.type, info.name); inst->setPlayHead(this); }
Plug::~Plug() { inst->removeListener(this); inst->setPlayHead(nullptr); guard::Running r(tag); inst->releaseResources(); inst = nullptr; }
void Plug::bind(const tk::ModuleDef& d, std::shared_ptr<tk::ExternalHost> h) {
    inst->removeListener(this); def = &d; host = std::move(h);
    std::map<juce::String, juce::AudioProcessorParameter*> byId; for (auto* p : inst->getParameters()) if (auto* q = dynamic_cast<juce::HostedAudioProcessorParameter*>(p)) byId[q->getParameterID()] = p;
    params.assign(d.params.size(), nullptr); toDef.assign((size_t)inst->getParameters().size(), -1);
    for (size_t i = 0; i < d.params.size(); i++) { if (auto f = byId.find(juce::String(d.params[i].id)); f != byId.end()) { params[i] = f->second; toDef[(size_t)f->second->getParameterIndex()] = (int)i; } }
    inst->addListener(this);
}
void Plug::audioProcessorParameterChanged(juce::AudioProcessor*, int i, float n) { if (host && i >= 0 && i < (int)toDef.size() && toDef[(size_t)i] >= 0) host->parameterChanged(toDef[(size_t)i], def->params[(size_t)toDef[(size_t)i]].denorm(n)); }
void Plug::audioProcessorParameterChangeGestureBegin(juce::AudioProcessor*, int i) { if (host && i >= 0 && i < (int)toDef.size() && toDef[(size_t)i] >= 0) host->gestureBegin(toDef[(size_t)i]); }
void Plug::audioProcessorParameterChangeGestureEnd(juce::AudioProcessor*, int i) { if (host && i >= 0 && i < (int)toDef.size() && toDef[(size_t)i] >= 0) host->gestureEnd(toDef[(size_t)i]); }
void Plug::audioProcessorChanged(juce::AudioProcessor*, const ChangeDetails& c) {
    latency = inst->getLatencySamples();
    if (host && (c.nonParameterStateChanged || (c.programChanged && !c.latencyChanged))) host->stateChanged();
}
std::string Plug::capture() {
    std::string out;
    onMessageThread([&] {
        guard::Running r(tag); juce::MemoryBlock b; inst->getStateInformation(b);
        auto* o = new juce::DynamicObject; o->setProperty("name", info.name); o->setProperty("maker", info.maker); o->setProperty("file", info.file); o->setProperty("version", info.version);
        o->setProperty("state", b.toBase64Encoding());
        out = juce::JSON::toString(juce::var(o), true).toStdString();
    });
    return out;
}
void Plug::restore(std::string_view json) {
    const auto v = juce::JSON::parse(juce::String::fromUTF8(json.data(), (int)json.size())); const auto state = v.getProperty("state", {}).toString().toStdString();
    if (state.empty()) return;
    onMessageThread([&] {
        juce::MemoryBlock b; if (!b.fromBase64Encoding(juce::String(state)) || b.getSize() == 0) return;
        guard::Loading l(info.type, info.name); inst->setStateInformation(b.getData(), (int)b.getSize());
    });
}

// ---------------------------------------------------------------- the engine modules
namespace {
struct Base : Module {
    std::shared_ptr<Plug> pl; std::shared_ptr<const tk::ModuleDef> keep; juce::AudioBuffer<float> buffer; juce::MidiBuffer midi; int channels = 2; double rate = 44100; bool offline = false;
    Base(std::shared_ptr<Plug> x, std::shared_ptr<const tk::ModuleDef> d, const tk::ExternalSetup& s) : pl(std::move(x)), keep(std::move(d)), offline(s.offline) { pl->bind(*keep, s.host); }
    ~Base() override {
        // the last owner must be the message thread
        if (auto* mm = juce::MessageManager::getInstanceWithoutCreating(); mm && !mm->isThisTheMessageThread() && !mm->currentThreadHasLockedMessageManager()) juce::MessageManager::callAsync([x = std::move(pl)] {});
    }
    std::shared_ptr<Plug> plug() const override { return pl; }
    std::string captureData() override { return pl->capture(); }
    void restoreData(std::string_view json) override { pl->restore(json); }
    float paramValue(int i) const override { if (auto* q = pl->parameter(i)) return keep->params[(size_t)i].denorm(q->getValue()); return std::numeric_limits<float>::quiet_NaN(); }
    void position(const tk::ExternalPosition& x) override {
        juce::AudioPlayHead::PositionInfo i; i.setIsPlaying(x.playing); i.setBpm(x.bpm); i.setPpqPosition(x.tick / tk::kPPQ); i.setTimeInSamples(x.frame); i.setTimeInSeconds((double)x.frame / rate);
        i.setTimeSignature(juce::AudioPlayHead::TimeSignature { x.sigN, x.sigD }); const double bar = x.sigN * 4.0 / x.sigD; i.setPpqPositionOfLastBarStart(std::floor(x.tick / tk::kPPQ / bar) * bar);
        pl->position = i;
    }
    void ready(double sr) {
        rate = sr;
        onMessageThread([&] {
            auto& i = pl->instance(); guard::Loading l(pl->info.type, pl->info.name);
            i.setNonRealtime(offline); i.setRateAndBufferSizeDetails(sr, kBlock); i.prepareToPlay(sr, kBlock);
            channels = std::max({ 2, i.getTotalNumInputChannels(), i.getTotalNumOutputChannels() });
        });
        buffer.setSize(channels, kBlock); buffer.clear(); midi.ensureSize(8192); midi.clear(); pl->latency = pl->instance().getLatencySamples();
    }
    void run(int n) {
        juce::AudioBuffer<float> view(buffer.getArrayOfWritePointers(), channels, n); guard::Running r(pl->tag);
        pl->instance().processBlock(view, midi); midi.clear();
    }
    void set(int i, float x) { if (auto* q = pl->parameter(i)) q->setValue(keep->params[(size_t)i].norm(x)); }
};

struct Instrument final : tk::Instrument, Base {
    struct Held { int64_t id = -1; int key = 0; } held[128]; int voices = 0, quiet = 0, flush = 0; bool sounding = false;
    Instrument(std::shared_ptr<Plug> x, std::shared_ptr<const tk::ModuleDef> d, const tk::ExternalSetup& s) : tk::Instrument(*d), Base(std::move(x), d, s) {}
    void prepare(double sr) override { ready(sr); for (auto& h : held) h = {}; voices = quiet = flush = 0; sounding = false; }
    void setData(std::string_view json, const tk::SampleBank&) override { pl->restore(json); }
    void setParam(int i, float x, bool) override { v[(size_t)i] = x; set(i, x); flush = 4; }
    void noteOn(const tk::Note& n) override {
        const int key = juce::jlimit(0, 127, (int)std::lround(n.key + n.fine / 100));
        for (auto& h : held) if (h.id < 0) { h = { n.id, key }; voices++; midi.addEvent(juce::MidiMessage::noteOn(1, key, juce::jlimit(1.f / 127, 1.f, n.vel)), 0); sounding = true; quiet = 0; return; }
    }
    void release(Held& h) { midi.addEvent(juce::MidiMessage::noteOff(1, h.key), 0); h.id = -1; voices--; }
    void noteOff(int64_t id) override { for (auto& h : held) if (h.id >= 0 && h.id == id) return release(h); }
    void kill(int64_t id) override {
        if (id >= 0) return noteOff(id);
        for (auto& h : held) if (h.id >= 0) release(h);
        midi.addEvent(juce::MidiMessage::allNotesOff(1), 0); midi.addEvent(juce::MidiMessage::allSoundOff(1), 0);
    }
    bool active() const override { return sounding || voices > 0 || flush > 0 || pl->watchers > 0 || !midi.isEmpty(); }
    void render(float* l, float* r, int n) override {
        buffer.clear(0, n); run(n); if (flush > 0) flush--;
        const int outs = pl->instance().getMainBusNumOutputChannels(); if (outs <= 0) return;
        const float* a = buffer.getReadPointer(0); const float* b = buffer.getReadPointer(outs > 1 ? 1 : 0);
        juce::FloatVectorOperations::add(l, a, n); juce::FloatVectorOperations::add(r, b, n);
        // sleeps once nothing is held and it has been silent for half a second
        if (voices == 0 && std::max(buffer.getMagnitude(0, 0, n), buffer.getMagnitude(outs > 1 ? 1 : 0, 0, n)) < 1e-5f) { if ((quiet += n) > (int)(rate / 2)) sounding = false; }
        else { quiet = 0; sounding = true; }
    }
};

struct Effect final : tk::Effect, Base {
    int side = -1, sides = 0, ins = 2, outs = 2; double tailSeconds = .5;
    Effect(std::shared_ptr<Plug> x, std::shared_ptr<const tk::ModuleDef> d, const tk::ExternalSetup& s) : tk::Effect(*d), Base(std::move(x), d, s) {}
    void prepare(double sr) override {
        ready(sr); auto& i = pl->instance(); ins = i.getMainBusNumInputChannels(); outs = i.getMainBusNumOutputChannels();
        side = -1; sides = 0; if (auto* b = i.getBus(true, 1); b && b->isEnabled()) { side = i.getChannelIndexInProcessBlockBuffer(true, 1, 0); sides = b->getNumberOfChannels(); }
        tailSeconds = juce::jlimit(0.0, 30.0, i.getTailLengthSeconds());
    }
    void setData(std::string_view json, const tk::SampleBank&) override { pl->restore(json); }
    void setParam(int i, float x, bool) override { v[(size_t)i] = x; set(i, x); }
    void setOffline(bool b) override { offline = b; pl->instance().setNonRealtime(b); }
    int latency() const override { return pl->latency; }
    double tail() const override { return std::max(tailSeconds, .05); }
    void process(float* l, float* r, int n, const float* sl, const float* sr) override {
        buffer.clear(0, n);
        if (ins == 1) { auto* m = buffer.getWritePointer(0); for (int i = 0; i < n; i++) m[i] = .5f * (l[i] + r[i]); }
        else if (ins > 1) { buffer.copyFrom(0, 0, l, n); buffer.copyFrom(1, 0, r, n); }
        if (side >= 0 && sl) for (int c = 0; c < sides && side + c < channels; c++) buffer.copyFrom(side + c, 0, c && sr ? sr : sl, n);
        run(n); if (outs <= 0) return;
        juce::FloatVectorOperations::copy(l, buffer.getReadPointer(0), n); juce::FloatVectorOperations::copy(r, buffer.getReadPointer(outs > 1 ? 1 : 0), n);
    }
};
}

// ---------------------------------------------------------------- the provider
std::shared_ptr<Plug> Provider::make(const std::string& type) {
    const auto info = Catalog::get().find(type); if (!info) return {};
    std::shared_ptr<Plug> out;
    onMessageThread([&] {
        guard::Loading l(type, info->name); juce::VST3PluginFormat format;
        auto x = format.createInstanceFromDescription(info->desc, 44100, kBlock);
        if (!x) return;
        x->disableNonMainBuses();
        // stereo wherever the plug-in accepts it; a second input bus is the sidechain
        auto layout = x->getBusesLayout();
        if (!info->instrument && !layout.inputBuses.isEmpty()) layout.inputBuses.getReference(0) = juce::AudioChannelSet::stereo();
        if (!layout.outputBuses.isEmpty()) layout.outputBuses.getReference(0) = juce::AudioChannelSet::stereo();
        x->setBusesLayout(layout);
        if (!info->instrument && x->getBusCount(true) > 1) { auto with = x->getBusesLayout(); with.inputBuses.getReference(1) = juce::AudioChannelSet::stereo(); if (!x->setBusesLayout(with)) { with.inputBuses.getReference(1) = juce::AudioChannelSet::mono(); x->setBusesLayout(with); } }
        out = std::make_shared<Plug>(std::move(x), *info); created++;
    });
    return out;
}
std::shared_ptr<Plug> Provider::take(const std::string& type) {
    if (auto i = spares.find(type); i != spares.end()) { auto p = std::move(i->second); spares.erase(i); return p; }
    return make(type);
}
std::shared_ptr<const tk::ModuleDef> Provider::def(std::string_view t, std::string_view) {
    const std::string type(t); std::shared_ptr<const tk::ModuleDef> out;
    onMessageThread([&] {
        const auto info = Catalog::get().find(type); if (!info) return;
        if (guard::isSuspect(type)) { if (told.insert(type).second) asked.push_back({ type, info->name }); return; }
        if (auto i = defs.find(type); i != defs.end()) { out = i->second; return; }
        auto p = make(type); if (!p) return;
        auto d = std::make_shared<tk::ModuleDef>(); d->id = type; d->name = info->name.toStdString(); d->cat = info->category.toStdString();
        {
            guard::Loading l(type, info->name); auto& x = p->instance(); std::set<std::string> seen;
            for (auto* q : x.getParameters()) {
                if (q == x.getBypassParameter() || !q->isAutomatable() || isPrograms(x, *q)) continue;
                auto pd = describe(*q); if (pd.id.empty() || pd.id[0] == '~' || pd.id.find('/') != std::string::npos || !seen.insert(pd.id).second) continue;
                d->params.push_back(std::move(pd));
            }
            if (!info->instrument && x.getBusCount(true) > 1) d->params.push_back({ "sc", "Sidechain", "", 0, 256, 0, 1, tk::ParamDef::Lin, {} });
        }
        d->data = p->capture(); spares[type] = std::move(p); defs[type] = d; out = d;
    });
    return out;
}
std::unique_ptr<tk::Instrument> Provider::instrument(std::string_view type, std::string_view, const std::shared_ptr<const tk::ModuleDef>& d, const tk::ExternalSetup& s) {
    std::unique_ptr<tk::Instrument> out; onMessageThread([&] { if (guard::isSuspect(std::string(type))) return; if (auto p = take(std::string(type))) out = std::make_unique<Instrument>(std::move(p), d, s); }); return out;
}
std::unique_ptr<tk::Effect> Provider::effect(std::string_view type, std::string_view, const std::shared_ptr<const tk::ModuleDef>& d, const tk::ExternalSetup& s) {
    std::unique_ptr<tk::Effect> out; onMessageThread([&] { if (guard::isSuspect(std::string(type))) return; if (auto p = take(std::string(type))) out = std::make_unique<Effect>(std::move(p), d, s); }); return out;
}
std::vector<guard::Suspect> Provider::takeAsked() { return std::exchange(asked, {}); }
void Provider::forget(const std::string& type) { defs.erase(type); spares.erase(type); told.erase(type); }
void Provider::dropSpares() { spares.clear(); }
} // namespace ui::vst
