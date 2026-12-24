// Step switching on top of logic/NoteTools.h.
#pragma once
#include <algorithm>
#include "../logic/NoteTools.h"
namespace ui::rack::steps {
inline bool has(const nt::Notes& v, int i) { return std::any_of(v.begin(), v.end(), [i](const tk::PNote& n) { return nt::stepIndex(n) == i; }); }
/** switches step i on or off */
inline void put(nt::Notes& v, int i, bool on) { if (has(v, i) == on) return; if (on) { v.push_back(nt::stepNote(i)); nt::sortByTime(v); } else std::erase_if(v, [i](const tk::PNote& n) { return nt::stepIndex(n) == i; }); }
} // namespace ui::rack::steps
