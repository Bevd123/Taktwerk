// Compressor with soft knee, parallel mix and external sidechain.
#include "tk/dynamics.h"

namespace tk {
std::unique_ptr<Effect> make_fx_comp(const ModuleDef& d) {
    using F = DynCore;
    return std::make_unique<DynEffect>(d, F::Compressor, std::initializer_list<std::pair<const char*, F::Field>> {
        { "thr", F::Thr }, { "ratio", F::Ratio }, { "atk", F::Atk }, { "rel", F::Rel }, { "knee", F::Knee }, { "makeup", F::Makeup }, { "mix", F::Mix }, { "hp", F::Hp }, { "sc", F::Usc } });
}
} // namespace tk
