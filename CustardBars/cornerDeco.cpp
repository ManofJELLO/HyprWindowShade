#include "cornerDeco.hpp"
#include "barDeco.hpp"

#include <hyprland/src/Compositor.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/view/window/WindowPresentation.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/render/OpenGL.hpp>

#include <cairo/cairo.h>

#include <algorithm>
#include <cmath>
#include <numbers>

using namespace Render::GL;

// How much rounder than the window's the corner is drawn, in real pixels. It
// moves the middle of the curve in by about one, and its ends not at all.
static constexpr int ROUNDER = 3;

// How much of a pixel is inside a corner `round` pixels round, the pixel `x`
// and `y` in from its tip: Hyprland's own smoothing (rounding.glsl).
static double inside(int x, int y, int round, double power) {
    static constexpr double SMOOTHING = std::numbers::pi / 5.34665792551;
    if (x >= round || y >= round)
        return 1.0;
    const double DIST = std::pow(std::pow(round - x - 0.5, power) + std::pow(round - y - 0.5, power), 1.0 / power);
    const double T    = std::clamp((DIST - round + SMOOTHING) / (2 * SMOOTHING), 0.0, 1.0);
    return 1.0 - T * T * (3 - 2 * T);
}

// How much of the bar's color to lay over a pixel the window covers `in` of,
// where bar and window are both see-through, of alpha `a`.
//
// What is there has the bar, then the blur, then the window, each over the
// last, and keeps this much of the desktop: (1 - a + in a)(1 - in a). The bar
// and the window each keep 1 - a, and so should the pixels between them.
static double missing(double in, double a) {
    const double KEPT = (1 - a + in * a) * (1 - in * a);
    return KEPT <= 0 ? 0 : std::clamp(1 - (1 - a) / KEPT, 0.0, 1.0);
}

// What to lay over a top corner of a window `round` pixels round, in `color`.
// Over a solid bar, all that is outside a slightly rounder corner; over a
// see-through one, what the curve itself is missing. Hyprland draws a window's
// corner one pixel less round than it is set. Drawn here because
// Hyprland only draws the inside of a corner, or a border, whose shader
// changes a dark color a little.
static SP<Render::ITexture> cornerTexture(int round, float power, const CHyprColor& color, bool right) {
    const int  SIZE    = round + ROUNDER;
    auto*      surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, SIZE, SIZE);
    if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(surface);
        return nullptr;
    }

    cairo_surface_flush(surface);
    auto* const DATA   = cairo_image_surface_get_data(surface);
    const int   STRIDE = cairo_image_surface_get_stride(surface);
    const bool  SOLID  = color.a >= 1.0;
    const auto  BYTE   = [](double v) { return sc<uint32_t>(std::lround(std::clamp(v, 0.0, 1.0) * 255.0)); };

    for (int y = 0; y < SIZE; ++y) {
        auto* row = reinterpret_cast<uint32_t*>(DATA + sc<ptrdiff_t>(y) * STRIDE);
        for (int x = 0; x < SIZE; ++x) {
            const double A = SOLID ? 1.0 - inside(x, y, SIZE, power) : missing(inside(x, y, round - 1, power), color.a);
            // Cairo's colors are multiplied by their alpha.
            row[right ? SIZE - 1 - x : x] = BYTE(A) << 24 | BYTE(color.r * A) << 16 | BYTE(color.g * A) << 8 | BYTE(color.b * A);
        }
    }
    cairo_surface_mark_dirty(surface);

    auto tex = g_pHyprRenderer->createTexture(surface);
    cairo_surface_destroy(surface);
    return tex;
}

CCustardCorners::CCustardCorners(PHLWINDOW window, WP<CCustardBar> bar) : IHyprWindowDecoration(window), m_window(window), m_bar(bar) {
    ;
}

SDecorationPositioningInfo CCustardCorners::getPositioningInfo() {
    SDecorationPositioningInfo info;
    info.policy = DECORATION_POSITION_ABSOLUTE;
    info.edges  = DECORATION_EDGE_TOP;
    return info;
}

void CCustardCorners::onPositioningReply(const SDecorationPositioningReply& reply) {
    ;
}

void CCustardCorners::draw(Render::CRenderContext& ctx, PHLMONITOR pMonitor, const float& a, const Render::SWindowRenderPresentation& presentation) {
    static auto PBLUR  = CConfigValue<Config::BOOL>("decoration:blur:enabled");
    const auto  WINDOW = m_window.lock();
    if (!*PBLUR || !WINDOW || !m_bar || !m_bar->shown() || g_pGlobalState->config.barHeight->value() < 1)
        return;

    const double ROUNDING = WINDOW->presentation().rounding();
    // A border between the bar and the window covers the corner itself.
    if (ROUNDING <= 0 || (WINDOW->presentation().borderSize() > 0 && !g_pGlobalState->config.barPrecedenceOverBorder->value()))
        return;

    // Only where Hyprland blurs is there anything to draw over.
    if (WINDOW->m_ruleApplicator->noBlur().valueOrDefault())
        return;

    CBox box = {WINDOW->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT), WINDOW->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT)};
    box.h    = std::min(box.h, ROUNDING + ROUNDER + 1);
    box.translate(-pMonitor->m_position + presentation.workspaceOffset + presentation.floatingOffset);

    CCustardCornersPassElement::SData data;
    data.deco         = this;
    data.a            = a;
    data.presentation = presentation;
    data.box          = box;
    Render::IHyprRenderer::addPassElement(ctx, makeUnique<CCustardCornersPassElement>(data));
}

void CCustardCorners::renderPass(Render::CRenderContext& ctx, PHLMONITOR pMonitor, float a, const Render::SWindowRenderPresentation& presentation) {
    const auto WINDOW = m_window.lock();
    if (!WINDOW || !m_bar)
        return;

    const float SCALE = pMonitor->m_scale;
    CBox        box   = {WINDOW->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT), WINDOW->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT)};
    box.translate(-pMonitor->m_position + presentation.workspaceOffset + presentation.floatingOffset).scale(SCALE).round();

    const int ROUND = sc<int>(std::round(WINDOW->presentation().rounding() * SCALE));
    const int SIZE  = ROUND + ROUNDER;
    if (box.w < 2 * SIZE || box.h < SIZE)
        return;

    const float      POWER = WINDOW->presentation().roundingPower();
    // Its alpha in steps, so a fading window draws its corners again a few
    // times rather than every frame. Never rounded up to solid.
    CHyprColor color = m_bar->drawnColor(a);
    color.a          = color.a >= 0.999 ? 1.0 : std::min(std::round(color.a * 64.0), 63.0) / 64.0;
    const bool       FRESH = ROUND == m_round && POWER == m_power && color == m_color;
    for (const bool RIGHT : {false, true}) {
        auto& tex = m_textures[RIGHT ? 1 : 0];
        if (!FRESH || !tex || tex->m_texID == 0)
            tex = cornerTexture(ROUND, POWER, color, RIGHT);
        if (tex)
            g_pHyprOpenGL->renderTexture(ctx, tex, CBox{RIGHT ? box.x + box.w - SIZE : box.x, box.y, sc<double>(SIZE), sc<double>(SIZE)}, {.allowDim = false});
    }
    m_round = ROUND;
    m_power = POWER;
    m_color = color;
}

eDecorationType CCustardCorners::getDecorationType() {
    return DECORATION_CUSTOM;
}

void CCustardCorners::updateWindow(PHLWINDOW) {
    ;
}

// The bar damages the corners with itself.
void CCustardCorners::damageEntire() {
    ;
}

eDecorationLayer CCustardCorners::getDecorationLayer() {
    return DECORATION_LAYER_OVER;
}

uint64_t CCustardCorners::getDecorationFlags() {
    return DECORATION_NON_SOLID;
}

std::string CCustardCorners::getDisplayName() {
    return "CustardCorners";
}

std::vector<UP<IPassElement>> CCustardCornersPassElement::draw(Render::CRenderContext& ctx) {
    data.deco->renderPass(ctx, ctx.m_data.pMonitor.lock(), data.a, data.presentation);
    return {};
}
