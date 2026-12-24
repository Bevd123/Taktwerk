// Noise gate with 4 dB hysteresis; with a sidechain it chops rhythmically.
#include "tk/dynamics.h"

namespace tk {
std::unique_ptr<Effect> make_fx_gate(const ModuleDef& d) {
    using F = DynCore;
    return std::make_unique<DynEffect>(d, F::Gate, std::initializer_list<std::pair<const char*, F::Field>> {
        { "thr", F::Thr }, { "amt", F::Amt }, { "atk", F::Atk }, { "hold", F::Hold }, { "rel", F::Rel }, { "hp", F::Hp }, { "sc", F::Usc } });
}
} // namespace tk
