// Import of separated songs: .stem.mp4 / .stem.m4a (Native Instruments Stems) and sets of separate audio files. Control thread only.
#pragma once
#include "tk/engine.h"
namespace tk {
struct Mp4Track { std::string codec; double skip = 0; /* encoder delay in seconds */ std::vector<uint8_t> adts; /* AAC as an ADTS stream, empty if the codec is not AAC */ };
struct Mp4Stems { std::vector<Mp4Track> tracks; /* 0 = full mix, then the parts */ std::vector<std::pair<std::string, std::string>> names; /* name, "#rrggbb" of the parts */ };
Mp4Stems demuxStems(const std::vector<uint8_t>& file);                   // throws std::runtime_error (German message) on damaged files
bool isStemFile(std::string_view name);
/** "Song - Drums.wav", "Song - Bass.wav" -> "Drums", "Bass" */
std::vector<std::string> partNames(const std::vector<std::string>& files);

struct StemPart { std::string name, colour; Audio audio; };
using AacDecoder = std::function<Audio(const std::vector<uint8_t>& adts)>;   // supplied by the host; throws if it cannot decode
using FileDecoder = std::function<Audio(const std::string& path)>;           // default: readWav
/** one .stem file or several audio files, parts aligned at the start */
std::vector<StemPart> readStems(const std::vector<std::string>& paths, const AacDecoder& = nullptr, const FileDecoder& = nullptr);
/** copy of the project with the parts on free neighbouring tracks, each with its own insert, starting at `tick`. setTempo > 0 also changes the project tempo */
ProjectPtr addStems(const Project&, std::vector<StemPart>, double tick, double setTempo = 0);
}
