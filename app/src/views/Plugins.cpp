// Content of the plug-in windows; the parts live in ../plugins.
#include "../plugins/PluginView.h"
namespace ui {
std::unique_ptr<View> makePluginView(Session& s, const PluginRef& r) {
    const plug::Ctx probe(s, r); if (!probe.def || !probe.alive()) return nullptr;
    return std::make_unique<plug::PluginView>(s, r);
}
} // namespace ui
