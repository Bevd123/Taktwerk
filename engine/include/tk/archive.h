// Compact project file: the project JSON plus losslessly compressed audio in one binary file. Project::load/loadFile keep reading the old JSON files.
#pragma once
#include <functional>
#include "tk/engine.h"
namespace tk {
/** Decodes an imported file (Sample::file) exactly as the importer did. Supplied by the application; loadArchive calls it from several threads at once.
 *  Without it, or if it throws, the songs concerned are silent (their files are kept and come back with a working decoder). A decoder that shifts the audio by up to 4096 frames is corrected. */
using AudioDecoder = std::function<Audio(const std::vector<uint8_t>& file, const std::string& type)>;
void setAudioDecoder(AudioDecoder);
bool isArchive(const std::string& path);
void saveArchive(const Project&, const std::string& path, std::function<bool(double)> progress = {});   // temporary file first; unchanged samples of an existing file at path are copied, not packed again
/** opens whatever is intact: as long as one copy of the project data is readable, damaged audio becomes silence and is listed in report->lost
 *  (saving such a project over the file makes the loss permanent: warn and offer another name). Throws std::runtime_error with a readable message */
ProjectPtr loadArchive(const std::string& path, std::function<bool(double)> progress = {}, LoadReport* report = nullptr);
}
