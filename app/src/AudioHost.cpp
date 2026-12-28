#include "AudioHost.h"

namespace ui {
namespace {
AudioHost* current = nullptr;
double seconds() { return juce::Time::getMillisecondCounterHiRes() * .001; }
void raise(std::atomic<float>& a, float v) { if (v > a.load(std::memory_order_relaxed)) a.store(v, std::memory_order_relaxed); }

bool isAsio(const juce::String& type) { return type == "ASIO"; }
/** wrappers around the Windows mixer are no reason to prefer ASIO: they take the device away from every other program */
bool genericAsio(const juce::String& name) { for (auto* w : { "ASIO4ALL", "FlexASIO", "Generic", "Realtek", "JACK", "Voicemeeter" }) if (name.containsIgnoreCase(w)) return true; return false; }
/** stable and low without configuration: hardware ASIO, shared low latency, shared, whatever else the system has, DirectSound last */
int rank(const juce::String& type, const juce::String& device) {
    if (isAsio(type)) return genericAsio(device) ? 5 : 0;
    if (type == "Windows Audio (Low Latency Mode)") return 1;
    if (type == "Windows Audio") return 2;
    if (type == "DirectSound") return 4;
    if (type.contains("Exclusive")) return 6;
    return 3;
}
juce::String typeLabel(const juce::String& t) { return t == "Windows Audio" ? "Windows Audio (gemeinsam)" : t; }
int autoBuffer(const juce::String& type, juce::AudioIODevice& d, double rate) {
    const int def = d.getDefaultBufferSize(); if (isAsio(type) || type == "DirectSound" || type == "Windows Audio") return def;   // the driver knows best
    const int least = (int)(rate * (type.contains("Exclusive") ? .01 : .005)); int best = def;
    for (int b : d.getAvailableBufferSizes()) if (b >= least && b < best) best = b;
    return best;
}
}
InputSource* inputSource() { return current; }

void midiMenu(juce::PopupMenu& m, const std::string& path) {
    auto* h = current; if (!h) return;
    if (h->learning() == path) m.addItem("MIDI-Zuweisung abbrechen", [] { if (current) current->cancelLearn(); });
    else m.addItem("MIDI-Regler zuweisen", [path] { if (current) current->learn(path); });
    for (auto& x : h->mappings()) if (x.path == path) { m.addItem("MIDI-Zuweisung entfernen (CC " + juce::String(x.controller) + ")", [path] { if (current) current->unmap(path); }); break; }
}

void AudioHost::Queue::push(const Midi& m) { const auto w = fifo.write(1); if (w.blockSize1 > 0) item[w.startIndex1] = m; }   // full: dropped
bool AudioHost::Queue::pop(Midi& m) { const auto r = fifo.read(1); if (r.blockSize1 <= 0) return false; m = item[r.startIndex1]; return true; }

AudioHost::AudioHost(Session& x, juce::File settings, Types t) : s(x), file(std::move(settings)), types(std::move(t)) {
    if (file == juce::File()) { const char* env = std::getenv("TK_SETTINGS"); file = env ? juce::File(str(env)).getChildFile("audio.xml") : juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Taktwerk/audio.xml"); }
    if (types.empty()) { juce::AudioDeviceManager m; juce::OwnedArray<juce::AudioIODeviceType> own; m.createAudioDeviceTypes(own); while (!own.isEmpty()) types.emplace_back(own.removeAndReturn(0)); }
    for (auto& d : types) { d->scanForDevices(); d->addListener(this); }
    current = this;
    s.previewSample = [this](tk::SamplePtr p) { preview.store(nullptr); waitForCallback(); previewKeep = std::move(p); previewAt = 0; preview.store(previewKeep.get()); };
    s.stopPreview = [this] { preview.store(nullptr); waitForCallback(); previewKeep = nullptr; };
    load(file); midiWatch = juce::MidiDeviceListConnection::make([this] { scanMidi(); }); scanMidi();
    s.addListener(this); start(); publishChannels(); startTimer(30);
}
AudioHost::~AudioHost() {
    stopTimer(); s.removeListener(this); cancelPendingUpdate(); midiWatch.reset(); inputs.clear(); knob.reset(); allMidiOff();
    close(); for (auto& d : types) d->removeListener(this);
    s.setEngine(nullptr); s.previewSample = nullptr; s.stopPreview = nullptr; if (current == this) current = nullptr;
}

/* ---- devices ---- */
juce::AudioIODeviceType* AudioHost::type(const juce::String& n) const { for (auto& d : types) if (d->getTypeName() == n) return d.get(); return nullptr; }
juce::StringArray AudioHost::typeNames() const { juce::StringArray a; for (auto& d : types) if (!d->getDeviceNames(false).isEmpty() || d->getTypeName() == want.type) a.add(d->getTypeName()); return a; }
juce::StringArray AudioHost::deviceNames(const juce::String& t, bool in) const { auto* d = type(t); return d ? d->getDeviceNames(in) : juce::StringArray(); }
bool AudioHost::separateInputs(const juce::String& t) const { auto* d = type(t); return d && d->hasSeparateInputsAndOutputs(); }
bool AudioHost::present(const Setup& c) const { return deviceNames(c.type, false).contains(c.output); }

std::vector<AudioHost::Setup> AudioHost::candidates() const {
    std::vector<Setup> out;
    auto add = [&](const juce::String& t, const juce::String& device) {
        Setup c; c.type = t; c.output = device; const bool sep = separateInputs(t); const auto ins = deviceNames(t, true);
        c.input = !sep ? (isAsio(t) ? device : juce::String()) : ins.contains(want.input) ? want.input : juce::String();   // no microphone without being asked
        out.push_back(c);
    };
    if (want.type.isNotEmpty()) { out.push_back(want); auto* d = type(want.type); if (d && !isAsio(want.type)) { const auto n = d->getDeviceNames(false); if (!n.isEmpty()) add(want.type, n[juce::jlimit(0, n.size() - 1, d->getDefaultDeviceIndex(false))]); } }
    std::vector<std::pair<int, std::pair<juce::String, juce::String>>> all;
    for (auto& d : types) {
        const auto n = d->getDeviceNames(false); if (n.isEmpty()) continue; const int def = juce::jlimit(0, n.size() - 1, d->getDefaultDeviceIndex(false));
        if (isAsio(d->getTypeName())) for (auto& x : n) all.push_back({ rank(d->getTypeName(), x), { d->getTypeName(), x } });
        else all.push_back({ rank(d->getTypeName(), n[def]), { d->getTypeName(), n[def] } });
    }
    std::stable_sort(all.begin(), all.end(), [](auto& a, auto& b) { return a.first < b.first; });
    for (auto& [r, c] : all) if (r < 6) add(c.first, c.second);   // exclusive mode only when chosen
    return out;
}

juce::String AudioHost::open(const Setup& c) {
    auto* t = type(c.type); if (!t || !present(c)) return "„"_u + c.output + "“ ist nicht angeschlossen."_u;
    if (dev && used.type == c.type && (used.output == c.output || isAsio(c.type))) close();   // the same hardware cannot be open twice
    const bool sep = t->hasSeparateInputsAndOutputs(); const auto inputNames = t->getDeviceNames(true);
    Setup got = c; if (sep && !inputNames.contains(got.input)) got.input = {};
    if (!sep && got.input.isNotEmpty()) got.input = got.output;
    std::unique_ptr<juce::AudioIODevice> d; juce::String error; double r = 0; int buffer = 0;
    for (int attempt = 0; attempt < 2; attempt++) {
        d.reset(t->createDevice(got.output, sep ? got.input : got.output)); if (!d) return "„"_u + c.output + "“ lässt sich nicht öffnen."_u;
        const int nOut = d->getOutputChannelNames().size(), nIn = got.input.isEmpty() ? 0 : std::min(kMaxIn, d->getInputChannelNames().size());
        if (nOut <= 0) return "„"_u + c.output + "“ hat keinen Ausgang."_u;
        juce::BigInteger outs, ins; got.outPair = juce::jlimit(0, std::max(0, (nOut - 1) / 2), c.outPair); outs.setRange(got.outPair * 2, std::min(2, nOut - got.outPair * 2), true);
        for (int i = 0; i < nIn; i++) if (got.inputs >> i & 1) ins.setBit(i);
        const auto rs = d->getAvailableSampleRates(); r = rs.contains(c.rate) ? c.rate : rs.contains(48000.0) ? 48000.0 : rs.contains(44100.0) || rs.isEmpty() ? 44100.0 : rs[0];
        buffer = d->getAvailableBufferSizes().contains(c.buffer) ? c.buffer : autoBuffer(c.type, *d, r);
        error = d->open(ins, outs, r, buffer);
        if (error.isEmpty() || ins.isZero()) break;
        got.input = {};   // a busy or forbidden input must not cost the sound
    }
    if (error.isNotEmpty()) return "„"_u + c.output + "“ lässt sich nicht öffnen (vielleicht belegt ein anderes Programm das Gerät): "_u + error;
    auto previous = used; close();
    dev = std::move(d); used = got; used.rate = r; used.buffer = buffer; failed = false; warmup = 4; devXrunBase = std::max(0, dev->getXRunCount()); late = 0;
    dev->start(this);
    if (!dev->isPlaying()) { const auto why = dev->getLastError(); close(); return "„"_u + c.output + "“ startet nicht. "_u + why; }
    rate = dev->getCurrentSampleRate(); restarted = false; used.rate = rate; used.buffer = dev->getCurrentBufferSizeSamples();
    const auto m = roundTrips.find(roundTripKey()); measured = m == roundTrips.end() ? 0 : m->second; measureRes = Measure::Idle;
    lastAlive = -1; syncEngine(); attach(); tellInputs();
    return {};
}
void AudioHost::close() {
    if (dev) { dev->stop(); dev->close(); dev = nullptr; }
    used = {}; probePos = -1; if (measureRes == Measure::Running) measureRes = Measure::Failed;
}
void AudioHost::report(Status st, const juce::String& text) { state = st; note = text; sendChangeMessage(); }

void AudioHost::start(const Setup* skip) {
    if (inStart) return; const juce::ScopedValueSetter<bool> guard(inStart, true);
    juce::String first;
    for (auto& c : candidates()) {
        if (skip && c.type == skip->type && c.output == skip->output) continue;
        const auto error = open(c);
        if (error.isEmpty()) {
            if (want.type.isEmpty()) { want = used; want.rate = 0; want.buffer = 0; save(); }   // first start: from now on this is the device
            const bool chosen = used.type == want.type && used.output == want.output;
            if (chosen) { retryWait = 3; report(Status::Ok, {}); }
            else report(Status::Fallback, (first.isNotEmpty() ? first : "„"_u + want.output + "“ ist nicht verfügbar."_u) + " Ersatzweise spielt „"_u + used.output + "“ ("_u + typeLabel(used.type) + ")."_u);
            return;
        }
        if (first.isEmpty()) first = error;
    }
    close(); report(Status::Silent, "Kein Ton: "_u + (first.isNotEmpty() ? first : "Es wurde kein Audiogerät gefunden."_u));
}
void AudioHost::lose(const juce::String& why) {
    const auto gone = used; const bool was = s.playing(); const double at = s.tick();
    detach(); if (was) { s.stop(); s.seek(at); }          // stays where it was; no surprise on other loudspeakers
    close(); start(&gone);
    if (state == Status::Fallback) report(state, "„"_u + gone.output + "“ "_u + why + ". Ersatzweise spielt „"_u + used.output + "“."_u);
    else if (state == Status::Silent) report(state, "Kein Ton: „"_u + gone.output + "“ "_u + why + "."_u);
    else report(state, note);
    nextRetry = clockNow + retryWait;   // the message bar shows the note
}
juce::String AudioHost::apply(const Setup& c) {
    want = c; retryWait = 3; nextRetry = clockNow + retryWait;
    if (c.type.isEmpty()) { close(); start(); return state == Status::Ok ? juce::String() : note; }
    const auto error = open(c);
    if (error.isEmpty()) { want.input = used.input; want.outPair = used.outPair; save(); report(Status::Ok, {}); return {}; }
    save();
    if (dev) report(Status::Fallback, error + " Weiter spielt „"_u + used.output + "“."_u); else start();
    if (state == Status::Fallback && !note.startsWith(error)) report(state, error + " Ersatzweise spielt „"_u + used.output + "“."_u);
    return error;
}
void AudioHost::listChanged() {
    for (auto& d : types) d->scanForDevices();
    if (dev && !present(used)) return lose("wurde getrennt");
    if (dev && used.input.isNotEmpty() && separateInputs(used.type) && !deviceNames(used.type, true).contains(used.input)) { const Setup c = used; open(c); s.toast("Eingang „"_u + c.input + "“ wurde getrennt."_u); }
    if (dev && state == Status::Ok && want.input.isNotEmpty() && used.input != want.input && separateInputs(used.type) && deviceNames(used.type, true).contains(want.input)) open(want);   // the microphone is back
    retryWait = 3; nextRetry = 0; sendChangeMessage();
}
void AudioHost::audioDeviceListChanged() { listChanged(); }

juce::Array<double> AudioHost::rates() const { return dev ? dev->getAvailableSampleRates() : juce::Array<double>(); }
juce::Array<int> AudioHost::bufferSizes() const { return dev ? dev->getAvailableBufferSizes() : juce::Array<int>(); }
juce::StringArray AudioHost::outputChannels() const { return dev ? dev->getOutputChannelNames() : juce::StringArray(); }
juce::StringArray AudioHost::inputChannels() const { return dev && used.input.isNotEmpty() ? dev->getInputChannelNames() : juce::StringArray(); }
bool AudioHost::hasControlPanel() const { return dev && dev->hasControlPanel(); }
void AudioHost::showControlPanel() { if (dev && dev->showControlPanel()) { const auto c = want; close(); apply(c); } }
void AudioHost::setWorkers(int w) { if (w == threads) return; threads = w; save(); if (dev) { detach(); syncEngine(); attach(); } sendChangeMessage(); }

/* ---- engine ---- */
void AudioHost::waitForCallback() const {
    const uint32_t e = epoch.load(); if (!(e & 1)) return;
    for (const double until = seconds() + 2; epoch.load() == e && seconds() < until;) juce::Thread::yield();
}
void AudioHost::detach() { live = nullptr; waitForCallback(); }
void AudioHost::attach() { live = s.engine(); }
void AudioHost::syncEngine() {
    const double r = rate.load(); if (r <= 0) return;
    if (s.engine() && builtRate == r && builtThreads == threads && s.engine()->sampleRate() == r) return;
    detach();
    const bool was = s.playing(); const double at = s.tick();
    bend = 0; bendChannel.clear();
    try { s.setEngine(std::make_unique<tk::Engine>(r, threads)); publishChannels(); }
    catch (const std::exception& e) { s.setEngine(nullptr); report(Status::Silent, "Kein Ton: "_u + str(e.what())); return; }
    builtRate = r; builtThreads = threads;
    s.seek(at); if (was) s.play();
}
void AudioHost::tellInputs() { quiet = true; waitForCallback(); for (auto& l : listeners) if (auto* x = l.load()) x->inputChanged(); quiet = false; }

/* ---- timer ---- */
void AudioHost::timerCallback() { poll(seconds()); }
void AudioHost::poll(double now) {
    clockNow = now;
    if (dev) {
        const uint32_t b = blocks.load();
        if (failed.exchange(false)) { const auto e = dev->getLastError(); lose("meldet einen Fehler" + (e.isEmpty() ? juce::String() : " (" + e + ")")); }
        else if (lastAlive < 0 || b != lastBlocks) { lastAlive = now; lastBlocks = b; }
        else if (now - lastAlive > stallSeconds) lose("reagiert nicht mehr");
    }
    if (dev) {   // the driver may change the rate by itself, with or without a restart
        const double r = dev->getCurrentSampleRate(); const bool again = restarted.exchange(false);
        if (r > 0 && (again || r != rate.load())) { rate = r; used.rate = r; used.buffer = dev->getCurrentBufferSizeSamples(); detach(); syncEngine(); attach(); tellInputs(); sendChangeMessage(); }
    }
    if (state != Status::Ok && now >= nextRetry) {
        nextRetry = now + retryWait; retryWait = std::min(30.0, retryWait * 1.6);
        for (auto& d : types) if (!dev || d->getTypeName() != used.type) d->scanForDevices();
        if (present(want)) {
            if (open(want).isEmpty()) { retryWait = 3; report(Status::Ok, {}); s.toast("„"_u + used.output + "“ ist wieder da."_u); }
            else if (!dev) start();
        } else if (!dev) start();
    }
    if (!dev && s.playing()) { const double at = s.tick(); s.stop(); s.seek(at); s.toast(note); }
    if (now >= nextMidiScan) { nextMidiScan = now + 2; scanMidi(); }
    if (knob) { if (knobAt < 0) knobAt = now; else if (now - knobAt > .6) knob.reset(); }
    if (measureRes == Measure::Running && probePos.load() == -2) finishMeasure();
}

/* ---- audio thread ---- */
void AudioHost::audioDeviceAboutToStart(juce::AudioIODevice* d) { rate = d->getCurrentSampleRate(); lastStart = 0; monNow = 0; warmup = 4; Midi m; while (toAudio.pop(m)) {} releaseAll = true; restarted = true; }
void AudioHost::audioDeviceStopped() {}
void AudioHost::audioDeviceError(const juce::String&) { failed = true; }

void AudioHost::audioDeviceIOCallbackWithContext(const float* const* in, int ins, float* const* out, int outs, int n, const juce::AudioIODeviceCallbackContext&) {
    const juce::ScopedNoDenormals noDenormals;
    epoch.fetch_add(1);
    const double t0 = seconds(), sr = rate.load(), dur = sr > 0 ? n / sr : 0;
    for (int c = 0; c < outs; c++) if (out[c]) juce::FloatVectorOperations::clear(out[c], n);
    tk::Engine* e = live.load(); if (e && e->sampleRate() != sr) e = nullptr;
    if (e != keyEngine) { keyEngine = e; keyPedal = false; for (auto& k : keys) k = {}; }           // a new engine holds no notes
    if (e && releaseAll.exchange(false)) releaseKeys(*e, 0);
    if (!quiet.load()) {   // MIDI first: listeners expect it before the audio of this block
        const int64_t now = frames.load(); Midi m;
        while (toAudio.pop(m)) {
            const auto at = now + (int64_t)std::llround(juce::jlimit(-1.0, 0.0, m.time - t0) * sr); const juce::MidiMessage msg(m.d, m.size, m.time); for (auto& l : listeners) if (auto* x = l.load()) x->midiIn(msg, at);
            // what arrived during the last block sounds at the same place in this one: an even delay, no jitter
            if (e) playMidi(*e, m, juce::jlimit(0, std::max(0, n - 1), n + (int)std::llround(juce::jlimit(-1.0, 0.0, m.time - t0) * sr)));
        }
    }
    for (int at = 0; at < n; at += kChunk) render(in, ins, out, outs, at, std::min(kChunk, n - at));
    const double spent = seconds() - t0;
    if (dur > 0) {
        const float u = (float)(spent / dur), was = cpu.load(std::memory_order_relaxed); cpu.store(was + .1f * (u - was), std::memory_order_relaxed);
        if (warmup > 0) warmup--; else if (u > 1 || (lastStart > 0 && t0 - lastStart > std::max(3 * dur, dur + .03))) late.fetch_add(1, std::memory_order_relaxed);
    }
    lastStart = t0; blocks.fetch_add(1); epoch.fetch_add(1);
}
void AudioHost::render(const float* const* in, int ins, float* const* out, int outs, int offset, int n) {
    const int64_t frame = frames.load();
    const float* ch[kMaxIn]; const int nIn = std::min(ins, kMaxIn);
    for (int c = 0; c < nIn; c++) { ch[c] = in[c] ? in[c] + offset : silence; const auto r = juce::FloatVectorOperations::findMinAndMax(ch[c], n); raise(inPeak[c], std::max(-r.getStart(), r.getEnd())); }
    tk::Engine* e = live.load(); if (e && e->sampleRate() != rate.load()) e = nullptr;   // until it is rebuilt: silence, never the wrong speed
    clockSeq.fetch_add(1); clockFrame.store(frame); clockTick.store(e ? e->tick() : 0); clockPlaying.store(e && e->playing()); clockSeq.fetch_add(1);
    if (!quiet.load()) for (auto& l : listeners) if (auto* x = l.load()) x->audioIn(ch, nIn, n, frame);
    if (e && !quiet.load()) for (auto& l : listeners) if (auto* x = l.load()) if (const int64_t in = x->playIn(frame); in >= 0) e->livePlayIn(in);
    if (e) e->process(mixL, mixR, n); else { juce::FloatVectorOperations::clear(mixL, n); juce::FloatVectorOperations::clear(mixR, n); }
    if (!quiet.load()) for (auto& l : listeners) if (auto* x = l.load()) x->audioOut(mixL, mixR, n, frame);
    if (const tk::Sample* p = preview.load()) {
        const double step = p->sampleRate / rate.load(); const float *l = p->left(), *r = p->right(); const int len = p->frames();
        for (int i = 0; i < n && previewAt < len - 1; i++, previewAt += step) { const int k = (int)previewAt; const float f = (float)(previewAt - k); mixL[i] += .7f * (l[k] * (1 - f) + l[k + 1] * f); mixR[i] += .7f * (r[k] * (1 - f) + r[k + 1] * f); }
    }
    const float monTarget = monOn.load() ? monGain.load() : 0.f;
    if (nIn > 0 && (monNow > 0 || monTarget > 0)) {
        const float *a = ch[0], *b = ch[nIn > 1 ? 1 : 0]; const float step = (float)(1.0 / std::max(1.0, .02 * rate.load()));
        for (int i = 0; i < n; i++) { monNow += juce::jlimit(-step, step, monTarget - monNow); mixL[i] += monNow * a[i]; mixR[i] += monNow * b[i]; }
    }
    int left = toneLeft.load();
    if (left > 0) {   // first half left, second half right
        const double w = 440 * juce::MathConstants<double>::twoPi / rate.load(); const int half = toneTotal / 2, fade = std::max(1, half / 40);
        for (int i = 0; i < n && left > 0; i++, left--) { const int pos = toneTotal - left, q = pos < half ? pos : pos - half; const float g = .125f * std::min(1.f, std::min(q, half - q) / (float)fade); (pos < half ? mixL : mixR)[i] += g * (float)std::sin(tonePhase); tonePhase += w; }
        toneLeft.store(left);
    }
    int p = probePos.load();
    if (p >= 0) {   // latency test: only the test signal is heard
        const int len = (int)probe.size();
        for (int i = 0; i < n; i++, p++) { const float v = p < len ? probe[(size_t)p] : 0.f; mixL[i] = mixR[i] = v; if (p < len) for (int c = 0; c < 2; c++) heard[c][(size_t)p] = nIn > 0 ? ch[std::min(c, nIn - 1)][i] : 0.f; }
        probePos.store(p >= len ? -2 : p);
    }
    float pl = 0, pr = 0; for (int i = 0; i < n; i++) { pl = std::max(pl, std::abs(mixL[i])); pr = std::max(pr, std::abs(mixR[i])); } raise(outPeak[0], pl); raise(outPeak[1], pr);
    if (outs == 1 && out[0]) for (int i = 0; i < n; i++) out[0][offset + i] = .5f * (mixL[i] + mixR[i]);
    else if (outs >= 2) { if (out[0]) juce::FloatVectorOperations::copy(out[0] + offset, mixL, n); if (out[1]) juce::FloatVectorOperations::copy(out[1] + offset, mixR, n); }
    frames.store(frame + n);
}

/* ---- meters, monitoring, listeners ---- */
int AudioHost::dropouts() const { const int d = dev ? std::max(0, dev->getXRunCount() - devXrunBase) : 0; return std::max(d, late.load()); }
void AudioHost::resetDropouts() { late = 0; devXrunBase = dev ? std::max(0, dev->getXRunCount()) : 0; }
std::array<float, 2> AudioHost::takeOutputPeak() { return { outPeak[0].exchange(0.f), outPeak[1].exchange(0.f) }; }
float AudioHost::takeInputPeak(int c) { return c >= 0 && c < kMaxIn ? inPeak[c].exchange(0.f) : 0.f; }
void AudioHost::testTone() { toneLeft = 0; waitForCallback(); toneTotal = std::max(2, (int)(1.6 * rate.load())); tonePhase = 0; toneLeft = toneTotal; }
void AudioHost::setMonitoring(bool on) { monOn = on; sendChangeMessage(); }
void AudioHost::setMonitorLevel(float g) { monGain = juce::jlimit(0.f, 2.f, g); save(); }
void AudioHost::addInputListener(InputListener* l) { removeInputListener(l); l->inputChanged(); for (auto& x : listeners) { InputListener* none = nullptr; if (x.compare_exchange_strong(none, l)) return; } jassertfalse; }
void AudioHost::removeInputListener(InputListener* l) { for (auto& x : listeners) { InputListener* mine = l; if (x.compare_exchange_strong(mine, nullptr)) waitForCallback(); } }
InputSource::Info AudioHost::info() const {
    Info i; if (!dev) return i;
    i.sampleRate = rate.load(); i.channels = dev->getActiveInputChannels().countNumberOfSetBits(); i.blockSize = dev->getCurrentBufferSizeSamples();
    i.inputLatency = dev->getInputLatencyInSamples(); i.outputLatency = dev->getOutputLatencyInSamples(); i.measuredRoundTrip = measured; i.running = dev->isPlaying(); return i;
}
InputSource::Clock AudioHost::clock() const {
    for (;;) { const uint32_t a = clockSeq.load(); Clock c { clockFrame.load(), clockTick.load(), clockPlaying.load() }; if (!(a & 1) && clockSeq.load() == a) return c; }
}

/* ---- loopback latency test ---- */
bool AudioHost::startMeasure() {
    if (!dev || info().channels == 0 || measureRes == Measure::Running) return false;
    s.stop(); probePos = -1; waitForCallback();
    const int sr = (int)rate.load(), lead = sr / 4; probe.assign((size_t)(sr * 3 / 2), 0.f); for (auto& h : heard) h.assign(probe.size(), 0.f);
    juce::Random random(20261228); for (int i = 0; i < 4096; i++) probe[(size_t)(lead + i)] = random.nextBool() ? .35f : -.35f;
    measureRes = Measure::Running; probePos = 0; sendChangeMessage(); return true;
}
void AudioHost::finishMeasure() {
    probePos = -1; const int sr = (int)rate.load(), lead = sr / 4, N = 4096, lags = std::min(sr, (int)probe.size() - lead - N);
    const float* t = probe.data() + lead; double bestScore = 0; int bestLag = 0;
    for (auto& h : heard) {
        double energy = 0; for (int i = 0; i < N; i++) energy += (double)h[(size_t)(lead + i)] * h[(size_t)(lead + i)];
        for (int lag = 0; lag < lags; lag++) {
            float dot = 0; const float* x = h.data() + lead + lag; for (int i = 0; i < N; i++) dot += x[i] * t[i];
            const double score = energy > 1e-4 ? std::abs(dot) / std::sqrt(energy * N * .35 * .35) : 0; if (score > bestScore) { bestScore = score; bestLag = lag; }
            energy += (double)x[N] * x[N] - (double)x[0] * x[0];
        }
    }
    if (bestScore > .3) { measured = bestLag; roundTrips[roundTripKey()] = bestLag; measureRes = Measure::Done; save(); tellInputs(); } else measureRes = Measure::Failed;
    sendChangeMessage();
}
juce::String AudioHost::roundTripKey() const { return used.type + "|" + used.output + "|" + used.input + "|" + juce::String((int)used.rate) + "|" + juce::String(used.buffer); }

/* ---- MIDI ---- */
void AudioHost::postMidi(const juce::MidiMessage& m) {
    const int size = m.getRawDataSize(); if (size < 1 || size > 3 || m.getRawData()[0] >= 0xf0) return;   // no sysex, no clock
    Midi x {}; x.size = (uint8_t)size; std::memcpy(x.d, m.getRawData(), (size_t)size); x.time = m.getTimeStamp() > 0 ? m.getTimeStamp() : seconds();
    { const juce::SpinLock::ScopedLockType l(midiWrite); toAudio.push(x); toUi.push(x); }   // several keyboards, one writer at a time; the readers never lock
    midiSeen.fetch_add(1); triggerAsyncUpdate();
}
void AudioHost::handleAsyncUpdate() { Midi m; while (toUi.pop(m)) handleMidi(m); }
void AudioHost::allMidiOff() { releaseAll = true; if (bend != 0) bendTo(0); }
void AudioHost::publishChannels() {
    const auto index = [this](const std::string& id) { return id.empty() ? -1 : s.channel(id); };
    for (size_t i = 0; i < slotIds.size(); i++) slotIndex[i].store(index(slotIds[i]));
    const auto& id = s.ui.channel; if (index(id) < 0) return slotSelected.store(-1);
    size_t slot = 0; while (slot < slotIds.size() && slotIds[slot] != id) slot++;
    if (slot == slotIds.size()) { slot = 0; while (slot < slotIds.size() && slotIndex[slot].load() >= 0) slot++; if (slot == kSlots) slot = 0; if (slot == slotIds.size()) slotIds.push_back(id); else slotIds[slot] = id; }
    slotIndex[slot].store(index(id)); slotSelected.store((int)slot);
}
void AudioHost::releaseKey(tk::Engine& e, int k, int offset) { auto& q = keys[k]; if (q.slot < 0) return; const int c = slotIndex[q.slot].load(); if (c >= 0) e.liveNoteOff(c, q.id, offset); q = {}; }
void AudioHost::releaseKeys(tk::Engine& e, int offset) { keyPedal = false; for (int k = 0; k < 128; k++) releaseKey(e, k, offset); }
void AudioHost::playMidi(tk::Engine& e, const Midi& x, int offset) {
    const int type = x.d[0] & 0xf0, a = x.d[1] & 127, b = x.d[2] & 127;
    if (type == 0x90 && b > 0) {
        releaseKey(e, a, offset); const int slot = slotSelected.load(); const int c = slot >= 0 ? slotIndex[slot].load() : -1; if (c < 0) return;
        keys[a] = { slot, kMidiNote + ++keySerial, false }; e.liveNoteOn(c, { keys[a].id, (float)a, (float)b / 127.f, 0, 0 }, offset);
    } else if (type == 0x80 || type == 0x90) { if (keyPedal && keys[a].slot >= 0) keys[a].sustained = true; else releaseKey(e, a, offset); }
    else if (type == 0xb0 && a == 64) { keyPedal = b >= 64; if (!keyPedal) for (int k = 0; k < 128; k++) if (keys[k].sustained) releaseKey(e, k, offset); }
    else if (type == 0xb0 && (a == 120 || a >= 123)) releaseKeys(e, offset);
}
void AudioHost::bendTo(float b) {
    auto set = [this](const std::string& channel, float add) { if (channel.empty() || !s.engine()) return; const auto a = s.p().resolve("ch/" + channel + "/pitch"); if (a.kind != tk::ParamAddr::None) s.engine()->setParam(a, s.value("ch/" + channel + "/pitch") + add); };
    if (bendChannel != s.ui.channel) set(bendChannel, 0);
    bend = b; bendChannel = s.ui.channel; set(bendChannel, 200 * b);   // two semitones, live only: nothing is written into the project
}
void AudioHost::handleMidi(const Midi& x) {
    const juce::MidiMessage m(x.d, x.size);
    publishChannels();                                  // notes and the sustain pedal are played by the audio thread (playMidi)
    if (m.isNoteOnOrOff()) return;
    if (m.isPitchWheel()) bendTo((float)(m.getPitchWheelValue() - 8192) / 8192.f);
    else if (m.isAllNotesOff() || m.isAllSoundOff()) { if (bend != 0) bendTo(0); }
    else if (m.isController()) {
        const int cc = m.getControllerNumber(), v = m.getControllerValue(), chan = m.getChannel();
        if (cc == 64 || cc >= 120) return;
        if (!learnPath.empty()) {
            std::erase_if(maps, [&](const Mapping& q) { return q.path == learnPath || (q.channel == chan && q.controller == cc); }); maps.push_back({ chan, cc, learnPath });
            const auto a = s.p().resolve(learnPath); learnPath.clear(); save(); sendChangeMessage(); s.toast("MIDI-Regler CC " + juce::String(cc) + " steuert jetzt „"_u + str(tk::ops::displayName(s.p(), a)) + "“"_u);
        }
        for (auto& q : maps) if (q.channel == chan && q.controller == cc) {
            const auto a = s.p().resolve(q.path); if (a.kind == tk::ParamAddr::None) continue;   // belongs to another project
            if (!knob || knob->done() || knobPath != q.path) { knob.reset(); knob = s.gesture(str(tk::ops::displayName(s.p(), a))); knobPath = q.path; }
            s.setValue(q.path, a.def.denorm((float)v / 127.f), knob.get()); knobAt = -1;
        }
    }
}
void AudioHost::learn(const std::string& path) { learnPath = path; sendChangeMessage(); s.toast("Bewege jetzt einen Regler oder Knopf am MIDI-Controller …"_u); }
void AudioHost::unmap(const std::string& path) { std::erase_if(maps, [&](const Mapping& q) { return q.path == path; }); save(); sendChangeMessage(); }
bool AudioHost::mapped(const std::string& path) const { for (auto& q : maps) if (q.path == path) return true; return false; }

juce::String AudioHost::parameterName(const std::string& path) const { const auto a = s.p().resolve(path); return a.kind == tk::ParamAddr::None ? juce::String() : str(tk::ops::displayName(s.p(), a)); }

void AudioHost::scanMidi() {
    const auto now = juce::MidiInput::getAvailableDevices(); bool changed = now.size() != midiList.size();
    for (auto i = inputs.begin(); i != inputs.end();) {
        bool there = false; for (auto& d : now) there |= d.identifier == i->first;
        if (!there) { i = inputs.erase(i); changed = true; allMidiOff(); } else ++i;   // unplugged with keys held: nothing may hang
    }
    for (auto& d : now) if (!midiOff.contains(d.identifier) && !inputs.count(d.identifier)) if (auto in = juce::MidiInput::openDevice(d.identifier, this)) { in->start(); inputs[d.identifier] = std::move(in); changed = true; }
    midiList = now; if (changed) sendChangeMessage();
}
std::vector<AudioHost::MidiDevice> AudioHost::midiDevices() const { std::vector<MidiDevice> v; for (auto& d : midiList) v.push_back({ d.identifier, d.name, !midiOff.contains(d.identifier), inputs.count(d.identifier) > 0 }); return v; }
void AudioHost::setMidiEnabled(const juce::String& id, bool on) {
    if (on) midiOff.removeString(id); else { midiOff.addIfNotAlreadyThere(id); if (inputs.erase(id)) allMidiOff(); }
    save(); scanMidi(); sendChangeMessage();
}

/* ---- settings ---- */
void AudioHost::load(const juce::File& f) {
    const auto x = juce::parseXML(f); if (!x || !x->hasTagName("audio")) return;
    want.type = x->getStringAttribute("type"); want.output = x->getStringAttribute("output"); want.input = x->getStringAttribute("input"); want.rate = x->getDoubleAttribute("rate"); want.buffer = x->getIntAttribute("buffer"); want.outPair = x->getIntAttribute("pair"); want.inputs = (uint32_t)x->getStringAttribute("inputs", "3").getLargeIntValue();
    threads = juce::jlimit(-1, 8, x->getIntAttribute("workers", -1)); monGain = (float)x->getDoubleAttribute("monitor", .7);
    for (auto* e : x->getChildIterator()) {
        if (e->hasTagName("midiOff")) midiOff.add(e->getStringAttribute("id"));
        if (e->hasTagName("map")) maps.push_back({ e->getIntAttribute("channel"), e->getIntAttribute("cc"), utf8(e->getStringAttribute("path")) });
        if (e->hasTagName("roundTrip")) roundTrips[e->getStringAttribute("device")] = e->getIntAttribute("samples");
    }
}
void AudioHost::save() {
    juce::XmlElement x("audio"); x.setAttribute("type", want.type); x.setAttribute("output", want.output); x.setAttribute("input", want.input); x.setAttribute("rate", want.rate); x.setAttribute("buffer", want.buffer); x.setAttribute("pair", want.outPair); x.setAttribute("inputs", juce::String((juce::int64)want.inputs)); x.setAttribute("workers", threads); x.setAttribute("monitor", (double)monGain.load());
    for (auto& id : midiOff) x.createNewChildElement("midiOff")->setAttribute("id", id);
    for (auto& q : maps) { auto* e = x.createNewChildElement("map"); e->setAttribute("channel", q.channel); e->setAttribute("cc", q.controller); e->setAttribute("path", str(q.path)); }
    for (auto& [k, v] : roundTrips) { auto* e = x.createNewChildElement("roundTrip"); e->setAttribute("device", k); e->setAttribute("samples", v); }
    file.getParentDirectory().createDirectory(); x.writeTo(file);
}
} // namespace ui
