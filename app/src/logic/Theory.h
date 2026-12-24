// Scales, chords and key arithmetic (port of js/core/theory.js). Keys are MIDI numbers, roots are pitch classes 0..11. Names are UTF-8.
#pragma once
#include <string>
#include <vector>

namespace ui::theory {
struct Scale { const char* id; const char* name; std::vector<int> steps; };
struct Chord { const char* id; const char* name; const char* sym; std::vector<int> iv; int group; };   // group: 0 Dreiklänge, 1 Vierklänge, 2 Erweitert
const std::vector<Scale>& scales();
const std::vector<Chord>& chords();
const Scale* scale(const std::string& id);
const Chord* chord(const std::string& id);
std::vector<int> invertIv(std::vector<int> iv, int n);                              // the lowest n notes move up an octave
bool inScale(int key, int root, const std::vector<int>& steps);
int snapKey(int key, int root, const std::vector<int>& steps, int dir = 0);          // nearest scale key; ties go down unless dir > 0
int degreeKey(int degree, int root, const std::vector<int>& steps, int oct = 5);
struct Degree { int deg, off; };
Degree keyDegree(int key, int root, const std::vector<int>& steps, int oct = 5);
int moveDegrees(int key, int n, int root, const std::vector<int>& steps);            // keeps a chromatic offset
std::string chordName(const std::vector<int>& keys);                                 // "Cm7", or ""
} // namespace ui::theory
