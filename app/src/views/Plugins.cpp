// Content of the plug-in windows; the parts live in ../plugins.
#include "../plugins/PluginView.h"
#include "../vst/Ui.h"
namespace ui {
std::unique_ptr<View> makePluginView(Session& s, const PluginRef& r) {
    const int c = s.channel(r.channel);
    if (c >= 0 && vst::isExternal(s.p().channels[(size_t)c].type)) return vst::makeView(s, r);
    if (r.insert >= 0 && r.insert < (int)s.p().inserts.size()) for (auto& f : s.p().inserts[(size_t)r.insert].fx) if (f.id == r.fx && vst::isExternal(f.type)) return vst::makeView(s, r);
    const plug::Ctx probe(s, r); if (!probe.def || !probe.alive()) return nullptr;
    return std::make_unique<plug::PluginView>(s, r);
}
} // namespace ui
