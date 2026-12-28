#include "AudioSettings.h"

namespace ui {
namespace {
juce::String ms(double samples, double rate) { return rate > 0 ? juce::String(samples / rate * 1000, 1).replaceCharacter('.', ',') + " ms" : juce::String("–"_u); }
juce::String driverName(const juce::String& t) {
    if (t == "Windows Audio") return "Windows Audio (gemeinsam)";
    if (t == "Windows Audio (Low Latency Mode)") return "Windows Audio (gemeinsam, kurze Latenz)";
    if (t == "Windows Audio (Exclusive Mode)") return "Windows Audio (exklusiv)";
    if (t == "DirectSound") return "DirectSound (hohe Latenz)";
    return t;
}
void fill(juce::ComboBox& b, const juce::StringArray& items, int selected) { b.clear(juce::dontSendNotification); for (int i = 0; i < items.size(); i++) b.addItem(items[i], i + 1); b.setSelectedId(selected + 1, juce::dontSendNotification); }
juce::Component::SafePointer<juce::DialogWindow> window;
}
void AudioSettings::Meter::set(float v) { const float next = std::max(v, level * .82f); if (std::abs(next - level) > .002f) { level = next < .002f ? 0 : next; repaint(); } }
void AudioSettings::Meter::paint(juce::Graphics& g) {
    auto r = getLocalBounds().toFloat(); g.setColour(col::well); g.fillRoundedRectangle(r, 3);
    const float f = juce::jlimit(0.f, 1.f, (juce::Decibels::gainToDecibels(level, -60.f) + 60.f) / 60.f); if (f <= 0) return;
    g.setColour(level >= .99f ? col::acc : col::cool); g.fillRoundedRectangle(r.reduced(2).withWidth((r.getWidth() - 4) * f), 2);
}
void AudioSettings::Page::paint(juce::Graphics& g) {
    for (auto& h : owner->heads) { g.setColour(col::panel2); g.fillRoundedRectangle(h.area.toFloat(), 6); g.setColour(col::ink); g.setFont(font(14, true)); g.drawText(h.title, h.area.getX() + 12, h.area.getY() + 6, h.area.getWidth() - 24, 22, juce::Justification::centredLeft, true); }
}
juce::Label* AudioSettings::text(juce::Label& l, const juce::String& t, float size, juce::Colour c) { l.setText(t, juce::dontSendNotification); l.setFont(font(size)); l.setColour(juce::Label::textColourId, c); l.setJustificationType(juce::Justification::topLeft); l.setMinimumHorizontalScale(1); l.setBorderSize({ 2, 0, 0, 0 }); page.addAndMakeVisible(l); return &l; }

void AudioSettings::choose(std::function<void(AudioHost::Setup&)> f) {
    auto c = host.actual().output.isNotEmpty() ? host.actual() : host.wanted(); c.rate = host.wanted().rate; c.buffer = host.wanted().buffer; f(c);
    host.apply(c);   // an error shows up in the status line
}

AudioSettings::AudioSettings(AudioHost& h) : host(h) {
    page.owner = this; view.setViewedComponent(&page, false); view.setScrollBarsShown(true, false); addAndMakeVisible(view);
    text(status, {}, 13, col::warn);
    for (auto [l, t] : { std::pair<juce::Label*, const char*> { &lDriver, "Treiber" }, { &lDevice, "Gerät" }, { &lOut, "Ausgänge" }, { &lRate, "Abtastrate" }, { &lBuffer, "Puffer" }, { &lInput, "Eingang" }, { &lWorkers, "Rechenkerne" } }) { text(*l, juce::String::fromUTF8(t), 13, col::ink2); l->setJustificationType(juce::Justification::centredLeft); }
    text(latency, {}, 13, col::ink2); text(monitorNote, "Nur mit Kopfhörern mithören, sonst pfeift es."_u, 12, col::ink3); text(measureText, {}, 12, col::ink2); text(cpuText); text(dropText); text(hint, {}, 13, col::ink2); text(midiNone, "Kein MIDI-Keyboard angeschlossen.", 13, col::ink3); text(mapHead, {}, 12, col::ink3);
    for (auto* c : std::initializer_list<juce::Component*> { &driver, &device, &outPair, &rate, &buffer, &input, &workers, &automatic, &tone, &panel, &measure, &reset, &cancelLearn, &monitor, &monitorLevel, &outL, &outR, &cpu, &midiLamp }) page.addAndMakeVisible(c);
    driver.setTitle("Treiber"); device.setTitle("Gerät"_u); outPair.setTitle("Ausgänge"_u); rate.setTitle("Abtastrate"); buffer.setTitle("Puffergröße"_u); input.setTitle("Eingang"); workers.setTitle("Rechenkerne");
    driver.onChange = [this] { const auto names = host.typeNames(); const int i = driver.getSelectedId() - 1; if (i < 0 || i >= names.size()) return; const auto t = names[i]; const auto d = host.deviceNames(t, false); if (d.isEmpty()) return; choose([&](AudioHost::Setup& c) { c.type = t; c.output = d.contains(c.output) ? c.output : d[0]; c.input = host.separateInputs(t) || c.input.isEmpty() ? juce::String() : c.output; c.rate = 0; c.buffer = 0; c.outPair = 0; }); };
    device.onChange = [this] { const auto t = host.actual().type.isNotEmpty() ? host.actual().type : host.wanted().type; const auto d = host.deviceNames(t, false); const int i = device.getSelectedId() - 1; if (i >= 0 && i < d.size()) choose([&](AudioHost::Setup& c) { c.type = t; c.output = d[i]; if (!host.separateInputs(t) && c.input.isNotEmpty()) c.input = d[i]; c.outPair = 0; }); };
    outPair.onChange = [this] { const int i = outPair.getSelectedId() - 1; if (i >= 0) choose([&](AudioHost::Setup& c) { c.outPair = i; }); };
    rate.onChange = [this] { const auto r = host.rates(); const int i = rate.getSelectedId() - 1; if (i >= 0 && i < r.size()) choose([&](AudioHost::Setup& c) { c.rate = r[i]; }); };
    buffer.onChange = [this] { const auto b = host.bufferSizes(); const int i = buffer.getSelectedId() - 1; if (i >= 0 && i < b.size()) choose([&](AudioHost::Setup& c) { c.buffer = b[i]; }); };
    input.onChange = [this] { const auto t = host.actual().type; const int i = input.getSelectedId() - 1; const auto names = host.deviceNames(t, true); choose([&](AudioHost::Setup& c) { c.input = i <= 0 ? juce::String() : host.separateInputs(t) ? names[i - 1] : c.output; if (!c.inputs) c.inputs = 3; }); };
    workers.onChange = [this] { host.setWorkers(workers.getSelectedId() - 2); };
    automatic.onClick = [this] { host.apply({}); }; tone.onClick = [this] { host.testTone(); }; panel.onClick = [this] { host.showControlPanel(); };
    measure.onClick = [this] { host.startMeasure(); }; reset.onClick = [this] { host.resetDropouts(); tick(); }; cancelLearn.onClick = [this] { host.cancelLearn(); };
    monitor.onClick = [this] { host.setMonitoring(monitor.getToggleState()); };
    monitorLevel.setSliderStyle(juce::Slider::LinearHorizontal); monitorLevel.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0); monitorLevel.setRange(0, 1); monitorLevel.setTitle("Mithör-Lautstärke"_u); monitorLevel.setColour(juce::Slider::thumbColourId, col::ink); monitorLevel.setColour(juce::Slider::trackColourId, col::cool); monitorLevel.setColour(juce::Slider::backgroundColourId, col::well);
    monitorLevel.onValueChange = [this] { host.setMonitorLevel((float)monitorLevel.getValue()); };
    for (auto* b : { &tone, &panel, &measure, &reset, &automatic, &cancelLearn }) b->setWantsKeyboardFocus(false);
    host.addChangeListener(this); setSize(820, 620); refresh(); startTimerHz(20);
}
AudioSettings::~AudioSettings() { host.removeChangeListener(this); }

void AudioSettings::refresh() {
    const auto used = host.actual(), want = host.wanted(); const auto type = used.type.isNotEmpty() ? used.type : want.type;
    status.setText(host.message(), juce::dontSendNotification);
    const auto types = host.typeNames(); juce::StringArray names; for (auto& t : types) names.add(driverName(t)); fill(driver, names, types.indexOf(type));
    const auto outs = host.deviceNames(type, false); fill(device, outs, outs.indexOf(used.output)); device.setTextWhenNothingSelected(want.output.isEmpty() ? "Kein Gerät"_u : want.output + " (nicht verfügbar)"_u);
    const auto oc = host.outputChannels(); juce::StringArray pairs; for (int i = 0; i < oc.size(); i += 2) pairs.add(i + 1 < oc.size() ? oc[i] + " + " + oc[i + 1] : oc[i]); fill(outPair, pairs, used.outPair);
    const auto info = host.info(); const auto rs = host.rates(); juce::StringArray rn; for (auto r : rs) rn.add(juce::String(r / 1000, r == std::floor(r / 1000) * 1000 ? 0 : 1).replaceCharacter('.', ',') + " kHz"); fill(rate, rn, rs.indexOf(info.sampleRate));
    const auto bs = host.bufferSizes(); juce::StringArray bn; for (int b : bs) bn.add(juce::String(b) + " Samples  ·  "_u + ms(b, info.sampleRate)); fill(buffer, bn, bs.indexOf(info.blockSize));
    juce::StringArray in { "Aus" }; int sel = 0;
    if (!host.separateInputs(type)) { if (!host.deviceNames(type, true).isEmpty()) in.add("Eingänge von diesem Gerät"_u); sel = used.input.isNotEmpty() ? 1 : 0; }
    else { const auto d = host.deviceNames(type, true); in.addArray(d); sel = used.input.isEmpty() ? 0 : d.indexOf(used.input) + 1; }
    fill(input, in, sel);
    fill(workers, { "Automatisch", "Nur 1 Kern", "1 Helfer", "2 Helfer", "3 Helfer" }, host.workers() + 1);
    for (auto* c : std::initializer_list<juce::Component*> { &device, &outPair, &rate, &buffer }) c->setEnabled(!outs.isEmpty());
    for (auto* c : { &tone, &measure }) c->setEnabled(info.running); measure.setEnabled(info.running && info.channels > 0 && host.measureState() != AudioHost::Measure::Running);
    panel.setVisible(host.hasControlPanel()); monitor.setToggleState(host.monitoring(), juce::dontSendNotification); monitor.setEnabled(info.channels > 0); monitorLevel.setEnabled(info.channels > 0); monitorLevel.setValue(host.monitorLevel(), juce::dontSendNotification);
    const auto ic = host.inputChannels(); channels.clear();
    for (int i = 0; i < ic.size() && i < 32; i++) {
        Channel c { std::make_unique<juce::ToggleButton>(ic[i]), std::make_unique<Meter>(), i };
        c.on->setToggleState((used.inputs >> i & 1) != 0, juce::dontSendNotification); c.on->onClick = [this, i, b = c.on.get()] { const bool on = b->getToggleState(); choose([&](AudioHost::Setup& s) { if (on) s.inputs |= 1u << i; else s.inputs &= ~(1u << i); }); };
        page.addAndMakeVisible(*c.on); page.addAndMakeVisible(*c.meter); channels.push_back(std::move(c));
    }
    midi.clear();
    for (auto& d : host.midiDevices()) { auto b = std::make_unique<juce::ToggleButton>(d.enabled && !d.open ? d.name + " (belegt)" : d.name); b->setToggleState(d.enabled, juce::dontSendNotification); b->onClick = [this, id = d.id, t = b.get()] { host.setMidiEnabled(id, t->getToggleState()); }; page.addAndMakeVisible(*b); midi.push_back(std::move(b)); }
    midiNone.setVisible(midi.empty());
    maps.clear();
    for (auto& m : host.mappings()) {
        Map x { std::make_unique<juce::Label>(), std::make_unique<juce::TextButton>("Entfernen") }; const auto path = m.path;
        const auto a = host.parameterName(path); const juce::String target = a.isNotEmpty() ? a : "(in einem anderen Projekt)"_u;
        text(*x.text, "CC " + juce::String(m.controller) + " (Kanal "_u + juce::String(m.channel) + ")  →  "_u + target); x.text->setMinimumHorizontalScale(.8f); x.text->setJustificationType(juce::Justification::centredLeft);
        x.remove->onClick = [this, path] { juce::MessageManager::callAsync([w = juce::Component::SafePointer<AudioSettings>(this), path] { if (w) w->host.unmap(path); }); }; page.addAndMakeVisible(*x.remove); maps.push_back(std::move(x));
    }
    learnShown = host.learning();
    mapHead.setText(!learnShown.empty() ? "Warte auf einen Regler am Controller …"_u : maps.empty() ? "Regler zuweisen: Rechtsklick auf einen Regler im Programm, „MIDI-Regler zuweisen“."_u : "Zugewiesene Regler"_u, juce::dontSendNotification);
    cancelLearn.setVisible(!learnShown.empty());
    layout(); tick(); repaint();
}

void AudioSettings::tick() {
    const auto i = host.info(); const auto peak = host.takeOutputPeak(); outL.set(peak[0]); outR.set(peak[1]);
    for (auto& c : channels) { int active = 0; for (int k = 0; k < c.index; k++) active += host.actual().inputs >> k & 1; c.meter->set(c.on->getToggleState() ? host.takeInputPeak(active) : 0); }
    const uint32_t seen = host.midiCount(); midiLamp.set(seen != midiSeen ? 1.f : 0.f); midiSeen = seen;
    const double load = host.load(); cpu.level = load > 0 ? (float)std::pow(10.0, (juce::jlimit(0.0, 1.0, load) - 1) * 3) : 0; cpu.repaint();   // the meter is in dB: undo that
    cpuText.setText("Rechenlast " + juce::String((int)std::lround(load * 100)) + " %", juce::dontSendNotification);
    const int drops = host.dropouts(); dropText.setText("Aussetzer: " + juce::String(drops), juce::dontSendNotification);
    const int out = i.outputLatency > 0 ? i.outputLatency : i.blockSize;
    latency.setText(!i.running ? "Keine Ausgabe."_u : "Latenz beim Spielen: " + ms(out, i.sampleRate) + (i.channels ? "\nAufnahme hin und zurück: "_u + ms(i.roundTrip(), i.sampleRate) + (i.measuredRoundTrip ? " (gemessen)" : " (laut Treiber)") : juce::String()), juce::dontSendNotification);
    juce::String h;
    if (!i.running) h = "Schließe das Gerät an oder wähle oben ein anderes."_u;
    else if (drops > 0 || load > .75) h = "Es knackst? "_u + (i.blockSize < 1024 ? "Wähle einen größeren Puffer (nächste Stufe)."_u : host.actual().type == "DirectSound" ? "Wähle oben einen anderen Treiber."_u : "Schließe andere Programme und stelle Windows auf „Höchstleistung“."_u) + (load > .75 ? " Das Projekt ist rechenintensiv: Rechenkerne auf „Automatisch“ lassen."_u : juce::String());
    else h = "Läuft ohne Aussetzer. Reagiert das Keyboard träge, wähle einen kleineren Puffer."_u + (host.typeNames().contains("Windows Audio") && host.actual().type != "ASIO" ? " Am schnellsten ist der ASIO-Treiber deines Interfaces."_u : juce::String());
    hint.setText(h, juce::dontSendNotification);
    switch (host.measureState()) {
        case AudioHost::Measure::Idle: measureText.setText(i.measuredRoundTrip ? "Gemessen: "_u + ms(i.measuredRoundTrip, i.sampleRate) : "Dafür einen Ausgang mit einem Eingang verbinden (Kabel), Lautstärke aufdrehen. Die Wiedergabe stoppt kurz."_u, juce::dontSendNotification); break;
        case AudioHost::Measure::Running: measureText.setText("Messe …"_u, juce::dontSendNotification); break;
        case AudioHost::Measure::Done: measureText.setText("Gemessen: "_u + ms(i.measuredRoundTrip, i.sampleRate) + " (" + juce::String(i.measuredRoundTrip) + " Samples). Aufnahmen werden damit ausgerichtet.", juce::dontSendNotification); break;
        case AudioHost::Measure::Failed: measureText.setText("Kein Signal erkannt. Ist der Ausgang mit dem gewählten Eingang verbunden und laut genug?"_u, juce::dontSendNotification); break;
    }
}

void AudioSettings::layout() {
    const int w = std::max(340, getWidth() - view.getScrollBarThickness()); const bool two = w >= 720; const int cw = two ? (w - 36) / 2 : w - 24;
    heads.clear(); int top = 12;
    if (status.getText().isNotEmpty()) { status.setBounds(14, top, w - 28, two ? 40 : 58); top += status.getHeight() + 4; }
    status.setVisible(status.getText().isNotEmpty());
    int x = 12, y = top, left = 0, start = 0;
    auto begin = [&](const juce::String& title) { start = y; heads.push_back({ title, { x, y, cw, 0 } }); y += 34; };
    auto end = [&] { y += 8; heads.back().area.setHeight(y - start); y += 12; };
    auto row = [&](int height) { juce::Rectangle<int> r(x + 12, y, cw - 24, height); y += height + 6; return r; };
    auto field = [&](juce::Label& l, juce::Component& c) { auto r = row(28); l.setBounds(r.removeFromLeft(92)); c.setBounds(r); };
    begin("Ausgabe"); field(lDriver, driver); field(lDevice, device); field(lOut, outPair); field(lRate, rate); field(lBuffer, buffer); latency.setBounds(row(36));
    { auto r = row(28); tone.setBounds(r.removeFromLeft(80)); r.removeFromLeft(8); automatic.setBounds(r.removeFromLeft(150)); r.removeFromLeft(8); if (panel.isVisible()) panel.setBounds(r.removeFromLeft(std::min(130, r.getWidth()))); }
    outL.setBounds(row(9)); y -= 3; outR.setBounds(row(9)); end();
    begin("Leistung"); { auto r = row(20); cpuText.setBounds(r.removeFromLeft(130)); cpu.setBounds(r.reduced(0, 4)); } { auto r = row(28); dropText.setBounds(r.removeFromLeft(130).withTrimmedTop(4)); reset.setBounds(r.removeFromLeft(110)); } hint.setBounds(row(54)); field(lWorkers, workers); end();
    left = y; if (two) { x = 24 + cw; y = top; }
    begin("Eingang"); field(lInput, input);
    for (auto& c : channels) { auto r = row(22); c.meter->setBounds(r.removeFromRight(90).reduced(0, 6)); r.removeFromRight(8); c.on->setBounds(r); y -= 4; }
    y += 4; { auto r = row(24); monitor.setBounds(r.removeFromLeft(100)); monitorLevel.setBounds(r); } monitorNote.setBounds(row(18)); { auto r = row(28); measure.setBounds(r.removeFromLeft(120)); } measureText.setBounds(row(36)); end();
    begin("MIDI"); midiLamp.setBounds(x + cw - 34, start + 12, 18, 10);
    midiNone.setBounds(row(20)); if (!midi.empty()) y -= 26;
    for (auto& b : midi) b->setBounds(row(22));
    mapHead.setBounds(row(34));
    for (auto& m : maps) { auto r = row(24); m.remove->setBounds(r.removeFromRight(84)); r.removeFromRight(6); m.text->setBounds(r); }
    if (cancelLearn.isVisible()) cancelLearn.setBounds(row(26).removeFromLeft(100));
    end();
    page.setSize(w, std::max(left, y)); page.repaint();
}
void AudioSettings::resized() { view.setBounds(getLocalBounds()); layout(); }
void AudioSettings::paint(juce::Graphics& g) { g.fillAll(col::panel); }

void AudioSettings::show(AudioHost& host) {
    if (window) { window->toFront(true); return; }
    auto* page = new AudioSettings(host);
    if (auto* d = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()) page->setSize(std::min(820, d->userBounds.toNearestInt().getWidth() - 40), std::min(std::max(300, page->contentHeight()), d->userBounds.toNearestInt().getHeight() - 80));
    juce::DialogWindow::LaunchOptions o; o.content.setOwned(page); o.dialogTitle = "Audio- und MIDI-Einstellungen"; o.dialogBackgroundColour = col::panel; o.useNativeTitleBar = true; o.resizable = true;
    window = o.launchAsync();
}
void AudioSettings::closeWindow() { if (window) delete window.getComponent(); }

AudioBanner::AudioBanner(AudioHost& h, std::function<void()> open) : host(h) {
    text.setFont(font(13)); text.setColour(juce::Label::textColourId, col::ink); text.setJustificationType(juce::Justification::centredLeft); text.setMinimumHorizontalScale(1);
    settings.onClick = std::move(open); close.onClick = [this] { dismissed = host.message(); update(); };
    for (auto* c : std::initializer_list<juce::Component*> { &text, &settings, &close }) addAndMakeVisible(c);
    host.addChangeListener(this); setAlwaysOnTop(true); update();
}
AudioBanner::~AudioBanner() { host.removeChangeListener(this); }
void AudioBanner::update() { const auto m = host.message(); text.setText(m, juce::dontSendNotification); if (m.isEmpty()) dismissed.clear(); setVisible(m.isNotEmpty() && m != dismissed); place(); repaint(); }
void AudioBanner::place() { if (auto* p = getParentComponent()) { const int w = std::min(760, p->getWidth() - 16), h = w < 560 ? 92 : 58; setBounds((p->getWidth() - w) / 2, p->getHeight() - h - 64, w, h); } }
void AudioBanner::resized() {
    auto r = getLocalBounds().reduced(10, 6); r.removeFromLeft(4);
    auto buttons = getWidth() < 560 ? r.removeFromBottom(28) : r.removeFromRight(180).withSizeKeepingCentre(180, 30);
    close.setBounds(buttons.removeFromRight(56)); buttons.removeFromRight(8); settings.setBounds(buttons.removeFromRight(112)); text.setBounds(r);
}
void AudioBanner::paint(juce::Graphics& g) {
    const auto r = getLocalBounds().toFloat(); const auto c = host.status() == AudioHost::Status::Silent ? col::acc : col::warn;
    g.setColour(col::panel2); g.fillRoundedRectangle(r, 8); g.setColour(c); g.drawRoundedRectangle(r.reduced(1), 8, 2); g.fillRoundedRectangle(6, 8, 4, r.getHeight() - 16, 2);
}
} // namespace ui
