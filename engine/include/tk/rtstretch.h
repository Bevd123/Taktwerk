// Realtime time-stretching and pitch-shifting with random access to the source: speed and pitch may change on every call, without clicks.
#pragma once
#include "tk/api.h"
namespace tk {
class RtStretch {
public:
    RtStretch(); ~RtStretch(); RtStretch(RtStretch&&) noexcept; RtStretch& operator=(RtStretch&&) noexcept;
    void prepare(double sampleRate);                                    // allocates everything
    void reset(const Sample*, double sourceSec);                        // realtime safe; the first output frame is the source at sourceSec, transient intact. The sample must outlive the use
    /** adds nothing, overwrites l and r. speed = source seconds per second (0 = held sound, negative = backwards), pitch = frequency factor. speed == pitch is plain resampling and sounds like it */
    void process(float* l, float* r, int n, double speed, double pitch);
    double position() const;                                            // source seconds of the next output frame
    struct Impl; private: std::unique_ptr<Impl> i;
};
}
