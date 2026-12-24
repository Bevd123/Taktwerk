#include "Theory.h"
#include <algorithm>
#include <set>
#include "NoteTools.h"

namespace ui::theory {
static int mod(int a, int n) { return ((a % n) + n) % n; }
static int floorDiv(int a, int n) { return (a - mod(a, n)) / n; }

const std::vector<Scale>& scales() {
    static const std::vector<Scale> v {
        { "major", "Dur", { 0, 2, 4, 5, 7, 9, 11 } }, { "minor", "Moll (natürlich)", { 0, 2, 3, 5, 7, 8, 10 } }, { "harmMinor", "Moll (harmonisch)", { 0, 2, 3, 5, 7, 8, 11 } }, { "melMinor", "Moll (melodisch)", { 0, 2, 3, 5, 7, 9, 11 } },
        { "dorian", "Dorisch", { 0, 2, 3, 5, 7, 9, 10 } }, { "phrygian", "Phrygisch", { 0, 1, 3, 5, 7, 8, 10 } }, { "phrygDom", "Phrygisch-dominant", { 0, 1, 4, 5, 7, 8, 10 } }, { "lydian", "Lydisch", { 0, 2, 4, 6, 7, 9, 11 } },
        { "mixolydian", "Mixolydisch", { 0, 2, 4, 5, 7, 9, 10 } }, { "locrian", "Lokrisch", { 0, 1, 3, 5, 6, 8, 10 } }, { "pentMajor", "Pentatonik Dur", { 0, 2, 4, 7, 9 } }, { "pentMinor", "Pentatonik Moll", { 0, 3, 5, 7, 10 } },
        { "blues", "Blues", { 0, 3, 5, 6, 7, 10 } }, { "bluesMajor", "Blues Dur", { 0, 2, 3, 4, 7, 9 } }, { "hungarian", "Ungarisch Moll", { 0, 2, 3, 6, 7, 8, 11 } }, { "doubleHarm", "Doppelt harmonisch", { 0, 1, 4, 5, 7, 8, 11 } },
        { "neapolitan", "Neapolitanisch Moll", { 0, 1, 3, 5, 7, 8, 11 } }, { "hirajoshi", "Hirajoshi", { 0, 2, 3, 7, 8 } }, { "insen", "In-Sen", { 0, 1, 5, 7, 10 } }, { "wholeTone", "Ganzton", { 0, 2, 4, 6, 8, 10 } },
        { "diminished", "Halbton-Ganzton", { 0, 1, 3, 4, 6, 7, 9, 10 } }, { "chromatic", "Chromatisch", { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 } } };
    return v;
}
const std::vector<Chord>& chords() {
    static const std::vector<Chord> v {
        { "maj", "Dur", "", { 0, 4, 7 }, 0 }, { "min", "Moll", "m", { 0, 3, 7 }, 0 }, { "dim", "Vermindert", "dim", { 0, 3, 6 }, 0 }, { "aug", "Übermäßig", "aug", { 0, 4, 8 }, 0 }, { "sus2", "Sus2", "sus2", { 0, 2, 7 }, 0 }, { "sus4", "Sus4", "sus4", { 0, 5, 7 }, 0 }, { "pow", "Power-Chord", "5", { 0, 7, 12 }, 0 },
        { "6", "Sexte", "6", { 0, 4, 7, 9 }, 1 }, { "m6", "Moll 6", "m6", { 0, 3, 7, 9 }, 1 }, { "7", "Dominant 7", "7", { 0, 4, 7, 10 }, 1 }, { "maj7", "Major 7", "maj7", { 0, 4, 7, 11 }, 1 }, { "min7", "Moll 7", "m7", { 0, 3, 7, 10 }, 1 }, { "mmaj7", "Moll Major 7", "mM7", { 0, 3, 7, 11 }, 1 }, { "dim7", "Vermindert 7", "dim7", { 0, 3, 6, 9 }, 1 }, { "m7b5", "Halbvermindert", "m7b5", { 0, 3, 6, 10 }, 1 },
        { "add9", "Add9", "add9", { 0, 4, 7, 14 }, 2 }, { "madd9", "Moll add9", "madd9", { 0, 3, 7, 14 }, 2 }, { "9", "Dominant 9", "9", { 0, 4, 7, 10, 14 }, 2 }, { "maj9", "Major 9", "maj9", { 0, 4, 7, 11, 14 }, 2 }, { "min9", "Moll 9", "m9", { 0, 3, 7, 10, 14 }, 2 }, { "11", "Dominant 11", "11", { 0, 4, 7, 10, 14, 17 }, 2 }, { "min11", "Moll 11", "m11", { 0, 3, 7, 10, 14, 17 }, 2 }, { "13", "Dominant 13", "13", { 0, 4, 7, 10, 14, 21 }, 2 } };
    return v;
}
const Scale* scale(const std::string& id) { for (auto& s : scales()) if (id == s.id) return &s; return nullptr; }
const Chord* chord(const std::string& id) { for (auto& c : chords()) if (id == c.id) return &c; return nullptr; }
std::vector<int> invertIv(std::vector<int> a, int n) {
    std::sort(a.begin(), a.end());
    for (int i = 0; i < n && !a.empty(); i++) { int x = a.front(); a.erase(a.begin()); do x += 12; while (std::find(a.begin(), a.end(), x) != a.end()); a.push_back(x); std::sort(a.begin(), a.end()); }
    return a;
}
bool inScale(int k, int root, const std::vector<int>& steps) { return std::find(steps.begin(), steps.end(), mod(k - root, 12)) != steps.end(); }
int snapKey(int k, int root, const std::vector<int>& steps, int dir) {
    if (steps.empty()) return k;
    for (int i = 0; i < 12; i++) for (int s : { dir > 0 ? i : -i, dir > 0 ? -i : i }) { const int x = k + s; if (x >= 0 && x <= 127 && inScale(x, root, steps)) return x; }
    return k;
}
int degreeKey(int deg, int root, const std::vector<int>& steps, int oct) { const int n = (int)steps.size(); return oct * 12 + root + floorDiv(deg, n) * 12 + steps[(size_t)mod(deg, n)]; }
Degree keyDegree(int k, int root, const std::vector<int>& steps, int oct) {
    const int s = snapKey(k, root, steps), r = s - oct * 12 - root; const auto i = std::find(steps.begin(), steps.end(), mod(r, 12));
    return { floorDiv(r, 12) * (int)steps.size() + (i == steps.end() ? -1 : (int)(i - steps.begin())), k - s };
}
int moveDegrees(int k, int n, int root, const std::vector<int>& steps) { const auto d = keyDegree(k, root, steps); return degreeKey(d.deg + n, root, steps) + d.off; }
std::string chordName(const std::vector<int>& keys) {
    std::vector<int> pcs; for (int k : keys) if (std::find(pcs.begin(), pcs.end(), mod(k, 12)) == pcs.end()) pcs.push_back(mod(k, 12));
    if (pcs.size() < 3) return {};
    const int low = mod(*std::min_element(keys.begin(), keys.end()), 12); std::vector<int> roots { low }; for (int p : pcs) if (p != low) roots.push_back(p);
    for (int r : roots) for (auto& c : chords()) {
        std::set<int> q; for (int i : c.iv) q.insert(mod(i + r, 12));
        if (q.size() == pcs.size() && std::all_of(pcs.begin(), pcs.end(), [&](int p) { return q.count(p) > 0; })) { std::string n = std::string(nt::noteClass(r)) + c.sym; if (r != low) n += std::string("/") + nt::noteClass(low); return n; }
    }
    return {};
}
} // namespace ui::theory
