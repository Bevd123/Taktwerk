// tk: command line front end of the engine (render, bench, info, compare). Messages are German like the app.
#include "tk/engine.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <stdexcept>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#endif

using namespace tk;
namespace {
enum Exit { Ok = 0, Differs = 1, Usage = 2, Failed = 3 };
struct UsageError : std::runtime_error { using std::runtime_error::runtime_error; };

constexpr const char* kHelp =
    "Aufruf:\n"
    "  tk render projekt.json aus.wav [--bits 16|24|32] [--rate 44100] [--workers N]\n"
    "            [--range a:b] [--pattern n] [--tail s] [--normalize]\n"
    "  tk bench projekt.json [--workers N]\n"
    "  tk info projekt.json\n"
    "  tk compare a.wav b.wav\n"
    "\n"
    "  --range a:b   Takte a bis b (ab 1 gezählt, beide eingeschlossen)\n"
    "  --pattern n   nur Pattern n (ab 1 gezählt) statt des Songs\n"
    "  --tail s      Ausklang in Sekunden (Vorgabe 2)\n"
    "  --workers N   Zahl der Hilfs-Threads, 0 = ein Thread; bei bench die höchste Zahl\n"
    "\n"
    "Rückgabewerte: 0 ok, 1 Dateien weichen ab (compare), 2 falscher Aufruf, 3 Fehler\n";

struct Args {
    std::vector<std::string> files; std::map<std::string, std::string> opt;
    double number(const std::string& name, double def, double lo, double hi) const {
        const auto i = opt.find(name); if (i == opt.end()) return def;
        char* end = nullptr; const double v = std::strtod(i->second.c_str(), &end);
        if (end == i->second.c_str() || *end || !(v >= lo && v <= hi)) throw UsageError("Ungültiger Wert für " + name + ": " + i->second + " (erlaubt " + std::to_string((long)lo) + " bis " + std::to_string((long)hi) + ")");
        return v;
    }
    int integer(const std::string& name, int def, int lo, int hi) const {
        const double v = number(name, def, lo, hi); if (v != std::floor(v)) throw UsageError(name + " braucht eine ganze Zahl."); return (int)v;
    }
};

Args parse(int argc, char** argv, std::initializer_list<const char*> values, std::initializer_list<const char*> flags, size_t files) {
    Args a;
    for (int i = 2; i < argc; i++) {
        const std::string s = argv[i];
        auto in = [&](std::initializer_list<const char*> l) { for (const char* x : l) if (s == x) return true; return false; };
        if (in(values)) { if (i + 1 >= argc) throw UsageError("Nach " + s + " fehlt der Wert."); a.opt[s] = argv[++i]; }
        else if (in(flags)) a.opt[s] = "1";
        else if (s.rfind("--", 0) == 0) throw UsageError("Unbekannte Option: " + s);
        else a.files.push_back(s);
    }
    if (a.files.size() != files) throw UsageError(std::string(argv[1]) + " braucht genau " + std::to_string(files) + (files == 1 ? " Datei." : " Dateien."));
    return a;
}

ProjectPtr load(const std::string& path) {
    if (!std::filesystem::is_regular_file(path)) throw std::runtime_error("Datei fehlt: " + path);
    return Project::loadFile(path);
}

double songSeconds(ProjectPtr p, double from, double to) {
    Sequencer s; s.prepare(44100); s.setProject(p); s.setMode(Sequencer::Song, 0);
    return s.seconds(from, to);
}

float peakOf(const Audio& a) { float p = 0; for (auto* c : { &a.l, &a.r }) for (float x : *c) p = std::max(p, std::abs(x)); return p; }

int render(const Args& a) {
    const auto p = load(a.files[0]);
    RenderOptions o;
    const int bits = a.integer("--bits", 24, 16, 32); if (bits != 16 && bits != 24 && bits != 32) throw UsageError("--bits kennt nur 16, 24 oder 32.");
    o.sampleRate = a.integer("--rate", 44100, 8000, 192000); o.workers = a.integer("--workers", -1, 0, 64); o.tail = a.number("--tail", 2, 0, 600);
    if (a.opt.count("--pattern")) {
        if (p->patterns.empty()) throw std::runtime_error("Das Projekt hat kein Pattern.");
        o.pattern = a.integer("--pattern", 1, 1, (int)p->patterns.size()) - 1;
    } else if (p->songLen() <= 0) throw std::runtime_error("Der Song ist leer. Mit --pattern n lässt sich ein Pattern rendern.");
    if (const auto r = a.opt.find("--range"); r != a.opt.end()) {
        int from = 0, to = 0; char rest = 0;
        if (std::sscanf(r->second.c_str(), "%d:%d%c", &from, &to, &rest) != 2 || from < 1 || to < from || to > 100000) throw UsageError("--range erwartet Takte als a:b mit 1 <= a <= b, nicht: " + r->second);
        o.from = (from - 1) * p->barTicks(); o.to = to * p->barTicks();
    }
    const auto t0 = std::chrono::steady_clock::now();
    Audio out = renderOffline(p, o);
    const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), seconds = (double)out.l.size() / out.sampleRate;
    float peak = peakOf(out);
    if (a.opt.count("--normalize") && peak > 1e-7f) { const float g = .985f / peak; for (auto* c : { &out.l, &out.r }) for (float& x : *c) x *= g; peak = .985f; }
    writeWav(a.files[1], out, bits);
    std::printf("%s geschrieben: %.2f s, %d Hz, %d Bit, Spitze %.1f dBFS, gerendert in %.2f s (%.1f-fache Echtzeit)\n", a.files[1].c_str(), seconds, (int)out.sampleRate, bits, toDb(peak), took, took > 0 ? seconds / took : 0);
    if (bits != 32 && peak > 1) std::fprintf(stderr, "Warnung: Das Signal übersteuert und wurde begrenzt. --normalize oder --bits 32 verwenden.\n");
    return Ok;
}

int bench(const Args& a) {
    const auto p = load(a.files[0]);
    if (p->songLen() <= 0) throw std::runtime_error("Der Song ist leer, es gibt nichts zu messen.");
    const int most = a.integer("--workers", clampv((int)std::thread::hardware_concurrency() - 1, 0, 7), 0, 64);
    constexpr double sr = 44100; const double seconds = songSeconds(p, 0, p->songLen()), budget = kMaxBlock / sr * 1000;
    const long blocks = std::max(1L, (long)std::ceil(seconds * sr / kMaxBlock));
    std::printf("%s: %.1f s bei 44100 Hz, Blöcke zu %d Frames (%.2f ms)\n", a.files[0].c_str(), seconds, kMaxBlock, budget);
    std::printf("Worker  Echtzeitfaktor  CPU %% Echtzeit  schlechtester Block\n");
    for (int w = 0; w <= most; w++) {
        Engine e(sr, w); e.setProject(p); e.setMode(Sequencer::Song); e.setLoop(false); e.play();
        float l[kMaxBlock], r[kMaxBlock]; double total = 0, worst = 0;
        for (long k = 0; k < blocks; k++) {
            const auto t0 = std::chrono::steady_clock::now(); e.process(l, r, kMaxBlock);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); total += ms; worst = std::max(worst, ms);
        }
        const double audio = (double)blocks * budget;
        std::printf("%6d  %14.1f  %14.1f  %8.2f ms (%3.0f %%)\n", w, audio / std::max(total, 1e-9), 100 * total / audio, worst, 100 * worst / budget);
    }
    return Ok;
}

int info(const Args& a) {
    const auto p = load(a.files[0]); const auto& defs = Defs::get();
    auto name = [](const auto& map, const std::string& id) { const auto i = map.find(id); return i == map.end() ? id + " (unbekannt)" : i->second.name; };
    const double len = p->songLen();
    std::printf("Titel:       %s\nTempo:       %g BPM, Takt %d/%d, Swing %g\n", p->title.c_str(), p->tempo, p->sigN, p->sigD, (double)p->swing);
    std::printf("Songlänge:   %.1f Takte, %.1f s\n", len / p->barTicks(), len > 0 ? songSeconds(p, 0, len) : 0.0);
    std::printf("Inhalt:      %zu Kanäle, %zu Patterns, %zu Clips, %zu Automationen, %zu eigene Samples\n\nKanäle:\n", p->channels.size(), p->patterns.size(), p->clips.size(), p->autos.size(), p->samples.size());
    for (size_t i = 0; i < p->channels.size(); i++) { const auto& c = p->channels[i]; std::printf("  %2zu  %-24s %-20s Mixer %d%s\n", i + 1, c.name.c_str(), name(defs.instruments, c.type).c_str(), c.insert, c.mute ? "  (stumm)" : ""); }
    std::printf("\nPatterns:\n");
    for (size_t i = 0; i < p->patterns.size(); i++) { const auto& q = p->patterns[i]; size_t notes = 0; for (const auto& n : q.notes) notes += n.size(); std::printf("  %2zu  %-24s %.1f Takte, %zu Noten\n", i + 1, q.name.c_str(), p->patLen(q) / p->barTicks(), notes); }
    std::printf("\nEffekte:\n");
    for (size_t i = 0; i < p->inserts.size(); i++) {
        const auto& s = p->inserts[i]; std::string fx;
        for (const auto& f : s.fx) if (!f.type.empty()) fx += (fx.empty() ? "" : ", ") + name(defs.effects, f.type) + (f.on ? "" : " (aus)");
        if (!fx.empty()) std::printf("  %2zu  %-24s %s\n", i, s.name.c_str(), fx.c_str());
    }
    return Ok;
}

/* ---------- compare ---------- */
constexpr int kBands = 27;   // third octaves from 40 Hz
std::vector<double> bands(const Audio& x, size_t a, size_t b) {
    constexpr size_t N = 4096; static const Fft fft(N); std::vector<std::complex<float>> z(N); std::vector<double> o(kBands, 0);
    for (const auto* c : { &x.l, &x.r }) for (size_t s = a; s < b; s += N / 2) {
        for (size_t i = 0; i < N; i++) z[i] = s + i < b ? (*c)[s + i] * (.5f - .5f * std::cos(k2Pi * (float)i / N)) : 0.f;
        fft.forward(z.data());
        for (size_t k = 1; k < N / 2; k++) { const int q = (int)std::floor(3 * std::log2((double)k * x.sampleRate / N / 40)); if (q >= 0 && q < kBands) o[(size_t)q] += std::norm(z[k]); }
    }
    return o;
}
struct Level { double rms, peak; };
Level level(const Audio& x, size_t a, size_t b) {
    double e = 0; float p = 0; for (size_t i = a; i < b; i++) { e += (double)x.l[i] * x.l[i] + (double)x.r[i] * x.r[i]; p = std::max({ p, std::abs(x.l[i]), std::abs(x.r[i]) }); }
    return { 10 * std::log10(e / (2.0 * (double)(b - a)) + 1e-12), (double)toDb(p) };
}
/** mean level difference of the bands in dB, weighted by how loud each band is in a; the overall gain is left out */
double spectrumDiff(const Audio& a, const Audio& b, size_t from, size_t to, double gain) {
    const auto x = bands(a, from, to), y = bands(b, from, to); double mx = 1e-12, s = 0, w = 0;
    for (double v : x) mx = std::max(mx, v);
    for (size_t i = 0; i < kBands; i++) { const double g = 10 * std::log10((x[i] + mx * 1e-5) / mx) + 45; if (g <= 0) continue; s += g * std::abs(10 * std::log10((y[i] + mx * 1e-5) / (x[i] + mx * 1e-5)) - gain); w += g; }
    return s / std::max(w, 1e-9);
}

int compare(const Args& a) {
    const Audio x = readWav(a.files[0]), y = readWav(a.files[1]);
    if (x.sampleRate != y.sampleRate) throw std::runtime_error("Die Abtastraten sind verschieden: " + std::to_string((int)x.sampleRate) + " und " + std::to_string((int)y.sampleRate) + " Hz.");
    const size_t n = std::min(x.l.size(), y.l.size()), window = (size_t)(4 * x.sampleRate); if (!n) throw std::runtime_error("Eine Datei enthält kein Audio.");
    std::printf("Länge A %.2f s, B %.2f s\n", (double)x.l.size() / x.sampleRate, (double)y.l.size() / y.sampleRate);
    std::printf("Zeit        RMS A    RMS B     Diff  Spitze A Spitze B  Spektrum\n");
    bool differs = std::abs((double)x.l.size() - (double)y.l.size()) > x.sampleRate;
    auto row = [&](const char* label, size_t from, size_t to) {
        const Level p = level(x, from, to), q = level(y, from, to); const bool silent = p.rms < -70 && q.rms < -70;
        const double diff = silent ? 0 : q.rms - p.rms, spec = silent ? 0 : spectrumDiff(x, y, from, to, diff);
        const bool bad = !silent && (std::abs(diff) > 1.5 || std::abs(q.peak - p.peak) > 3.5 || spec > 2.5); differs |= bad;
        std::printf("%-9s %7.1f  %7.1f  %+7.1f  %7.1f  %7.1f  %8.1f%s\n", label, p.rms, q.rms, diff, p.peak, q.peak, spec, bad ? "  <" : "");
    };
    for (size_t at = 0; at < n; at += window) { char label[32]; std::snprintf(label, sizeof label, "%zu-%.0f s", at / window * 4, std::ceil((double)std::min(n, at + window) / x.sampleRate)); row(label, at, std::min(n, at + window)); }
    row("gesamt", 0, n);
    std::printf("%s\n", differs ? "Abweichung: mit < markierte Fenster oder die Länge liegen außerhalb der Toleranz." : "Innerhalb der Toleranz.");
    return differs ? Differs : Ok;
}
} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    const std::string cmd = argc > 1 ? argv[1] : "";
    try {
        if (cmd == "render") return render(parse(argc, argv, { "--bits", "--rate", "--workers", "--range", "--pattern", "--tail" }, { "--normalize" }, 2));
        if (cmd == "bench") return bench(parse(argc, argv, { "--workers" }, {}, 1));
        if (cmd == "info") return info(parse(argc, argv, {}, {}, 1));
        if (cmd == "compare") return compare(parse(argc, argv, {}, {}, 2));
        if (cmd == "help" || cmd == "--help" || cmd == "-h") { std::fputs(kHelp, stdout); return Ok; }
        throw UsageError(cmd.empty() ? "Kein Befehl angegeben." : "Unbekannter Befehl: " + cmd);
    } catch (const UsageError& e) {
        std::fprintf(stderr, "Fehler: %s\n\n%s", e.what(), kHelp); return Usage;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Fehler: %s\n", e.what()); return Failed;
    }
}
