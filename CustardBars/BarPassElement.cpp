#include "BarPassElement.hpp"
#include <hyprland/src/render/OpenGL.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include "barDeco.hpp"

using namespace Render::GL;

CCustardBarPassElement::CCustardBarPassElement(const CCustardBarPassElement::SBarData& data_) : data(data_) {
    ;
}

std::vector<UP<IPassElement>> CCustardBarPassElement::draw(Render::CRenderContext& ctx) {
    data.deco->renderPass(ctx, ctx.m_data.pMonitor.lock(), data.a, data.blurA, data.presentation);
    return {};
}

bool CCustardBarPassElement::blurs() {
    static auto PENABLEBLURGLOBAL = CConfigValue<Config::BOOL>("decoration:blur:enabled");

    CHyprColor  color = data.deco->m_bForcedBarColor.value_or(CHyprColor{static_cast<uint64_t>(g_pGlobalState->config.barColor->value())});
    color.a *= data.a;
    return g_pGlobalState->config.barBlur->value() && *PENABLEBLURGLOBAL && color.a < 1.F;
}

// Whether the blur is Hyprland's ready-made one of the wallpaper, as it is
// behind the window.
bool CCustardBarPassElement::blurIsReady(Render::CRenderContext& ctx) {
    return g_pHyprRenderer->shouldUseNewBlurOptimizations(ctx, nullptr, data.deco->m_pWindow.lock());
}

bool CCustardBarPassElement::needsLiveBlur(Render::CRenderContext& ctx) {
    return blurs() && !blurIsReady(ctx);
}

std::optional<CBox> CCustardBarPassElement::boundingBox(Render::CRenderContext& ctx) {
    // Temporary fix: expand the bar bb a bit, otherwise occlusion gets too aggressive.
    return data.deco->assignedBoxGlobal().translate(-ctx.m_data.pMonitor->m_position).expand(10);
}

bool CCustardBarPassElement::needsPrecomputeBlur(Render::CRenderContext& ctx) {
    return blurs() && blurIsReady(ctx);
}
