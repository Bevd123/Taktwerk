// Contracts between the engine and its modules (instruments, effects). No JUCE here.
// Threading: constructor, prepare(), setData() may allocate and are never called while audio runs on that instance.
// Everything else runs on audio threads: no allocation, no locks, no I/O, no exceptions.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace tk {
constexpr int kMaxBlock = 128;          // render()/process() get 1..kMaxBlock frames
constexpr int kPPQ = 96, kStep = 24;

struct ParamDef {
    enum Curve { Lin, Exp, Pow };
    std::string id, name, unit;
    float min = 0, max = 1, def = 0, step = 0;
    Curve curve = Lin;
    std::vector<std::string> options;   // enum parameter: value = index
    float denorm(float n) const;        // 0..1 -> value, same maths as js/core/params.js
    float norm(float v) const;
};
struct Preset { std::string name, cat; std::vector<std::pair<int, float>> params; std::string data; };
struct ModuleDef {                      // loaded from assets/defs.json (exported from the web version)
    std::string id, name, cat, data;    // data: default JSON text
    std::vector<ParamDef> params;
    std::vector<Preset> presets;
    int index(std::string_view id) const;   // -1 if unknown
    std::vector<float> defaults() const;
};
struct Defs {
    std::unordered_map<std::string, ModuleDef> instruments, effects;
    static const Defs& get();           // throws at first use if assets are missing
};
/** directory with defs.json, samples/, demos/. $TK_ASSETS, else the compiled-in source path */
std::string assetsDir();
void setAssetsDir(std::string);

struct Sample {                         // immutable once shared
    std::string id, name, cat;
    double sampleRate = 44100;
    float bpm = 0, bars = 0;            // loops only
    std::vector<float> ch[2];           // ch[1] empty = mono
    // The untouched bytes of the imported file and its kind ("mp3", "m4a", "flac", "ogg", ...). Set them only if decoding them gives exactly ch;
    // generated or edited audio must have none. The archive stores them instead of the audio. Not part of equality or sound.
    std::shared_ptr<const std::vector<uint8_t>> file; std::string fileType;
    int frames() const { return (int)ch[0].size(); }
    const float* left() const { return ch[0].data(); }
    const float* right() const { return ch[1].empty() ? ch[0].data() : ch[1].data(); }
    double seconds() const { return frames() / sampleRate; }
};
using SamplePtr = std::shared_ptr<const Sample>;
struct SampleBank { virtual ~SampleBank() = default; virtual SamplePtr get(std::string_view id) const = 0; };
/** built-in samples from assets/samples (loaded once) */
const SampleBank& builtinSamples();

struct Note { int64_t id = 0; float key = 60, vel = .8f, pan = 0, fine = 0; };  // fine in cents

class Instrument {
public:
    explicit Instrument(const ModuleDef& d) : def(d), v(d.defaults()) {}
    virtual ~Instrument() = default;
    const ModuleDef& def;
    virtual void prepare(double sampleRate) = 0;                         // resets everything
    virtual void setData(std::string_view json, const SampleBank&) {}
    /** immediate = true while loading (jump); otherwise glide click-free (about 10 ms) */
    virtual void setParam(int index, float value, bool immediate) { v[(size_t)index] = value; }
    virtual void setTempo(double bpm) {}
    virtual void transport(bool playing, double tick) {}                 // start, stop, loop wrap, seek (plug-ins)
    virtual int latency() const { return 0; }                            // frames (plug-ins; built-in instruments have none)
    virtual void setOffline(bool) {}
    /** after all parameters were loaded with immediate = true, before audio starts: finish expensive preparation here (may allocate) */
    virtual void settle() {}
    // events take effect at the first frame of the next render(); the engine splits blocks at events
    virtual void noteOn(const Note&) = 0;
    virtual void noteOff(int64_t id) = 0;                                // unknown ids are ignored
    virtual void kill(int64_t id) = 0;                                   // about 5 ms fade; id < 0 = all voices
    virtual void slide(float key, double seconds) {}                     // bends all held voices to key
    virtual void setPitch(float cents) {}                                // channel + master pitch, affects sounding voices
    /** ADDS n frames to l/r */
    virtual void render(float* l, float* r, int n) = 0;
    virtual bool active() const = 0;                                     // false = render() may be skipped
protected:
    std::vector<float> v;                                                // current parameter targets
    int p(std::string_view id) const { return def.index(id); }
};

class Effect {
public:
    explicit Effect(const ModuleDef& d) : def(d), v(d.defaults()) {}
    virtual ~Effect() = default;
    const ModuleDef& def;
    virtual void prepare(double sampleRate) = 0;
    virtual void setData(std::string_view json, const SampleBank&) {}
    virtual void setParam(int index, float value, bool immediate) { v[(size_t)index] = value; }
    virtual void setTempo(double bpm) {}
    virtual void transport(bool playing, double tick) {}                 // start, stop, loop wrap, seek
    /** newest n frames for displays, any thread; returns the number delivered (only 'scope') */
    virtual int readScope(float* l, float* r, int n) const { return 0; }
    /** current gain reduction in dB (<= 0) of dynamics effects, for meters; written by the audio thread (relaxed atomic) */
    virtual float gainReduction() const { return 0; }
    /** in place; sl/sr = sidechain input or nullptr */
    virtual void process(float* l, float* r, int n, const float* sl, const float* sr) = 0;
    /** after all parameters were loaded with immediate = true, before audio starts: finish expensive preparation here (may allocate) */
    virtual void settle() {}
    /** offline rendering: work that normally moves to a background thread runs synchronously, so results are deterministic (may allocate and block) */
    virtual void setOffline(bool) {}
    virtual int latency() const { return 0; }                            // frames
    virtual double tail() const { return .5; }                           // seconds until silence after input stops
protected:
    std::vector<float> v;
    int p(std::string_view id) const { return def.index(id); }
};

std::unique_ptr<Instrument> makeInstrument(std::string_view id);         // nullptr if unknown
std::unique_ptr<Effect> makeEffect(std::string_view id);
} // namespace tk
