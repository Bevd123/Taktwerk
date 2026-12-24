// Ducker: always listens to the sidechain input; 'sc' only tells the engine which insert to route there.
#include "tk/dynamics.h"

namespace tk {
namespace {
struct Ducker : DynEffect {
    explicit Ducker(const ModuleDef& d) : DynEffect(d, DynCore::Ducker, {
        { "amt", DynCore::Amt }, { "thr", DynCore::Thr }, { "atk", DynCore::Atk }, { "hold", DynCore::Hold }, { "rel", DynCore::Rel }, { "hp", DynCore::Hp }, { "mix", DynCore::Mix } }) {
        core.set(DynCore::Usc, 1, true);
    }
};
}
std::unique_ptr<Effect> make_fx_sidechain(const ModuleDef& d) { return std::make_unique<Ducker>(d); }
} // namespace tk
