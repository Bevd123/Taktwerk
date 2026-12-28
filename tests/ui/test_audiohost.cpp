// AudioHost against invented drivers: nothing here needs a sound card.
#include "AudioHost.h"
#include "Driver.h"
#include "MainView.h"
#include "views/AudioSettings.h"
using namespace ui;
namespace {
struct Spec {
    juce::String name; int outs = 2, ins = 2; juce::Array<double> rates { 44100, 48000, 96000 }; juce::Array<int> buffers { 96, 144, 192, 256, 480, 512, 1024 }; int def = 512, outLat = 600, inLat = 500;
    juce::String error; bool there = true; double forced = 0; /* the driver ignores the wish */
};
struct FakeType;
struct FakeDevice;
std::vector<FakeDevice*> alive;
struct FakeDevice : juce::AudioIODevice {
    FakeType& type; std::shared_ptr<Spec> spec; juce::AudioIODeviceCallback* cb = nullptr; juce::BigInteger outMask, inMask; double rate = 48000; int size = 512; bool open_ = false;
    std::vector<std::vector<float>> in, out; std::function<void(std::vector<std::vector<float>>&, int)> feed; std::function<void(const std::vector<std::vector<float>>&, int)> take;
    FakeDevice(FakeType&, std::shared_ptr<Spec>, const juce::String& typeName); ~FakeDevice() override;
    juce::StringArray names(int n, const char* what) const { juce::StringArray a; for (int i = 0; i < n; i++) a.add(juce::String(what) + " " + juce::String(i + 1)); return a; }
    juce::StringArray getOutputChannelNames() override { return names(spec->outs, "Ausgang"); } juce::StringArray getInputChannelNames() override { return names(spec->ins, "Eingang"); }
    juce::Array<double> getAvailableSampleRates() override { return spec->rates; } juce::Array<int> getAvailableBufferSizes() override { return spec->buffers; } int getDefaultBufferSize() override { return spec->def; }
    juce::String open(const juce::BigInteger& i, const juce::BigInteger& o, double r, int b) override { if (spec->error.isNotEmpty()) return spec->error; inMask = i; outMask = o; rate = spec->forced > 0 ? spec->forced : r; size = b; open_ = true; return {}; }
    void close() override { open_ = false; } bool isOpen() override { return open_; } bool isPlaying() override { return cb != nullptr; } juce::String getLastError() override { return {}; }
    void start(juce::AudioIODeviceCallback* c) override { c->audioDeviceAboutToStart(this); cb = c; } void stop() override { if (auto* c = std::exchange(cb, nullptr)) c->audioDeviceStopped(); }
    int getCurrentBufferSizeSamples() override { return size; } double getCurrentSampleRate() override { return rate; } int getCurrentBitDepth() override { return 24; }
    juce::BigInteger getActiveOutputChannels() const override { return outMask; } juce::BigInteger getActiveInputChannels() const override { return inMask; }
    int getOutputLatencyInSamples() override { return spec->outLat; } int getInputLatencyInSamples() override { return spec->inLat; }
    /** one callback of n frames */
    void block(int n) {
        in.assign((size_t)inMask.countNumberOfSetBits(), std::vector<float>((size_t)n, 0.f)); out.assign((size_t)outMask.countNumberOfSetBits(), std::vector<float>((size_t)n, 7.f));
        if (feed) feed(in, n);
        std::vector<const float*> i; for (auto& c : in) i.push_back(c.data()); std::vector<float*> o; for (auto& c : out) o.push_back(c.data());
        if (cb) cb->audioDeviceIOCallbackWithContext(i.data(), (int)i.size(), o.data(), (int)o.size(), n, {});
        if (take) take(out, n);
    }
    float peak(int c) const { float p = 0; for (float v : out[(size_t)c]) { REQUIRE(std::isfinite(v)); p = std::max(p, std::abs(v)); } return p; }
};
struct FakeType : juce::AudioIODeviceType {
    std::vector<std::shared_ptr<Spec>> specs; bool separate;
    FakeType(const juce::String& n, std::vector<Spec> s, bool sep = true) : AudioIODeviceType(n), separate(sep) { for (auto& x : s) specs.push_back(std::make_shared<Spec>(x)); }
    void scanForDevices() override {}
    juce::StringArray getDeviceNames(bool) const override { juce::StringArray a; for (auto& s : specs) if (s->there) a.add(s->name); return a; }
    int getDefaultDeviceIndex(bool) const override { return 0; } int getIndexOfDevice(juce::AudioIODevice*, bool) const override { return 0; } bool hasSeparateInputsAndOutputs() const override { return separate; }
    juce::AudioIODevice* createDevice(const juce::String& o, const juce::String&) override { for (auto& s : specs) if (s->name == o && s->there) return new FakeDevice(*this, s, getTypeName()); return nullptr; }
    void changed() { callDeviceChangeListeners(); }
};
FakeDevice::FakeDevice(FakeType& t, std::shared_ptr<Spec> s, const juce::String& n) : AudioIODevice(s->name, n), type(t), spec(std::move(s)) { alive.push_back(this); }
FakeDevice::~FakeDevice() { std::erase(alive, this); }

FakeDevice* playing() { for (auto* d : alive) if (d->cb) return d; return nullptr; }
/** a computer as tests want it: the host owns the drivers, the test keeps pointers */
struct Box {
    Rig r; Session& s = r.s; juce::File settings; bool own; std::vector<std::unique_ptr<FakeType>> pending; std::unique_ptr<AudioHost> host; juce::StringArray toasts; double now = 100;
    explicit Box(juce::File f = {}) : settings(f == juce::File() ? juce::File::createTempFile(".xml") : f), own(f == juce::File()) { s.toast = [this](const juce::String& t) { toasts.add(t); }; }
    ~Box() { host.reset(); if (own) settings.deleteFile(); }
    FakeType& add(const juce::String& name, std::vector<Spec> specs, bool separate = true) { pending.push_back(std::make_unique<FakeType>(name, std::move(specs), separate)); return *pending.back(); }
    FakeType& standard() { return add("Windows Audio", { { "Lautsprecher" }, { "Kopfhörer (USB)"_u } }); }
    AudioHost& start() { AudioHost::Types t; for (auto& x : pending) t.push_back(std::move(x)); pending.clear(); host = std::make_unique<AudioHost>(s, settings, std::move(t)); host->ownClock(); host->poll(now); return *host; }
    /** the driver calls, the message thread polls */
    void run(double sec, int block = 256) { auto* d = playing(); REQUIRE(d); double due = 0; for (int n = (int)(sec * d->rate); n > 0; n -= block) { d = playing(); REQUIRE(d); d->block(block); due += block / d->rate; if (due >= .03) { now += due; due = 0; host->poll(now); } } now += due; host->poll(now); }
    void wait(double sec) { for (double e = now + sec; now < e;) { now += .05; host->poll(now); } }
    float loudest(double sec, int channel = 0) { float p = 0; auto* d = playing(); REQUIRE(d); for (int n = (int)(sec * d->rate); n > 0; n -= 256) { d->block(256); p = std::max(p, d->peak(channel)); } now += sec; host->poll(now); return p; }
    void song() { s.setSong(true); s.play(); }
};
struct Listener : InputListener {
    std::vector<float> got; std::vector<int64_t> starts; std::vector<int> sizes; std::vector<std::pair<juce::MidiMessage, int64_t>> midi; int channels = -1, changes = 0; InputSource* src = nullptr; InputSource::Clock seen;
    void audioIn(const float* const* ch, int n, int frames, int64_t at) override { channels = n; starts.push_back(at); sizes.push_back(frames); if (n > 0) got.insert(got.end(), ch[0], ch[0] + frames); if (src) { seen = src->clock(); CHECK(seen.frame == at); } }
    void midiIn(const juce::MidiMessage& m, int64_t at) override { midi.push_back({ m, at }); }
    void inputChanged() override { changes++; }
    float click = 0; void audioOut(float* l, float*, int n, int64_t) override { for (int i = 0; i < n; i++) l[i] += click; }
};
}

TEST_CASE("audiohost: first start picks a stable low latency driver, and remembers it") {
    {
        Box b; b.add("Windows Audio (Exclusive Mode)", { { "Lautsprecher" } }); b.add("DirectSound", { { "Primärer Soundtreiber"_u } }); b.add("Windows Audio", { { "Lautsprecher" } }); b.add("Windows Audio (Low Latency Mode)", { { "Lautsprecher" } }); b.add("ASIO", { { "ASIO4ALL v2" } }, false);
        auto& h = b.start(); CHECK(h.status() == AudioHost::Status::Ok); CHECK(h.actual().type == "Windows Audio (Low Latency Mode)"); CHECK(h.actual().input.isEmpty()); CHECK(h.info().blockSize == 256); CHECK(h.info().sampleRate == 48000); CHECK(h.message().isEmpty());
    }
    {
        Box b; b.add("Windows Audio (Low Latency Mode)", { { "Lautsprecher" } }); b.add("ASIO", { { "Focusrite USB ASIO" } }, false);
        auto& h = b.start(); CHECK(h.actual().type == "ASIO"); CHECK(h.info().blockSize == 512); CHECK(h.info().channels == 2);
        const auto file = b.settings.loadFileAsString(); CHECK(file.contains("Focusrite"));
    }
    { Box b; b.add("DirectSound", { { "Primär"_u } }); b.add("Windows Audio (Exclusive Mode)", { { "Lautsprecher" } }); CHECK(b.start().actual().type == "DirectSound"); }
}

TEST_CASE("audiohost: the song plays, output pair, mono device, any block size, settings survive a restart") {
    juce::TemporaryFile file(".xml");
    {
        Box b(file.getFile()); b.add("ASIO", { { "Acht Kanäle"_u, 8, 8 } }, false); auto& h = b.start(); auto c = h.actual(); c.outPair = 2; c.buffer = 256; c.rate = 44100; CHECK(h.apply(c).isEmpty()); CHECK(h.outputChannels().size() == 8);
        b.song(); CHECK(b.loudest(1, 0) > .05f); auto* d = playing(); REQUIRE(d->out.size() == 2); CHECK(d->outMask[4]); CHECK(d->outMask[5]); CHECK_FALSE(d->outMask[0]);
        const double t0 = b.s.tick(); const auto f0 = h.clock().frame; int total = 0; for (int n : { 1, 7, 333, 2048, 4096, 1023, 1025, 8192, 12345 }) { d->block(n); total += n; d->peak(0); d->peak(1); } CHECK(h.clock().frame >= f0); CHECK(b.s.tick() > t0 + total / 44100.0 * 100);
        CHECK(h.takeOutputPeak()[0] > .05f); CHECK(h.load() > 0); MESSAGE("Callback-Last mit Demo-Song: " << h.load() * 100 << " %");
    }
    {
        Box b(file.getFile()); b.add("ASIO", { { "Acht Kanäle"_u, 8, 8 } }, false); auto& h = b.start(); CHECK(h.status() == AudioHost::Status::Ok); CHECK(h.actual().outPair == 2); CHECK(h.info().blockSize == 256); CHECK(h.info().sampleRate == 44100);
    }
    { Box b; b.add("Windows Audio", { { "Mono-Box", 1, 0 } }); b.start(); b.song(); CHECK(b.loudest(1) > .05f); CHECK(playing()->out.size() == 1); }
}

TEST_CASE("audiohost: the device changes its sample rate while the song plays") {
    Box b; b.standard(); auto& h = b.start(); Listener l; h.addInputListener(&l); b.song(); b.run(1.5);
    const double at = b.s.tick(); REQUIRE(at > 100); auto* d = playing(); const auto* before = b.s.engine(); const int changes = l.changes;
    d->rate = 96000; d->cb->audioDeviceAboutToStart(d); d->block(256); CHECK(d->peak(0) == 0);   // never at the wrong speed
    b.now += .05; h.poll(b.now); CHECK(b.s.engine() != before); CHECK(b.s.engine()->sampleRate() == 96000); CHECK(h.info().sampleRate == 96000); CHECK(l.changes > changes);
    CHECK(b.s.playing()); CHECK(b.s.tick() == doctest::Approx(at).epsilon(.001)); b.run(.5); CHECK(b.s.tick() > at + 50); CHECK(b.loudest(.5) > .05f);
    // a driver that changes the rate without saying so
    d->rate = 44100; b.now += .05; h.poll(b.now); CHECK(b.s.engine()->sampleRate() == 44100); h.removeInputListener(&l);
}

TEST_CASE("audiohost: unplugged, busy, broken, silent driver: always a message, and it comes back") {
    Box b; auto& t = b.standard(); auto& h = b.start(); auto c = h.actual(); c.output = "Kopfhörer (USB)"_u; CHECK(h.apply(c).isEmpty()); b.song(); b.run(1);
    const double at = b.s.tick(); auto spec = t.specs[1];
    spec->there = false; t.changed(); CHECK(h.status() == AudioHost::Status::Fallback); CHECK(h.actual().output == "Lautsprecher"); CHECK(h.wanted().output == "Kopfhörer (USB)"_u); CHECK(h.message().contains("getrennt")); CHECK_FALSE(b.s.playing()); CHECK(b.s.tick() == doctest::Approx(at).epsilon(.001));
    b.run(.3); CHECK(b.s.tick() == doctest::Approx(at).epsilon(.001));
    spec->there = true; t.changed(); b.wait(.2); CHECK(h.status() == AudioHost::Status::Ok); CHECK(h.actual().output == "Kopfhörer (USB)"_u); CHECK(h.message().isEmpty()); CHECK(b.s.tick() == doctest::Approx(at).epsilon(.001));
    // busy: the other device keeps playing without a break between the attempts
    spec->there = false; t.changed(); spec->there = true; spec->error = "device in use"; t.changed(); auto* stable = playing(); for (int i = 0; i < 10; i++) b.run(1.5); CHECK(playing() == stable); CHECK(h.status() == AudioHost::Status::Fallback);
    spec->error = {}; b.wait(35); CHECK(h.status() == AudioHost::Status::Ok);
    // the driver reports an error
    playing()->cb->audioDeviceError("boom"); b.now += .05; h.poll(b.now); CHECK(h.status() != AudioHost::Status::Silent); CHECK(playing() != nullptr);
    b.wait(1); CHECK(h.status() != AudioHost::Status::Silent);
    // the driver stops calling
    b.run(8); CHECK(h.actual().output == "Kopfhörer (USB)"_u); spec->error = "weg"; b.wait(2.3); CHECK(h.message().contains("reagiert nicht")); CHECK(playing() != nullptr);
    // nothing left at all
    for (auto& s : t.specs) s->there = false; t.changed(); CHECK(h.status() == AudioHost::Status::Silent); CHECK(h.message().startsWith("Kein Ton")); CHECK_FALSE(h.info().running); b.s.play(); b.wait(.1); CHECK_FALSE(b.s.playing()); CHECK(b.toasts[b.toasts.size() - 1].startsWith("Kein Ton"));
    t.specs[0]->there = true; t.changed(); b.wait(.2); CHECK(playing() != nullptr); CHECK(h.actual().output == "Lautsprecher");
    spec->there = true; spec->error = {}; t.changed(); b.wait(.2); CHECK(h.status() == AudioHost::Status::Ok);
}

TEST_CASE("audiohost: a choice that fails keeps the old sound and says why") {
    Box b; auto& t = b.standard(); auto& h = b.start(); t.specs[1]->error = "access denied"; auto c = h.actual(); c.output = "Kopfhörer (USB)"_u;
    const auto e = h.apply(c); CHECK(e.contains("access denied")); CHECK(h.status() == AudioHost::Status::Fallback); CHECK(h.actual().output == "Lautsprecher"); CHECK(playing() != nullptr);
    b.song(); CHECK(b.loudest(1) > .05f);
}

TEST_CASE("audiohost: input reaches listeners, monitoring is off until asked for, test tone, dropouts") {
    Box b; b.add("ASIO", { { "Interface" } }, false); auto& h = b.start(); REQUIRE(h.info().channels == 2); Listener l; l.src = &h; h.addInputListener(&l); CHECK(l.changes >= 1); CHECK(inputSource() == &h);
    auto* d = playing(); d->feed = [](auto& in, int n) { for (auto& c : in) for (int i = 0; i < n; i++) c[(size_t)i] = .5f; };
    CHECK_FALSE(h.monitoring()); CHECK(b.loudest(.1) == 0); CHECK(h.takeInputPeak(0) == doctest::Approx(.5f));
    h.setMonitorLevel(.5f); h.setMonitoring(true); b.run(.1); d->block(256); CHECK(d->out[0][100] == doctest::Approx(.25f)); h.setMonitoring(false); b.run(.1); CHECK(b.loudest(.1) == 0);
    l.starts.clear(); l.sizes.clear(); l.got.clear(); for (int n : { 64, 3000, 1, 512 }) d->block(n); for (size_t i = 1; i < l.starts.size(); i++) CHECK(l.starts[i] == l.starts[i - 1] + l.sizes[i - 1]); CHECK(l.got.size() == 3577); CHECK(l.got.back() == .5f);
    h.postMidi(juce::MidiMessage::noteOn(1, 60, .5f)); d->block(256); REQUIRE(l.midi.size() == 1); CHECK(l.midi[0].first.getNoteNumber() == 60); CHECK(l.midi[0].second <= l.starts.back()); CHECK(l.midi[0].second > l.starts.back() - 4800);
    h.postMidi(juce::MidiMessage::noteOff(1, 60)); Driver::pump(5);
    l.click = .1f; d->block(256); CHECK(d->out[0][10] == doctest::Approx(.1f)); h.removeInputListener(&l); const auto count = l.starts.size(); d->block(256); CHECK(l.starts.size() == count); d->feed = nullptr; b.run(4);
    h.testTone(); CHECK(b.loudest(.4, 0) == doctest::Approx(.125f).epsilon(.02)); CHECK(d->peak(1) == 0); b.run(.6); CHECK(b.loudest(.3, 1) == doctest::Approx(.125f).epsilon(.02)); CHECK(d->peak(0) == 0); b.run(.5); CHECK(b.loudest(.1) == 0);
    h.resetDropouts(); CHECK(h.dropouts() == 0); b.run(.2); juce::Thread::sleep(120); d->block(256); CHECK(h.dropouts() == 1);
}

TEST_CASE("audiohost: the loopback test measures the round trip") {
    Box b; b.add("ASIO", { { "Interface" } }, false); auto& h = b.start();
    constexpr int kDelay = 1381; std::vector<float> cable(kDelay, 0.f); size_t rd = 0; auto* d = playing();
    d->feed = [&](auto& in, int n) { for (int i = 0; i < n; i++) { in[0][(size_t)i] = 0; in[1][(size_t)i] = -.3f * cable[rd + (size_t)i]; } };
    d->take = [&](const auto& out, int n) { cable.insert(cable.end(), out[0].begin(), out[0].begin() + n); rd += (size_t)n; };
    REQUIRE(h.startMeasure()); b.run(2); CHECK(h.measureState() == AudioHost::Measure::Done); CHECK(h.info().measuredRoundTrip == kDelay); CHECK(h.info().roundTrip() == kDelay);
    d->feed = nullptr; REQUIRE(h.startMeasure()); b.run(2); CHECK(h.measureState() == AudioHost::Measure::Failed); CHECK(h.info().measuredRoundTrip == kDelay); d->take = nullptr;
}

TEST_CASE("audiohost: MIDI notes, sustain, pitch bend, learn a controller") {
    juce::TemporaryFile file(".xml");
    {
        Box b(file.getFile()); b.standard(); auto& h = b.start(); b.s.setSong(false);
        auto send = [&](juce::MidiMessage m) { h.postMidi(m); Driver::pump(5); };
        auto level = [&] { b.run(.6); return b.loudest(.2); };
        std::string lead; for (auto& c : b.s.p().channels) if (b.s.instrument(c.type) && c.type != "sampler") { lead = c.id; break; } REQUIRE(!lead.empty()); b.s.ui.channel = lead;
        CHECK(level() < .001f); send(juce::MidiMessage::noteOn(1, 60, .9f)); b.run(.1); CHECK(b.loudest(.2) > .01f); send(juce::MidiMessage::noteOff(1, 60)); b.run(3); CHECK(level() < .01f);
        send(juce::MidiMessage::controllerEvent(1, 64, 127)); send(juce::MidiMessage::noteOn(1, 60, .9f)); send(juce::MidiMessage::noteOff(1, 60)); b.run(.1); const float held = b.loudest(.2); send(juce::MidiMessage::controllerEvent(1, 64, 0)); b.run(3); CHECK(level() < .01f); MESSAGE("Sustain: " << held);
        send(juce::MidiMessage::noteOn(1, 60, .9f)); send(juce::MidiMessage::pitchWheel(1, 16383)); send(juce::MidiMessage::pitchWheel(1, 8192)); send(juce::MidiMessage::noteOff(1, 60)); CHECK(b.s.undoLabel().isEmpty());
        // learn
        h.learn("mx/1/vol"); CHECK(h.learning() == "mx/1/vol"); send(juce::MidiMessage::controllerEvent(1, 21, 64)); CHECK(h.learning().empty()); CHECK(h.mapped("mx/1/vol")); const float before = b.s.p().inserts[1].vol; b.wait(1);
        for (int v = 10; v <= 127; v += 13) send(juce::MidiMessage::controllerEvent(1, 21, v)); send(juce::MidiMessage::controllerEvent(1, 21, 0)); CHECK(b.s.value("mx/1/vol") == doctest::Approx(0)); b.wait(1);
        b.s.undo(); CHECK(b.s.value("mx/1/vol") != doctest::Approx(0)); juce::ignoreUnused(before);
        juce::PopupMenu m; midiMenu(m, "mx/1/vol"); CHECK(m.getNumItems() == 2);
        h.learn("mx/2/pan"); h.cancelLearn(); CHECK_FALSE(h.mapped("mx/2/pan"));
        CHECK(h.parameterName("mx/1/vol").isNotEmpty()); CHECK(h.parameterName("ch/nix/vol").isEmpty());
    }
    Box b(file.getFile()); b.standard(); auto& h = b.start(); REQUIRE(h.mappings().size() == 1); CHECK(h.mappings()[0].controller == 21); h.postMidi(juce::MidiMessage::controllerEvent(1, 21, 127)); Driver::pump(5); CHECK(b.s.value("mx/1/vol") == doctest::Approx(1)); h.unmap("mx/1/vol"); CHECK(h.mappings().empty());
}

TEST_CASE("audiohost: MIDI notes reach the engine on the audio thread, placed by their arrival time") {
    Box b; b.standard(); auto& h = b.start(); b.s.setSong(false);
    std::string lead; for (size_t i = 1; i < b.s.p().channels.size() && lead.empty(); i++) { const auto& c = b.s.p().channels[i]; if (b.s.instrument(c.type) && c.type != "sampler") lead = c.id; }
    REQUIRE(!lead.empty()); b.s.ui.channel = lead; b.s.uiChanged(); b.run(.5); auto* d = playing(); REQUIRE(d);
    auto post = [&](juce::MidiMessage m, double age) { m.setTimeStamp(juce::Time::getMillisecondCounterHiRes() * .001 - age); h.postMidi(m); };
    // no message is dispatched between the key and the block: the sound comes from the audio thread
    auto onset = [&](double age) {
        post(juce::MidiMessage::noteOn(1, 60, .9f), age); d->block(4800); int i = 0; while (i < 4800 && std::abs(d->out[0][(size_t)i]) < 1e-4f) i++;
        post(juce::MidiMessage::noteOff(1, 60), 0); b.run(4); CHECK(b.loudest(.2) < .01f); return i;
    };
    const int early = onset(.075), late = onset(.025);
    MESSAGE("note 75 ms old at sample " << early << ", 25 ms old at sample " << late << " of 4800");
    CHECK(early < 2200); CHECK(std::abs((late - early) - 2400) < 150);
    // a held key survives the channels moving under it
    post(juce::MidiMessage::noteOn(1, 60, .9f), 0); b.run(.2); CHECK(b.loudest(.1) > .01f);
    b.s.edit("weg", Channels, [](tk::Project& p) { tk::ops::removeChannel(p, 0); }); b.s.flush(); b.run(.3); CHECK(b.loudest(.1) > .01f);
    post(juce::MidiMessage::noteOff(1, 60), 0); b.run(4); CHECK(b.loudest(.2) < .01f);
    // unplugging or disabling a keyboard lets everything go
    post(juce::MidiMessage::noteOn(1, 60, .9f), 0); b.run(.2); post(juce::MidiMessage::allNotesOff(1), 0); b.run(4); CHECK(b.loudest(.2) < .01f);
}

TEST_CASE("audiohost: settings page and message bar") {
    Box b; b.add("ASIO", { { "Focusrite USB ASIO", 8, 8 } }, false); auto& t = b.add("Windows Audio", { { "Lautsprecher (Realtek)" }, { "Kopfhörer (USB)"_u } }); b.add("Windows Audio (Low Latency Mode)", { { "Lautsprecher (Realtek)" } }); b.add("DirectSound", { { "Primärer Soundtreiber"_u } });
    auto& h = b.start(); AudioSettings v(h); Driver d(v);
    auto* dev = playing(); dev->feed = [](auto& in, int n) { for (size_t c = 0; c < in.size(); c++) for (int i = 0; i < n; i++) in[c][(size_t)i] = c ? .05f : .4f; };
    b.song(); b.run(.5); v.tick(); CHECK(v.latencyText().contains("ms")); CHECK(v.hintText().isNotEmpty());
    CHECK(v.drivers().getNumItems() == 4); CHECK(v.buffers().getNumItems() == 7);
    h.learn("mx/1/vol"); h.postMidi(juce::MidiMessage::controllerEvent(1, 74, 10)); Driver::pump(20); v.refresh(); b.run(.2); v.tick();
    d.shot("audio-asio"); v.setSize(420, v.contentHeight()); v.refresh(); d.shot("audio-schmal"); v.setSize(820, 620);
    // choosing in the lists is what the user does
    v.buffers().setSelectedId(4, juce::sendNotificationSync); Driver::pump(20); CHECK(h.info().blockSize == 256);
    v.drivers().setSelectedId(2, juce::sendNotificationSync); Driver::pump(20); CHECK(h.actual().type == "Windows Audio"); CHECK(h.status() == AudioHost::Status::Ok);
    v.devices().setSelectedId(2, juce::sendNotificationSync); Driver::pump(20); CHECK(h.actual().output == "Kopfhörer (USB)"_u);
    d.shot("audio-windows");
    for (double e = b.now; b.now < e + .1;) b.wait(.1);
    MainView m(b.s); m.setSize(1280, 760); AudioBanner banner(h, [] {}); m.addChildComponent(banner); banner.update(); CHECK_FALSE(banner.isVisible());
    t.specs[1]->there = false; t.changed(); Driver::pump(30); CHECK(banner.isVisible()); Driver(m).shot("audio-banner");
    for (auto& s : t.specs) s->there = false; t.changed(); Driver::pump(30); CHECK(banner.isVisible());
    CHECK(h.status() != AudioHost::Status::Ok); v.refresh(); d.shot("audio-ersatz");
    m.setSize(900, 560); CHECK(m.getLocalBounds().contains(banner.getBounds()));
}
