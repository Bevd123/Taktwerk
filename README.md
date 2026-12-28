# Taktwerk

Eine Musik-Workstation (DAW) als natives Programm: Playlist, Channel Rack, Piano Roll, Mixer mit Crossfader, Sample-Editor, 14 Instrumente und 26 Effekte. Schwerpunkt: Songs ineinander mixen und Übergänge bauen.

- **Übergänge:** Assistent mit acht Arten (Überblenden, Bass-Tausch, Filterfahrt, Echo-Ausklang, Bremse, Backspin, Loop-Roll, Schnitt), live anhören, jederzeit änderbar
- **Songs im Takt:** Tempo, Taktraster und Tonart werden erkannt, Songs folgen dem Projekttempo mit gleicher Tonhöhe
- **Alles überblendbar:** Lautstärke, Tempo, Tonhöhe, EQ und Filter als Kurven direkt im Clip, Automation für jeden Regler
- **Zerlegen:** Stems importieren, schneiden, umbauen, grobe Trennung in Teile (Experiment)

In Entwicklung, noch keine fertige Version.

## Ausprobieren (Windows)

Unter *Actions* den neuesten Lauf von *Build* öffnen, unten *Taktwerk-Windows* herunterladen, entpacken und `Taktwerk.exe` starten. Das Programm ist nicht signiert, Windows warnt deshalb beim ersten Start. Es braucht einen Prozessor mit AVX2 (etwa ab 2013).

## Selbst bauen

    cmake -S . -B build -DTK_APP=ON
    cmake --build build --config Release --parallel

Benötigt CMake 3.22 und einen C++20-Compiler. JUCE 9 wird dabei automatisch geladen.

- `engine/` Audio-Engine ohne Abhängigkeit von JUCE
- `app/` Oberfläche mit JUCE
- `cli/` Kommandozeile zum Rendern und Messen
- `tests/` automatische Tests

## Verwendete Bibliotheken

[JUCE](https://juce.com) (eigene Lizenzbedingungen: AGPLv3 oder kommerziell), [nlohmann/json](https://github.com/nlohmann/json) (MIT), [doctest](https://github.com/doctest/doctest) (MIT), Schrift Barlow (SIL Open Font License, siehe `app/fonts/OFL.txt`).
