#include "Mixer.h"
#include "../vst/Ui.h"
#include <optional>
namespace ui::mix {
namespace {
struct Clip { bool one; std::vector<tk::PFx> fx; }; std::optional<Clip> clipboard;
const tk::ModuleDef* def(const std::string& t) { auto& m = tk::Defs::get().effects; auto i = m.find(t); return i == m.end() ? nullptr : &i->second; }
juce::String fxName(const std::string& t) { auto* d = def(t); if (d) return str(d->name); if (auto x = vst::Catalog::get().find(t)) return x->name; return str(t); }
bool valid(const Session& s, int i) { return i >= 0 && i < (int)s.p().inserts.size(); }
bool used(const Session& s, int i, int k) { return valid(s, i) && k >= 0 && k < (int)s.p().inserts[(size_t)i].fx.size() && !s.p().inserts[(size_t)i].fx[(size_t)k].type.empty(); }
tk::PFx& at(tk::Project& p, int i, int k) { auto& v = p.inserts[(size_t)i].fx; if ((int)v.size() < kSlots) v.resize(kSlots); return v[(size_t)k]; }
int freeSlot(const Session& s, int i) { const auto& v = s.p().inserts[(size_t)i].fx; for (int k = 0; k < kSlots; k++) if (k >= (int)v.size() || v[(size_t)k].type.empty()) return k; return -1; }
/** automation addresses are derived from the path: redo them after slots or inserts moved */
void resolve(tk::Project& p) { for (auto& a : p.autos) a.addr = p.resolve(a.target); }
tk::PFx clone(tk::PFx f) { if (!f.type.empty()) f.id = tk::ops::freshId("f"); return f; }
void full(Session& s) { s.toast("Alle acht Slots sind belegt."); }
}
static bool hasClipboard(bool& one) { one = clipboard && clipboard->one; return clipboard.has_value(); }
FxRef findFx(const tk::Project& p, const std::string& id) { for (size_t i = 0; i < p.inserts.size(); i++) for (size_t k = 0; k < p.inserts[i].fx.size(); k++) if (!p.inserts[i].fx[k].type.empty() && p.inserts[i].fx[k].id == id) return { (int)i, (int)k }; return {}; }
juce::String insertName(const tk::Project& p, int i) { if (i < 0 || i >= (int)p.inserts.size()) return {}; return i ? juce::String(i) + " · "_u + str(p.inserts[(size_t)i].name) : str(p.inserts[0].name); }
void select(Session& s, int i) { if (!valid(s, i) || s.ui.insert == i) return; s.ui.insert = i; s.uiChanged(); }
void toggleRoute(Session& s, int from, int to) {
    if (!valid(s, from) || !valid(s, to)) return; if (!from) return s.toast("Der Master geht direkt zum Ausgang.");
    if (s.p().inserts[(size_t)from].sends.count(to)) return s.edit("Routing entfernen", Mixer, [&](tk::Project& p) { p.inserts[(size_t)from].sends.erase(to); resolve(p); });
    if (from == to) return;
    if (!tk::ops::canRoute(s.p(), from, to)) return s.toast("Nicht möglich: „"_u + str(s.p().inserts[(size_t)to].name) + "“ führt schon zu „"_u + str(s.p().inserts[(size_t)from].name) + "“ – das gäbe eine Rückkopplung."_u);
    s.edit("Routing anlegen", Mixer, [&](tk::Project& p) { p.inserts[(size_t)from].sends[to] = .8f; resolve(p); });
}
void openFx(Session& s, int i, int k) { if (used(s, i, k)) s.openPlugin({ "", i, s.p().inserts[(size_t)i].fx[(size_t)k].id }); }
bool putFx(Session& s, int i, int k, const std::string& type, int preset, bool open) {
    const auto* d = vst::lookup(s, type); if (!d || !valid(s, i)) return false; if (k < 0) k = freeSlot(s, i); if (k < 0 || k >= kSlots) { full(s); return false; }
    auto f = tk::ops::newFx(type); if (preset >= 0 && preset < (int)d->presets.size()) tk::ops::applyPreset(f, *d, d->presets[(size_t)preset]);
    vst::syncState(s); s.edit(str(d->name) + " einfügen"_u, Mixer, [&](tk::Project& p) { at(p, i, k) = f; resolve(p); }); select(s, i); if (open) openFx(s, i, k); return true;
}
void moveSlot(Session& s, int a, int sa, int b, int sb, bool copy) {
    if ((a == b && sa == sb) || !used(s, a, sa) || !valid(s, b) || sb < 0 || sb >= kSlots) return;
    vst::syncState(s); s.edit(copy ? "Effekt kopieren" : "Effekt verschieben", Mixer, [&](tk::Project& p) {
        const tk::PFx f = at(p, a, sa);
        if (copy) at(p, b, sb) = clone(f);
        else if (a == b) { at(p, a, sa); auto& v = p.inserts[(size_t)a].fx; v.erase(v.begin() + sa); v.insert(v.begin() + sb, f); }
        else {
            const tk::PFx o = at(p, b, sb); at(p, b, sb) = f; at(p, a, sa) = o;
            auto follow = [&](const tk::PFx& x, int from, int to) { if (x.type.empty()) return; const auto pre = "mx/" + std::to_string(from) + "/fx/" + x.id + "/"; for (auto& u : p.autos) if (u.target.rfind(pre, 0) == 0) u.target = "mx/" + std::to_string(to) + u.target.substr(u.target.find("/fx/")); };
            follow(f, a, b); follow(o, b, a);
        }
        resolve(p);
    });
}
void removeSlot(Session& s, int i, int k) { if (!used(s, i, k)) return; vst::syncState(s); s.edit("Effekt entfernen", Mixer, [&](tk::Project& p) { at(p, i, k) = tk::PFx {}; resolve(p); }); }
void togglePower(Session& s, int i, int k) { if (used(s, i, k)) s.edit("Effekt an/aus", Mixer, [&](tk::Project& p) { at(p, i, k).on = !at(p, i, k).on; }); }
void loadPreset(Session& s, int i, int k, int preset) {
    if (!used(s, i, k)) return; const auto* d = tk::moduleDef(s.p().inserts[(size_t)i].fx[(size_t)k]); if (!d || preset < 0 || preset >= (int)d->presets.size()) return;
    s.edit("Preset laden", Mixer | Params, [&](tk::Project& p) { tk::ops::applyPreset(at(p, i, k), *d, d->presets[(size_t)preset]); }); s.toast("Preset „"_u + str(d->presets[(size_t)preset].name) + "“ geladen"_u);
}
void copySlot(Session& s, int i, int k) { if (!used(s, i, k)) return; vst::syncState(s); clipboard = Clip { true, { s.p().inserts[(size_t)i].fx[(size_t)k] } }; s.toast("Effekt kopiert"); }
void pasteSlot(Session& s, int i, int k) { if (!clipboard || !clipboard->one || !valid(s, i) || k < 0 || k >= kSlots) return; vst::syncState(s); s.edit("Effekt einfügen", Mixer, [&](tk::Project& p) { at(p, i, k) = clone(clipboard->fx[0]); resolve(p); }); }
void copyChain(Session& s, int i) { if (!valid(s, i)) return; vst::syncState(s); clipboard = Clip { false, s.p().inserts[(size_t)i].fx }; s.toast("Effektkette kopiert"); }
void pasteChain(Session& s, int i) {
    if (!clipboard || !valid(s, i)) return; if (clipboard->one) { const int k = freeSlot(s, i); if (k < 0) return full(s); return pasteSlot(s, i, k); }
    vst::syncState(s); s.edit("Effektkette einfügen", Mixer, [&](tk::Project& p) { auto& v = p.inserts[(size_t)i].fx; v.clear(); for (auto& f : clipboard->fx) v.push_back(clone(f)); v.resize(kSlots); resolve(p); });
}
void addInsert(Session& s) {
    if ((int)s.p().inserts.size() >= kMaxInserts) return s.toast("Mehr als " + juce::String(kMaxInserts - 1) + " Inserts gehen nicht.");
    int n = 0; s.edit("Insert hinzufügen"_u, Mixer, [&](tk::Project& p) { n = tk::ops::addInsert(p); }); select(s, n);
}
void removeInsert(Session& s, int i) {
    if (i <= 0 || !valid(s, i)) return; if (s.p().inserts.size() <= 2) return s.toast("Ein Insert muss bleiben.");
    const auto name = str(s.p().inserts[(size_t)i].name); const int cur = s.ui.insert; s.ui.insert = std::min(cur > i ? cur - 1 : cur, (int)s.p().inserts.size() - 2);
    vst::syncState(s); s.edit("Insert entfernen", Whole, [&](tk::Project& p) { tk::ops::removeInsert(p, i); });
    s.toast("„"_u + name + "“ entfernt – Strg+Z holt es zurück."_u);
}
void moveInsert(Session& s, int i, int dir) {
    const int j = i + dir; if (i <= 0 || j <= 0 || !valid(s, i) || !valid(s, j)) return; if (s.ui.insert == i) s.ui.insert = j; else if (s.ui.insert == j) s.ui.insert = i;
    s.edit("Insert verschieben", Whole, [&](tk::Project& p) { tk::ops::moveInsert(p, i, j); });
}
void mute(Session& s, int i) { if (valid(s, i)) s.edit("Stummschalten", Mixer, [&](tk::Project& p) { p.inserts[(size_t)i].mute = !p.inserts[(size_t)i].mute; }); }
void solo(Session& s, int i, bool only) { if (valid(s, i)) s.edit("Solo", Mixer, [&](tk::Project& p) { const bool v = !p.inserts[(size_t)i].solo; if (only) for (auto& m : p.inserts) m.solo = false; p.inserts[(size_t)i].solo = v; }); }
void rename(Session& s, int i, const juce::String& v) { const auto n = utf8(v.trim()); if (valid(s, i) && !n.empty() && n != s.p().inserts[(size_t)i].name) s.edit("Umbenennen", Mixer, [&](tk::Project& p) { p.inserts[(size_t)i].name = n; }); }
void setColour(Session& s, int i, const std::string& c) { if (valid(s, i)) s.edit("Farbe", Mixer, [&](tk::Project& p) { p.inserts[(size_t)i].color = c; }); }
void reset(Session& s, int i, bool all) {
    if (!valid(s, i)) return;
    s.edit(all ? "Insert zurücksetzen"_u : juce::String("Neutral stellen"), Mixer | Params, [&](tk::Project& p) {
        auto& m = p.inserts[(size_t)i]; m.vol = .8f; m.pan = 0; m.width = 1; m.eqL = m.eqM = m.eqH = 0;
        if (all) { m.mute = m.solo = false; m.fx.assign(kSlots, tk::PFx {}); m.sends.clear(); if (i) m.sends[0] = .8f; m.name = i ? "Insert " + std::to_string(i) : "Master"; m.color = i ? "#6d666b" : "#e8705f"; }
        resolve(p);
    });
}
void cycleSide(Session& s, int i) { if (i > 0 && valid(s, i)) s.edit("Crossfader-Seite", Mixer, [&](tk::Project& p) { auto& x = p.inserts[(size_t)i].xside; x = (x + 1) % 3; }); }
std::string onPath(int i) { return "mx/" + std::to_string(i) + "/on"; }
std::string fxOnPath(int i, const std::string& fxId) { return "mx/" + std::to_string(i) + "/fx/" + fxId + "/~on"; }
void routeChannel(Session& s, const std::string& id, int i) { const int c = s.channel(id); if (c >= 0 && valid(s, i) && s.p().channels[(size_t)c].insert != i) s.edit("Kanal routen", Channels | Mixer, [&](tk::Project& p) { p.channels[(size_t)c].insert = i; }); }

juce::PopupMenu effectMenu(std::function<void(std::string, int)> run) {
    static const char* order[] = { "eq", "filter", "formant", "comp", "sidechain", "gate", "pump", "limiter", "transient", "multiband", "reverb", "delay", "conv", "chorus", "flanger", "phaser", "tremolo", "ring", "pitch", "distortion", "crusher", "exciter", "vinyl", "stereo", "gain", "scope" };
    std::vector<const tk::ModuleDef*> all; for (auto* id : order) if (auto* d = def(id)) all.push_back(d); for (auto& [k, d] : tk::Defs::get().effects) if (std::find(all.begin(), all.end(), &d) == all.end()) all.push_back(&d);
    std::vector<std::pair<std::string, juce::PopupMenu>> cats;
    for (auto* d : all) {
        const auto cat = d->cat.empty() ? std::string("Weitere") : d->cat; auto c = std::find_if(cats.begin(), cats.end(), [&](auto& x) { return x.first == cat; }); if (c == cats.end()) { cats.push_back({ cat, {} }); c = cats.end() - 1; }
        juce::PopupMenu::Item it(str(d->name)); it.setAction([run, id = d->id] { run(id, -1); });
        if (!d->presets.empty()) { auto sub = std::make_unique<juce::PopupMenu>(); sub->addItem("Standard", [run, id = d->id] { run(id, -1); }); sub->addSeparator(); for (size_t n = 0; n < d->presets.size(); n++) sub->addItem(str(d->presets[n].name), [run, id = d->id, n] { run(id, (int)n); }); it.subMenu = std::move(sub); }
        c->second.addItem(std::move(it));
    }
    juce::PopupMenu m; for (auto& [n, x] : cats) m.addSubMenu(str(n), x); vst::addPluginMenu(m, false, [run](std::string t) { run(t, -1); }); return m;
}
juce::PopupMenu stripMenu(Session& s, int i, std::function<void()> renameUi) {
    if (!valid(s, i)) return {}; const auto& x = s.p().inserts[(size_t)i]; const int n = (int)s.p().inserts.size(), c = s.curChannel(); bool one; const bool clip = hasClipboard(one);
    Menu m; m.head(insertName(s.p(), i)).item("Umbenennen …"_u, std::move(renameUi), true, false, "Doppelklick").colours([&s, i](std::string col) { setColour(s, i, col); }).sep();
    juce::PopupMenu am; paramMenu(am, s, onPath(i)); m.item("Stumm", [&s, i] { mute(s, i); }, true, x.mute, "M").sub("Stumm automatisieren", am).item("Solo", [&s, i] { solo(s, i); }, true, x.solo, "S").item("Nur diesen hören"_u, [&s, i] { solo(s, i, true); }).sep();
    if (c >= 0 && s.p().channels[(size_t)c].insert != i) m.item("Kanal „"_u + str(s.p().channels[(size_t)c].name) + "“ hierher leiten"_u, [&s, i, id = s.p().channels[(size_t)c].id] { routeChannel(s, id, i); });
    m.sub("Effekt hinzufügen"_u, effectMenu([&s, i](std::string t, int p) { putFx(s, i, -1, t, p); }));
    const bool any = std::any_of(x.fx.begin(), x.fx.end(), [](const tk::PFx& f) { return !f.type.empty(); });
    m.item("Effektkette kopieren", [&s, i] { copyChain(s, i); }, any).item(clip && one ? "Effekt einfügen"_u : "Effektkette einfügen"_u, [&s, i] { pasteChain(s, i); }, clip).sep();
    m.item("Neutral (Pegel, Pan, EQ)", [&s, i] { reset(s, i, false); }).item("Alles zurücksetzen"_u, [&s, i] { reset(s, i, true); });
    if (i) { m.sep(); if (i > 1) m.item("Nach links verschieben", [&s, i] { moveInsert(s, i, -1); }); if (i < n - 1) m.item("Nach rechts verschieben", [&s, i] { moveInsert(s, i, 1); }); m.item("Insert entfernen", [&s, i] { removeInsert(s, i); }, n > 2); }
    return m.m;
}
juce::PopupMenu slotMenu(Session& s, int i, int k) {
    if (!valid(s, i) || k < 0 || k >= kSlots) return {}; bool one; hasClipboard(one); const auto place = [&s, i, k](std::string t, int p) { putFx(s, i, k, t, p); };
    if (!used(s, i, k)) { Menu m; m.head("Slot " + juce::String(k + 1)); auto fx = effectMenu(place); for (juce::PopupMenu::MenuItemIterator j(fx); j.next();) m.m.addItem(j.getItem()); if (one) m.sep().item("Einfügen"_u, [&s, i, k] { pasteSlot(s, i, k); }); return m.m; }
    const auto& f = s.p().inserts[(size_t)i].fx[(size_t)k]; const auto* d = tk::moduleDef(f); Menu m; m.head(vst::moduleName(f)).item("Öffnen"_u, [&s, i, k] { openFx(s, i, k); });
    if (d && !d->presets.empty()) { juce::PopupMenu p; for (size_t n = 0; n < d->presets.size(); n++) p.addItem(str(d->presets[n].name), [&s, i, k, n] { loadPreset(s, i, k, (int)n); }); m.sub("Presets", p); }
    m.sub("Ersetzen durch", effectMenu(place)).item("Eingeschaltet", [&s, i, k] { togglePower(s, i, k); }, true, f.on); juce::PopupMenu am; paramMenu(am, s, fxOnPath(i, f.id)); m.sub("An/Aus automatisieren", am).sep();
    m.item("Nach oben", [&s, i, k] { moveSlot(s, i, k, i, k - 1, false); }, k > 0).item("Nach unten", [&s, i, k] { moveSlot(s, i, k, i, k + 1, false); }, k < kSlots - 1).item("Kopieren", [&s, i, k] { copySlot(s, i, k); });
    if (one) m.item("Einfügen (ersetzt)"_u, [&s, i, k] { pasteSlot(s, i, k); });
    m.sep().item("Entfernen", [&s, i, k] { removeSlot(s, i, k); }, true, false, "Entf"); return m.m;
}
bool wantsDrop(const juce::var& d, bool slotRow) { return dnd::is(d, "effect") || dnd::is(d, "fxslot") || (!slotRow && dnd::is(d, "channel")); }
void drop(Session& s, const juce::var& d, int i, int k, bool copy) {
    if (dnd::is(d, "effect")) { putFx(s, i, k, utf8(dnd::id(d)), dnd::preset(d)); return; }
    if (dnd::is(d, "channel")) return routeChannel(s, utf8(dnd::id(d)), i);
    const auto from = findFx(s.p(), utf8(dnd::id(d))); if (from.insert < 0 || !valid(s, i)) return;
    if (k < 0) { if (from.insert == i) return; k = freeSlot(s, i); if (k < 0) return full(s); }
    moveSlot(s, from.insert, from.slot, i, k, copy);
}
double eqDb(float low, float mid, float high, double f, double sr) {
    auto band = [&](int type, double f0, double q, double g) {   // RBJ biquads as in WebAudio
        const double w = juce::MathConstants<double>::twoPi * f0 / sr, c = std::cos(w), sn = std::sin(w), A = std::pow(10.0, g / 40); double b0, b1, b2, a0, a1, a2;
        if (type == 0) { const double al = sn / (2 * q); b0 = 1 + al * A; b1 = -2 * c; b2 = 1 - al * A; a0 = 1 + al / A; a1 = -2 * c; a2 = 1 - al / A; }
        else { const double k = 2 * std::sqrt(A) * sn / 2 * juce::MathConstants<double>::sqrt2, e = type < 0 ? 1 : -1; b0 = A * (A + 1 - e * (A - 1) * c + k); b1 = e * 2 * A * (A - 1 - e * (A + 1) * c); b2 = A * (A + 1 - e * (A - 1) * c - k); a0 = A + 1 + e * (A - 1) * c + k; a1 = -e * 2 * (A - 1 + e * (A + 1) * c); a2 = A + 1 + e * (A - 1) * c - k; }
        const double x = juce::MathConstants<double>::twoPi * std::min(f, sr / 2) / sr, c1 = std::cos(x), s1 = std::sin(x), c2 = std::cos(2 * x), s2 = std::sin(2 * x), nr = b0 + b1 * c1 + b2 * c2, ni = b1 * s1 + b2 * s2, dr = a0 + a1 * c1 + a2 * c2, di = a1 * s1 + a2 * s2;
        return 10 * std::log10((nr * nr + ni * ni) / (dr * dr + di * di));
    };
    return (low != 0 ? band(-1, 180, 1, low) : 0) + (mid != 0 ? band(0, 1200, .7, mid) : 0) + (high != 0 ? band(1, 5500, 1, high) : 0);
}
} // namespace ui::mix
