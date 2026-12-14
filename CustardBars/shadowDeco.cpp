#include "shadowDeco.hpp"
#include "barDeco.hpp"

#include <hyprland/src/Compositor.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/view/window/WindowPresentation.hpp>
#include <hyprland/src/managers/fullscreen/FullscreenController.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/render/OpenGL.hpp>
#include <hyprland/src/render/decorations/DecorationPositioner.hpp>

using namespace Render::GL;

CCustardShadow::CCustardShadow(PHLWINDOW window, WP<CCustardBar> bar) : IHyprWindowDecoration(window), m_window(window), m_bar(bar) {
    ;
}

int CCustardShadow::offset() {
    const auto OFFSET = g_pGlobalState->config.windowShadowOffset->value();
    const auto WINDOW = m_window.lock();
    if (OFFSET <= 0 || !WINDOW || !m_bar || !m_bar->shown())
        return 0;
    if (!WINDOW->m_ruleApplicator->decorate().valueOrDefault() || Fullscreen::controller()->isFullscreen(WINDOW))
        return 0;
    return OFFSET;
}

SDecorationPositioningInfo CCustardShadow::getPositioningInfo() {
    m_reportedOffset = offset();

    SDecorationPositioningInfo info;
    info.policy         = DECORATION_POSITION_ABSOLUTE;
    info.edges          = DECORATION_EDGE_BOTTOM | DECORATION_EDGE_RIGHT;
    info.desiredExtents = {{0, 0}, {sc<double>(m_reportedOffset), sc<double>(m_reportedOffset)}};
    return info;
}

void CCustardShadow::onPositioningReply(const SDecorationPositioningReply& reply) {
    ;
}

void CCustardShadow::draw(Render::CRenderContext& ctx, PHLMONITOR pMonitor, const float& a, const Render::SWindowRenderPresentation& presentation) {
    const int OFFSET = offset();
    if (OFFSET != m_reportedOffset)
        g_pDecorationPositioner->repositionDeco(this);
    if (OFFSET <= 0)
        return;

    const auto WINDOW = m_window.lock();
    CBox       box    = g_pDecorationPositioner->getBoxWithIncludedDecos(WINDOW);
    box.translate(-pMonitor->m_position + presentation.workspaceOffset + presentation.floatingOffset);

    CCustardShadowPassElement::SData data;
    data.deco         = this;
    data.a            = a;
    data.presentation = presentation;
    data.box          = box.copy().translate({sc<double>(OFFSET), sc<double>(OFFSET)});
    Render::IHyprRenderer::addPassElement(ctx, makeUnique<CCustardShadowPassElement>(data));
}

void CCustardShadow::renderPass(Render::CRenderContext& ctx, PHLMONITOR pMonitor, float a, const Render::SWindowRenderPresentation& presentation) {
    const auto WINDOW = m_window.lock();
    const int  OFFSET = offset();
    if (!WINDOW || OFFSET <= 0)
        return;

    const float SCALE = pMonitor->m_scale;
    CBox        box   = g_pDecorationPositioner->getBoxWithIncludedDecos(WINDOW);
    box.translate(-pMonitor->m_position + presentation.workspaceOffset + presentation.floatingOffset);

    CBox       shadow = box.copy().translate({sc<double>(OFFSET), sc<double>(OFFSET)}).scale(SCALE).round();
    CBox       cutout = box.copy().scale(SCALE).round();

    const auto ROUNDING = WINDOW->presentation().rounding() + WINDOW->presentation().borderSize();
    const int  ROUND    = ROUNDING > 0 ? std::round(ROUNDING * SCALE) : 0;
    const auto POWER    = WINDOW->presentation().roundingPower();

    CHyprColor color = CHyprColor{sc<uint64_t>(g_pGlobalState->config.windowShadowColor->value())};
    color.a *= a;

    // Cut the window and its bar out of the stencil, then draw the shadow
    // only where they are not.
    glStencilMask(0xFF);
    glClearStencil(0);
    glClear(GL_STENCIL_BUFFER_BIT);
    g_pHyprOpenGL->setCapStatus(GL_STENCIL_TEST, true);
    glStencilFunc(GL_ALWAYS, 1, -1);
    glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    g_pHyprOpenGL->renderRect(ctx, cutout, CHyprColor(0, 0, 0, 0), {.round = ROUND, .roundingPower = POWER});
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glStencilFunc(GL_NOTEQUAL, 1, -1);
    glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);

    g_pHyprOpenGL->renderRect(ctx, shadow, color, {.round = ROUND, .roundingPower = POWER});

    glClearStencil(0);
    glClear(GL_STENCIL_BUFFER_BIT);
    g_pHyprOpenGL->setCapStatus(GL_STENCIL_TEST, false);
    glStencilMask(-1);
    glStencilFunc(GL_ALWAYS, 1, 0xFF);
}

eDecorationType CCustardShadow::getDecorationType() {
    return DECORATION_CUSTOM;
}

void CCustardShadow::updateWindow(PHLWINDOW) {
    damageEntire();
}

void CCustardShadow::damageEntire() {
    const auto WINDOW = m_window.lock();
    if (!validMapped(WINDOW))
        return;
    const int OFFSET = std::max(m_reportedOffset, sc<int>(g_pGlobalState->config.windowShadowOffset->value()));
    CBox      box    = g_pDecorationPositioner->getBoxWithIncludedDecos(WINDOW);
    box.translate(WINDOW->presentation().floatingOffset());
    box.w += OFFSET;
    box.h += OFFSET;
    g_pHyprRenderer->damageBox(box);
}

eDecorationLayer CCustardShadow::getDecorationLayer() {
    return DECORATION_LAYER_BOTTOM;
}

uint64_t CCustardShadow::getDecorationFlags() {
    return DECORATION_NON_SOLID;
}

std::string CCustardShadow::getDisplayName() {
    return "CustardShadow";
}

std::vector<UP<IPassElement>> CCustardShadowPassElement::draw(Render::CRenderContext& ctx) {
    data.deco->renderPass(ctx, ctx.m_data.pMonitor.lock(), data.a, data.presentation);
    return {};
}
