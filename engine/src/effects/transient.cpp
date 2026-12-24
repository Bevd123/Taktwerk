// Transient shaper: level independent attack/sustain gain from three envelope followers.
#include "tk/dynamics.h"

namespace tk {
std::unique_ptr<Effect> make_fx_transient(const ModuleDef& d) {
    using F = DynCore;
    return std::make_unique<DynEffect>(d, F::Transient, std::initializer_list<std::pair<const char*, F::Field>> {
        { "attack", F::Amt }, { "sustain", F::Ratio2 }, { "spd", F::Spd }, { "out", F::Makeup }, { "mix", F::Mix } });
}
} // namespace tk
