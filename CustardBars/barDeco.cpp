#include "barDeco.hpp"

#include <hyprland/src/Compositor.hpp>
#include <hyprland/src/desktop/state/FocusState.hpp>
#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/desktop/state/LayerState.hpp>
#include <hyprland/src/desktop/state/ViewHitTester.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/view/window/WindowPresentation.hpp>
#include <hyprland/src/desktop/view/LayerSurface.hpp>
#include <hyprland/src/helpers/MiscFunctions.hpp>
#include <hyprland/src/keybinds/Manager.hpp>
#include <hyprland/src/managers/SeatManager.hpp>
#include <hyprland/src/managers/SessionLockManager.hpp>
#include <hyprland/src/managers/input/InputManager.hpp>
#include <hyprland/src/managers/fullscreen/FullscreenController.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/config/ConfigManager.hpp>
#include <hyprland/src/config/shared/animation/AnimationTree.hpp>
#include <hyprland/src/config/shared/parserUtils/ParserUtils.hpp>
#include <hyprland/src/config/shared/complex/ComplexDataTypes.hpp>
#include <hyprland/src/config/supplementary/executor/Executor.hpp>
#include <hyprland/src/config/shared/actions/ConfigActions.hpp>
#include <hyprland/src/animation/AnimationManager.hpp>
#include <hyprland/src/protocols/LayerShell.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/layout/LayoutManager.hpp>
#include <hyprland/src/render/OpenGL.hpp>
#include <hyprland/src/state/MonitorState.hpp>

#include <cairo/cairo.h>
#include <linux/input-event-codes.h>

#include "globals.hpp"
#include "BarPassElement.hpp"

#include <climits>
#include <cmath>
#include <cstdlib>

using namespace Render::GL;

static CHyprColor configColor(Config::INTEGER color) {
    return CHyprColor{sc<uint64_t>(color)};
}

static CHyprColor withAlpha(CHyprColor c, float a) {
    c.a *= a;
    return c;
}

// A color as Hyprland dims a window's own pixels: darker, as see-through as before.
// Made anew rather than changed in place: a color keeps its OkLab form beside
// its RGB, and gradients are drawn from that.
static CHyprColor dimmed(const CHyprColor& c, float light) {
    return CHyprColor(sc<float>(c.r * light), sc<float>(c.g * light), sc<float>(c.b * light), sc<float>(c.a));
}

// `over` laid on black of alpha `veil`, as one color.
static CHyprColor overBlack(const CHyprColor& over, float veil) {
    const double A = 1.0 - (1.0 - veil) * (1.0 - over.a);
    if (A <= 0.0)
        return over;
    const double K = over.a / A;
    return CHyprColor(sc<float>(over.r * K), sc<float>(over.g * K), sc<float>(over.b * K), sc<float>(A));
}

static Config::CGradientValueData dimmedGradient(CHyprColor c, float light) {
    return Config::CGradientValueData(dimmed(c, light));
}

CCustardBar::CCustardBar(PHLWINDOW pWindow) : IHyprWindowDecoration(pWindow) {
    m_pWindow = pWindow;

    const auto PMONITOR         = pWindow->m_monitor.lock();
    PMONITOR->m_scheduledRecalc = true;

    // button events
    m_pMouseButtonCallback = Event::bus()->m_events.input.mouse.button.listen([&](IPointer::SButtonEvent e, Event::SCallbackInfo& info) { onMouseButton(info, e); });
    m_pTouchDownCallback   = Event::bus()->m_events.input.touch.down.listen([&](ITouch::SDownEvent e, Event::SCallbackInfo& info) { onTouchDown(info, e); });
    m_pTouchUpCallback     = Event::bus()->m_events.input.touch.up.listen([&](ITouch::SUpEvent e, Event::SCallbackInfo& info) { onTouchUp(info, e); });

    // move events
    m_pTouchMoveCallback = Event::bus()->m_events.input.touch.motion.listen([&](ITouch::SMotionEvent e, Event::SCallbackInfo& info) { onTouchMove(info, e); });
    m_pMouseMoveCallback = Event::bus()->m_events.input.mouse.move.listen([&](Vector2D c, Event::SCallbackInfo& info) { onMouseMove(c); });

    Animation::mgr()->createAnimation(configColor(g_pGlobalState->config.barColor->value()), m_cRealBarColor, Config::animationTree()->getAnimationPropertyConfig("border"),
                                      pWindow, AVARDAMAGE_NONE);
    m_cRealBarColor->setUpdateCallback([&](auto) { damageEntire(); });
}

CCustardBar::~CCustardBar() {
    std::erase(g_pGlobalState->bars, m_self);
}

bool CCustardBar::shown() {
    return !m_hidden && g_pGlobalState->config.enabled->value() && validMapped(m_pWindow) && !keptAway(m_pWindow.lock());
}

SDecorationPositioningInfo CCustardBar::getPositioningInfo() {
    const auto                 HEIGHT     = g_pGlobalState->config.barHeight->value();
    const auto                 ENABLED    = g_pGlobalState->config.enabled->value();
    const auto                 PRECEDENCE = g_pGlobalState->config.barPrecedenceOverBorder->value();

    SDecorationPositioningInfo info;
    info.policy         = m_hidden ? DECORATION_POSITION_ABSOLUTE : DECORATION_POSITION_STICKY;
    info.edges          = DECORATION_EDGE_TOP;
    info.priority       = PRECEDENCE ? 10005 : 5000;
    info.reserved       = true;
    info.desiredExtents = {{0, sc<int>(m_hidden || !ENABLED ? 0 : HEIGHT)}, {0, 0}};
    return info;
}

void CCustardBar::onPositioningReply(const SDecorationPositioningReply& reply) {
    if (reply.assignedGeometry.size() != m_bAssignedBox.size())
        m_bWindowSizeChanged = true;

    m_bAssignedBox = reply.assignedGeometry;
}

std::string CCustardBar::getDisplayName() {
    return NAME;
}

bool CCustardBar::inputIsValid(const Vector2D& pos) {
    if (!shown())
        return false;

    // These events come before Hyprland looks at the lock, so a bar under a
    // lock screen would still take its clicks.
    if (g_pSessionLockManager->isSessionLocked())
        return false;

    if (g_pSeatManager->m_seatGrab && !g_pSeatManager->m_seatGrab->accepts(m_pWindow->wlSurface()->resource()))
        return false;

    auto PMONITOR = State::monitorState()->query().vec(pos).run();
    if (!PMONITOR)
        PMONITOR = Desktop::focusState()->monitor();

    if (!PMONITOR)
        return false;

    Desktop::CViewHitTester hitTester{*Desktop::viewState()};

    const auto              WINDOWATCURSOR = hitTester.windowAt(pos, Desktop::View::RESERVED_EXTENTS | Desktop::View::INPUT_EXTENTS | Desktop::View::ALLOW_FLOATING);

    auto                    focusState = Desktop::focusState();
    auto                    window     = focusState->window();

    // The focused window's bar can sit under another window, and a press there
    // belongs to that window.
    if (WINDOWATCURSOR != m_pWindow && (m_pWindow != window || WINDOWATCURSOR))
        return false;

    PHLLS    foundSurface = nullptr;
    Vector2D surfaceCoords;

    // Check Top Layer
    hitTester.layerSurfaceAt(pos, &PMONITOR->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_TOP], &surfaceCoords, &foundSurface);
    if (foundSurface)
        return false;

    // Check Overlay Layer
    hitTester.layerSurfaceAt(pos, &PMONITOR->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY], &surfaceCoords, &foundSurface);
    if (foundSurface)
        return false;

    return true;
}

void CCustardBar::onMouseButton(Event::SCallbackInfo& info, IPointer::SButtonEvent e) {
    const bool PRESSED = e.state == WL_POINTER_BUTTON_STATE_PRESSED;

    // The left button alone presses buttons and drags. Another one pressed on
    // the bar does nothing there, and is kept from the window under it.
    if (e.button != BTN_LEFT) {
        if (!PRESSED) {
            if (std::erase(m_swallowed, e.button) > 0)
                info.cancelled = true;
            return;
        }

        const auto COORDS = cursorRelativeToBar();
        if (!inputIsValid(g_pInputManager->getMouseCoordsInternal()) || !VECINRECT(COORDS, 0, 0, assignedBoxGlobal().w, assignedBoxGlobal().h) ||
            m_pWindow->hasPopupAt(g_pInputManager->getMouseCoordsInternal()) || boundElsewhere(e.button))
            return;

        m_swallowed.push_back(e.button);
        info.cancelled = true;
        return;
    }

    if (!PRESSED) {
        // The release belongs to the bar that took the press, wherever the
        // pointer is now: one let go off the bar still ends its drag, and
        // still has to be kept from the window.
        if (!m_bTouchEv && (m_bCancelledDown || m_bDraggingThis || m_pressedButton >= 0))
            handleUpEvent(info);
        return;
    }

    if (!inputIsValid(g_pInputManager->getMouseCoordsInternal()) || boundElsewhere(e.button))
        return;

    handleDownEvent(info, std::nullopt);
}

// This event comes before Hyprland's binds. One for dragging or resizing a
// window (SUPER and a button, as a rule) is meant for its title bar as well,
// so a press that has one is left to it.
bool CCustardBar::boundElsewhere(uint32_t button) {
    const auto&                       MGR  = Keybinds::mgr();
    const Keybinds::SResolvedKey      KEY  = {.event = "mouse:" + std::to_string(button)};
    const auto                        MODS = g_pInputManager->getModsFromAllKBs();
    const std::array                  HELD = {KEY};
    const Keybinds::SBindEventContext CTX  = {
         .heldKeys         = HELD,
         .trigger          = KEY,
         .modifiersNow     = MODS,
         .modifiersAtPress = MODS,
         .pressed          = true,
         .submap           = std::string{MGR->currentSubmap()},
    };

    return std::ranges::any_of(MGR->registry().binds(), [&CTX](const auto& bind) {
        return bind->enabled() && !bind->hasFlag(Keybinds::BIND_FLAG_NON_CONSUMING) && !bind->hasFlag(Keybinds::BIND_FLAG_CATCH_ALL) &&
            bind->matches(CTX) != Keybinds::BIND_MATCH_NONE;
    });
}

void CCustardBar::onTouchDown(Event::SCallbackInfo& info, ITouch::SDownEvent e) {
    // Don't do anything if you're already grabbed a window with another finger
    if (e.touchID != 0)
        return;

    PHLMONITOR monitor = nullptr;
    if (e.device && !e.device->m_boundOutput.empty())
        monitor = State::monitorState()->query().name(e.device->m_boundOutput).run();
    m_touchMonitor = monitor ? monitor : Desktop::focusState()->monitor();

    if (!m_touchMonitor || !inputIsValid(touchPosition(e.pos)))
        return;

    handleDownEvent(info, e);
}

// A touch event's place, a share of its monitor, in the layout's coordinates.
Vector2D CCustardBar::touchPosition(const Vector2D& pos) {
    return m_touchMonitor ? m_touchMonitor->m_position + pos * m_touchMonitor->m_size : Vector2D{};
}

void CCustardBar::onTouchUp(Event::SCallbackInfo& info, ITouch::SUpEvent e) {
    // A tap on a button, or a double tap, leaves no drag pending, and its press
    // was taken all the same: left armed, the bar would swallow the release of
    // the next mouse click in the window.
    if (!m_bTouchEv || e.touchID != m_touchId || !(m_bDragPending || m_bCancelledDown || m_bDraggingThis || m_pressedButton >= 0))
        return;

    handleUpEvent(info);
}

void CCustardBar::onMouseMove(Vector2D coords) {
    if (m_hidden || !g_pGlobalState->config.enabled->value() || !validMapped(m_pWindow))
        return;

    const auto BOX     = assignedBoxGlobal();
    const auto COORDS  = cursorRelativeToBar();
    const bool OVERBAR = VECINRECT(COORDS, 0, 0, BOX.w, BOX.h);

    // buttons_on_hover: the buttons only exist while the cursor is over the bar,
    // so the whole bar has to be redrawn as the cursor crosses its edge.
    if (OVERBAR != m_bBarHovered) {
        m_bBarHovered = OVERBAR;
        if (g_pGlobalState->config.buttonsOnHover->value())
            damageEntire();
    }

    // Which button the pointer is over, for its hover look. Only checked for
    // whether another window is in the way when the pointer is on this bar.
    const int HOVERED = OVERBAR && inputIsValid(g_pInputManager->getMouseCoordsInternal()) ? buttonAt(COORDS) : -1;
    if (HOVERED != m_hoveredButton) {
        m_hoveredButton = HOVERED;
        damageEntire();
    }

    if (!m_bDragPending || m_bTouchEv || !validMapped(m_pWindow) || m_touchId != 0)
        return;

    m_bDragPending = false;
    handleMovement();
}

void CCustardBar::onTouchMove(Event::SCallbackInfo& info, ITouch::SMotionEvent e) {
    if (!m_bTouchEv || e.touchID != m_touchId || !validMapped(m_pWindow))
        return;

    // The window never saw this touch begin.
    if (m_bCancelledDown)
        info.cancelled = true;

    const auto POS = touchPosition(e.pos);

    if (!m_bDraggingThis) {
        if (!m_bDragPending)
            return;

        // Floated for the drag, and pinned so you can change workspaces while
        // dragging; whichever it was not already is taken back at the end.
        const auto WINDOW = m_pWindow.lock();
        m_touchFloated    = !WINDOW->isFloating();
        if (m_touchFloated)
            (void)Config::Actions::floatWindow(Config::Actions::eTogglableAction::TOGGLE_ACTION_ENABLE, WINDOW);
        m_touchPinned = !(WINDOW->m_state & Desktop::View::WINDOW_STATE_PINNED);
        if (m_touchPinned)
            (void)Config::Actions::pinWindow(Config::Actions::eTogglableAction::TOGGLE_ACTION_ENABLE, WINDOW);

        g_layoutManager->beginDragTarget(WINDOW->layoutTarget(), MBIND_MOVE);
        m_pointerFrom   = g_pInputManager->getMouseCoordsInternal();
        m_bDraggingThis = true;
        m_bDragPending  = false;
    }

    // Hyprland moves what it drags with the pointer, which a finger leaves
    // where it was.
    g_layoutManager->moveMouse(m_pointerFrom + (POS - m_touchFrom));
}

// The end of a drag begun on the bar: the window is put down, and one that a
// finger floated or pinned for it is tiled or unpinned again.
void CCustardBar::endDrag() {
    if (!m_bDraggingThis)
        return;

    g_layoutManager->endDragTarget();
    m_bDraggingThis = false;

    const auto WINDOW = m_pWindow.lock();
    if (WINDOW && m_touchFloated)
        (void)Config::Actions::floatWindow(Config::Actions::eTogglableAction::TOGGLE_ACTION_DISABLE, WINDOW);
    else if (WINDOW && m_touchPinned)
        (void)Config::Actions::pinWindow(Config::Actions::eTogglableAction::TOGGLE_ACTION_DISABLE, WINDOW);
    m_touchFloated = false;
    m_touchPinned  = false;

    LOG(Log::DEBUG, "[CustardBars] Dragging ended on {:x}", (uintptr_t)WINDOW.get());
}

void CCustardBar::handleDownEvent(Event::SCallbackInfo& info, std::optional<ITouch::SDownEvent> touchEvent) {
    m_bTouchEv = touchEvent.has_value();
    if (m_bTouchEv) {
        m_touchId   = touchEvent->touchID;
        m_touchFrom = touchPosition(touchEvent->pos);
    }

    const auto PWINDOW = m_pWindow.lock();

    const auto COORDS = m_bTouchEv ? m_touchFrom - assignedBoxGlobal().pos() : cursorRelativeToBar();

    const auto HEIGHT          = g_pGlobalState->config.barHeight->value();
    const auto ON_DOUBLE_CLICK = g_pGlobalState->config.onDoubleClick->value();

    // Hyprland measures its border resize band from the window's content, so for
    // a titled window the band sits under the bar and the edge above the bar
    // never resizes. A press in the band above the bar starts that resize here.
    if (!m_bTouchEv && startTopEdgeResize(info, PWINDOW, COORDS))
        return;

    if (!VECINRECT(COORDS, 0, 0, assignedBoxGlobal().w, HEIGHT - 1)) {
        endDrag();
        m_bDragPending = false;
        m_bTouchEv     = false;
        return;
    }

    // don't swallow clicks meant for xdg popups (e.g. context menus) overlapping the bar
    if (PWINDOW->hasPopupAt(COORDS + assignedBoxGlobal().pos()))
        return;

    if (Desktop::focusState()->window() != PWINDOW)
        Desktop::focusState()->fullWindowFocus(PWINDOW, Desktop::FOCUS_REASON_CLICK);

    if (PWINDOW->isFloating())
        Desktop::windowState()->raise(PWINDOW);

    info.cancelled   = true;
    m_bCancelledDown = true;

    // A button acts on release, so it shows pressed until then.
    const int BUTTON = buttonAt(COORDS);
    if (BUTTON >= 0) {
        m_pressedButton = BUTTON;
        m_hoveredButton = BUTTON;
        m_bDragPending  = false;
        damageEntire();
        return;
    }

    if (!ON_DOUBLE_CLICK.empty() &&
        std::chrono::duration_cast<std::chrono::milliseconds>(Time::steadyNow() - m_lastMouseDown).count() < 400 /* Arbitrary delay I found suitable */) {
        Config::Supplementary::executor()->spawn(ON_DOUBLE_CLICK);
        m_bDragPending = false;
    } else {
        m_lastMouseDown = Time::steadyNow();
        m_bDragPending  = true;
    }
}

bool CCustardBar::startTopEdgeResize(Event::SCallbackInfo& info, PHLWINDOW window, const Vector2D& coords) {
    static const auto RESIZEONBORDER = CConfigValue<Config::INTEGER>("general:resize_on_border");
    static const auto EXTENDGRAB     = CConfigValue<Config::INTEGER>("general:extend_border_grab_area");

    if (!*RESIZEONBORDER || !window || !window->isFloating() || Fullscreen::controller()->isFullscreen(window))
        return false;

    // The band runs from the top of the bar out over the border and the grab
    // area beyond it, across the bar's width and the grab area at its corners.
    const double GRAB  = window->presentation().borderSize() + *EXTENDGRAB;
    const double WIDTH = assignedBoxGlobal().w;
    if (coords.y >= 0 || coords.y < -GRAB || coords.x < -GRAB || coords.x >= WIDTH + GRAB)
        return false;

    if (Desktop::focusState()->window() != window)
        Desktop::focusState()->fullWindowFocus(window, Desktop::FOCUS_REASON_CLICK);
    Desktop::windowState()->raise(window);

    g_layoutManager->beginDragTarget(window->layoutTarget(), MBIND_RESIZE);

    // The press never reaches Hyprland, so neither does the release: the up
    // handler ends the resize the way it ends a titlebar drag.
    info.cancelled   = true;
    m_bCancelledDown = true;
    m_bDraggingThis  = true;
    m_bDragPending   = false;
    return true;
}

void CCustardBar::handleUpEvent(Event::SCallbackInfo& info) {
    // Only the bar that took the press gets here, and its window can have lost
    // focus by the release, as one minimized from its own button has. The
    // release is still this bar's: left armed, it would swallow the release of
    // a later click in the window, and the app would see the button held down.
    if (m_bCancelledDown)
        info.cancelled = true;

    m_bCancelledDown = false;

    // A button runs when let go over the one it was pressed on; moving off
    // first takes the press back. A tap has nowhere else to be.
    if (m_pressedButton >= 0) {
        const int  PRESSED = m_pressedButton;
        const bool OVER    = m_bTouchEv || buttonAt(cursorRelativeToBar()) == PRESSED;
        m_pressedButton    = -1;
        damageEntire();
        if (m_bTouchEv)
            m_hoveredButton = -1;
        // A screen locked since the press lets nothing run.
        if (OVER && PRESSED < sc<int>(g_pGlobalState->buttons.size()) && !g_pSessionLockManager->isSessionLocked())
            Config::Supplementary::executor()->spawn(g_pGlobalState->buttons[PRESSED].cmd);
    }

    endDrag();

    m_bDragPending = false;
    m_bTouchEv     = false;
    m_touchId      = 0;
}

void CCustardBar::handleMovement() {
    g_layoutManager->beginDragTarget(m_pWindow.lock()->layoutTarget(), MBIND_MOVE);
    m_bDraggingThis = true;
    LOG(Log::DEBUG, "[CustardBars] Dragging initiated on {:x}", (uintptr_t)m_pWindow.lock().get());
}

std::vector<CCustardBar::SSlot> CCustardBar::buttonSlots(double barWidth) {
    const auto& c            = g_pGlobalState->config;
    const auto  HEIGHT       = c.barHeight->value();
    const auto  PADDING      = c.barPadding->value();
    const auto  GAP          = c.barButtonPadding->value();
    const bool  BUTTONSRIGHT = c.barButtonsAlignment->value() != "left";

    std::vector<SSlot> slots;
    double             room   = barWidth - PADDING * 2.0;
    double             offset = PADDING;
    for (size_t i = 0; i < g_pGlobalState->buttons.size(); ++i) {
        const double SIZE = g_pGlobalState->buttons[i].size;
        if (room < SIZE)
            break;
        room -= SIZE + GAP;

        const double X = BUTTONSRIGHT ? barWidth - offset - SIZE : offset;
        slots.push_back({i, CBox{X, std::floor((HEIGHT - SIZE) / 2.0), SIZE, SIZE}});
        offset += SIZE + GAP;
    }
    return slots;
}

int CCustardBar::buttonAt(const Vector2D& coords) {
    if (g_pGlobalState->config.buttonsOnHover->value() && !m_bBarHovered)
        return -1;

    // Half the gap either side belongs to the button, so there is no dead
    // strip between two.
    const double HALFGAP = g_pGlobalState->config.barButtonPadding->value() / 2.0;
    for (const auto& s : buttonSlots(assignedBoxGlobal().w)) {
        if (VECINRECT(coords, s.box.x - HALFGAP, s.box.y, s.box.x + s.box.w + HALFGAP, s.box.y + s.box.h))
            return s.index;
    }
    return -1;
}

void CCustardBar::renderBarTitle(const Vector2D& bufferSize, const float scale) {
    const auto COLORVAL         = g_pGlobalState->config.textColor->value();
    const auto SIZE             = g_pGlobalState->config.barTextSize->value();
    const auto WEIGHT           = g_pGlobalState->config.barTextWeight->value();
    const auto FONT             = g_pGlobalState->config.barTextFont->value();
    const auto ALIGN            = g_pGlobalState->config.barTextAlign->value();
    const auto BARPADDING       = g_pGlobalState->config.barPadding->value();
    const auto BARBUTTONPADDING = g_pGlobalState->config.barButtonPadding->value();

    float      buttonSizes = BARBUTTONPADDING;
    for (auto& b : g_pGlobalState->buttons) {
        buttonSizes += b.size + BARBUTTONPADDING;
    }

    const int  scaledSize        = std::round(SIZE * scale);
    const auto scaledButtonsSize = buttonSizes * scale;
    const auto scaledBarPadding  = BARPADDING * scale;
    const int  paddingTotal      = scaledBarPadding * 2 + scaledButtonsSize + (ALIGN != "left" ? scaledButtonsSize : 0);
    const int  maxWidth          = std::clamp(sc<int>(bufferSize.x - paddingTotal), 0, INT_MAX);

    if (m_szLastTitle.empty() || maxWidth < 1) {
        m_pTextTex = nullptr;
        return;
    }

    const CHyprColor COLOR = dimmed(m_bForcedTitleColor.value_or(configColor(COLORVAL)), m_fTitleLight);
    m_pTextTex             = g_pHyprRenderer->renderText(m_szLastTitle, COLOR, scaledSize, false, FONT, maxWidth, WEIGHT.m_value);
}

bool CCustardBar::buttonActive(const SCustardButton& button) {
    const auto PWINDOW = m_pWindow.lock();
    if (!PWINDOW || button.activeWhen.empty())
        return false;
    if (button.activeWhen == "maximized")
        return Fullscreen::controller()->isFullscreen(PWINDOW, Fullscreen::FSMODE_MAXIMIZED);
    if (button.activeWhen == "fullscreen")
        return Fullscreen::controller()->isFullscreen(PWINDOW, Fullscreen::FSMODE_FULLSCREEN);
    if (button.activeWhen == "floating")
        return PWINDOW->isFloating();
    if (button.activeWhen == "pinned")
        return !!(PWINDOW->m_state & Desktop::View::WINDOW_STATE_PINNED);
    return false;
}

// A PNG, `height` pixels high, drawn in `color` from its alpha when tinted,
// and darkened to `light` of itself when not. Scaled by whole steps with no
// smoothing, so pixel art stays sharp.
static SP<Render::ITexture> imageTexture(std::string path, int height, const CHyprColor& color, bool tint, float light) {
    if (path.starts_with("~/")) {
        const char* home = std::getenv("HOME");
        path             = std::string(home ? home : "") + path.substr(1);
    }

    auto* src = cairo_image_surface_create_from_png(path.c_str());
    if (cairo_surface_status(src) != CAIRO_STATUS_SUCCESS || height < 1) {
        cairo_surface_destroy(src);
        return nullptr;
    }

    const int    W = cairo_image_surface_get_width(src), H = cairo_image_surface_get_height(src);
    const double S = sc<double>(height) / H;

    auto*        dst = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, std::max(1, sc<int>(std::round(W * S))), height);
    auto*        cr  = cairo_create(dst);
    cairo_scale(cr, S, S);
    auto* pattern = cairo_pattern_create_for_surface(src);
    cairo_pattern_set_filter(pattern, std::abs(S - std::round(S)) < 1e-6 ? CAIRO_FILTER_NEAREST : CAIRO_FILTER_GOOD);
    if (tint) {
        cairo_set_source_rgba(cr, color.r, color.g, color.b, color.a);
        cairo_mask(cr, pattern);
    } else {
        cairo_set_source(cr, pattern);
        cairo_paint(cr);
        if (light < 1.F) {
            // Black laid over the picture only where it is drawn: its colors
            // go darker and its alpha stays.
            cairo_identity_matrix(cr);
            cairo_set_operator(cr, CAIRO_OPERATOR_ATOP);
            cairo_set_source_rgba(cr, 0, 0, 0, 1.0 - light);
            cairo_paint(cr);
        }
    }
    cairo_pattern_destroy(pattern);
    cairo_destroy(cr);
    cairo_surface_flush(dst);

    auto tex = g_pHyprRenderer->createTexture(dst);
    cairo_surface_destroy(dst);
    cairo_surface_destroy(src);
    return tex;
}

// The icon in `color`, dimmed as the bar's textures are now.
SP<Render::ITexture> CCustardBar::iconTexture(size_t index, bool active, float scale, const CHyprColor& color) {
    const auto&        button    = g_pGlobalState->buttons[index];
    const bool         USEACTIVE = active && (!button.iconActive.empty() || !button.imageActive.empty());
    const std::string& TEXT      = USEACTIVE ? button.iconActive : button.icon;
    const std::string& IMAGE     = USEACTIVE ? button.imageActive : button.image;

    if (TEXT.empty() && IMAGE.empty())
        return nullptr;

    if (m_iconFaces.size() != g_pGlobalState->buttons.size())
        m_iconFaces.resize(g_pGlobalState->buttons.size());
    SIconFace& face = m_iconFaces[index][USEACTIVE ? 1 : 0];

    if (face.tex && face.tex->m_texID != 0 && std::abs(face.scale - scale) < 1e-6 && face.color == color && face.light == m_fTexLight && !m_bButtonsDirty)
        return face.tex;

    const float      ICONSIZE = button.iconSize > 0 ? button.iconSize : button.size * 0.62F;
    const int        PIXELS   = std::round(ICONSIZE * scale);
    const CHyprColor DIMMED   = dimmed(color, m_fTexLight);

    face.tex   = !IMAGE.empty() ? imageTexture(IMAGE, PIXELS, DIMMED, button.tint, m_fTexLight) :
                                  g_pHyprRenderer->renderText(TEXT, DIMMED, PIXELS, false, g_pGlobalState->config.barTextFont->value(), std::round(button.size * scale));
    face.scale = scale;
    face.color = color;
    face.light = m_fTexLight;
    return face.tex;
}

// How much of its color a window's bar keeps: Hyprland dims a window by
// tinting its own pixels and leaves decorations as they are, so the bar
// takes the same tint here.
float CCustardBar::lightKept(PHLWINDOW window) {
    if (!g_pGlobalState->config.dimWithWindow->value() || window->m_ruleApplicator->noDim().valueOrDefault())
        return 1.F;
    return std::clamp(1.F - window->presentation().dimPercent(), 0.F, 1.F);
}

void CCustardBar::renderButtons(Render::CRenderContext& ctx, const CBox& barBox, const float scale, const float a, const Render::SWindowRenderPresentation& presentation) {
    const auto& c = g_pGlobalState->config;
    if (c.buttonsOnHover->value() && !m_bBarHovered)
        return;

    const auto INACTIVECOLOR = c.inactiveButtonColor->value();
    const auto SHADOW        = c.buttonShadow->value();
    const int  OFFSET        = c.buttonShadowOffset->value();
    const int  RANGE         = c.buttonShadowRange->value();
    const int  LIFT          = c.buttonHoverLift->value();
    const int  BORDER        = c.buttonBorderSize->value();
    const auto RADIUS        = c.buttonRadius->value();
    const auto L             = m_fLight;
    const auto HOVERCOLOR    = dimmed(configColor(c.buttonHoverColor->value()), L);
    const auto PRESSEDCOLOR  = dimmed(configColor(c.buttonPressedColor->value()), L);
    const bool ICONONHOVER   = c.iconOnHover->value();
    const bool HARD          = SHADOW == "hard" && OFFSET > 0;
    const bool SOFT          = SHADOW == "soft";

    // From a box in logical pixels on the bar to the monitor's pixels.
    const auto onScreen = [&](CBox b) { return CBox{barBox.x + b.x * scale, barBox.y + b.y * scale, b.w * scale, b.h * scale}.round(); };

    for (const auto& slot : buttonSlots(barBox.w / scale)) {
        auto&      button  = g_pGlobalState->buttons[slot.index];
        const bool HOVERED = m_hoveredButton == sc<int>(slot.index);
        // Held, and still over it: let go now, and it runs.
        const bool PRESSED = HOVERED && m_pressedButton == sc<int>(slot.index);

        const int  ROUND = std::round((RADIUS < 0 ? button.size / 2.0 : std::min<double>(RADIUS, button.size / 2.0)) * scale);

        // In a hard shadow the face rises off it under the pointer and is
        // pushed into it when pressed; the shadow itself stays put.
        CBox face = slot.box;
        if (HARD)
            face.translate(PRESSED ? Vector2D{sc<double>(OFFSET), sc<double>(OFFSET)} : HOVERED ? Vector2D{-sc<double>(LIFT), -sc<double>(LIFT)} : Vector2D{});

        const CBox FACE = onScreen(face);

        if (HARD)
            g_pHyprOpenGL->renderRect(ctx, onScreen(slot.box.copy().translate({sc<double>(OFFSET), sc<double>(OFFSET)})), withAlpha(dimmed(configColor(c.buttonShadowColor->value()), L), a),
                                      {.round = ROUND, .roundingPower = 2.F});

        // Soft: a raised face, lit from the top left; deeper under the pointer,
        // sunk in when pressed.
        if (SOFT && !PRESSED) {
            const double D = (OFFSET + (HOVERED ? 1 : 0)) * scale;
            const int    R = std::round((RANGE + (HOVERED ? 2 : 0)) * scale);
            // A shadow fades out over its range, inside the box it is given.
            // The light one goes first: where the two overlap, the dark one,
            // which is the one that reads, stays on top.
            g_pHyprOpenGL->renderRoundedShadow(ctx, FACE.copy().translate({-D, -D}).expand(R), ROUND + R, 2.F, R,
                                               dimmedGradient(configColor(c.buttonShadowLightColor->value()), L), a, presentation);
            g_pHyprOpenGL->renderRoundedShadow(ctx, FACE.copy().translate({D, D}).expand(R), ROUND + R, 2.F, R,
                                               dimmedGradient(configColor(c.buttonShadowColor->value()), L), a, presentation);
        }

        CHyprColor bg = button.bgcol;
        if (INACTIVECOLOR > 0 && !m_bWindowHasFocus)
            bg = configColor(INACTIVECOLOR);

        CBox inner = FACE;
        if (BORDER > 0) {
            g_pHyprOpenGL->renderRect(ctx, FACE, withAlpha(dimmed(configColor(c.buttonBorderColor->value()), L), a), {.round = ROUND, .roundingPower = 2.F});
            const double B = std::round(BORDER * scale);
            inner          = CBox{FACE.x + B, FACE.y + B, FACE.w - 2 * B, FACE.h - 2 * B};
        }
        const int INNERROUND = std::max(0, ROUND - sc<int>(std::round(BORDER * scale)));

        if (bg.a > 0 && inner.w > 0 && inner.h > 0)
            g_pHyprOpenGL->renderRect(ctx, inner, withAlpha(dimmed(bg, L), a), {.round = INNERROUND, .roundingPower = 2.F});

        if (SOFT && PRESSED)
            g_pHyprOpenGL->renderInnerGlow(ctx, inner, INNERROUND, 2.F, std::round(RANGE * scale), dimmedGradient(configColor(c.buttonShadowColor->value()), L), 2, a);

        if (HOVERED && !PRESSED && HOVERCOLOR.a > 0)
            g_pHyprOpenGL->renderRect(ctx, inner, withAlpha(HOVERCOLOR, a), {.round = INNERROUND, .roundingPower = 2.F});
        if (PRESSED && PRESSEDCOLOR.a > 0)
            g_pHyprOpenGL->renderRect(ctx, inner, withAlpha(PRESSEDCOLOR, a), {.round = INNERROUND, .roundingPower = 2.F});

        if (ICONONHOVER && m_hoveredButton < 0)
            continue;

        const CHyprColor FG  = button.userfg ? button.fgcol : (bg.r + bg.g + bg.b < 1.5) ? CHyprColor(0xFFFFFFFF) : CHyprColor(0xFF000000);
        const auto       TEX = iconTexture(slot.index, buttonActive(button), scale, FG);
        if (!TEX || TEX->m_texID == 0)
            continue;

        CBox icon = {FACE.x + (FACE.w - TEX->m_size.x) / 2.0, FACE.y + (FACE.h - TEX->m_size.y) / 2.0, TEX->m_size.x, TEX->m_size.y};
        icon.round(); // whole pixels, or the icon is sampled between them and blurs
        g_pHyprOpenGL->renderTexture(ctx, TEX, icon, {.a = a});
    }
}

void CCustardBar::draw(Render::CRenderContext& ctx, PHLMONITOR monitor, const float& a, const Render::SWindowRenderPresentation& presentation) {
    const auto ENABLED = g_pGlobalState->config.enabled->value();

    if (m_bLastEnabledState != ENABLED) {
        m_bLastEnabledState = ENABLED;
        g_pDecorationPositioner->repositionDeco(this);
    }

    // Whether the window has a bar, checked as it is drawn: a window can map,
    // and the config be read, in either order as the plugin loads, and no
    // event is sure to come after both.
    if (const auto W = m_pWindow.lock(); W && keptAway(W) != m_bKeptAway)
        updateRules();

    if (m_hidden || !validMapped(m_pWindow) || !ENABLED)
        return;

    // The blur behind follows the window's fade alone, as Hyprland's own blur
    // behind the window does; `a` carries the window's opacity as well.
    auto data = CCustardBarPassElement::SBarData{this, a, presentation.fadeAlpha, presentation};
    Render::IHyprRenderer::addPassElement(ctx, makeUnique<CCustardBarPassElement>(data));
}

// Hyprland's own blur behind a rect is always at its full size, but behind a
// window it is smaller the more see-through the window is, and it is fainter
// too with ignore_opacity off. Drawn the first way, the bar had a softer
// picture of the desktop than the window under it, and the two met in a step.
// So this asks for it the second way; and for a window behind which Hyprland
// puts its ready-made blur of the wallpaper, as it does when tiled, for that.
float CCustardBar::renderBlur(Render::CRenderContext& ctx, const CBox& box, int round, float a, float fadeA, const Render::SWindowRenderPresentation& presentation) {
    static auto PIGNOREOPACITY = CConfigValue<Config::INTEGER>("decoration:blur:ignore_opacity");

    const auto  PWINDOW = m_pWindow.lock();
    CRegion     damage{ctx.m_data.damage};
    damage.intersect(box);
    if (!PWINDOW || damage.empty())
        return 0.F;

    // A window whose contents do not fill it has its blur drawn as a rect's.
    const auto  SURFACE  = PWINDOW->wlSurface();
    const bool  AS_RECT  = SURFACE && SURFACE->small() && !SURFACE->m_fillIgnoreSmall;
    const float STRENGTH = AS_RECT ? fadeA : a;
    const float ALPHA    = AS_RECT || *PIGNOREOPACITY ? fadeA : a * fadeA;
    const float POWER    = PWINDOW->presentation().roundingPower();

    // Making a blur turns the stencil off, which keeps the bar out from under
    // the window.
    const bool           MASKED = glIsEnabled(GL_STENCIL_TEST);
    SP<Render::ITexture> blurred;
    if (g_pHyprRenderer->shouldUseNewBlurOptimizations(ctx, nullptr, PWINDOW))
        blurred = g_pHyprRenderer->getBlurTexture(ctx);
    else if (const auto FB = g_pHyprRenderer->blurMainFramebuffer(
                 ctx, STRENGTH, damage,
                 {.patternBox = box, .owner = m_pWindow, .shape = Render::SBlurShape{.box = box, .radius = sc<float>(round), .roundingPower = POWER}, .workspacePresentation = presentation});
             FB)
        blurred = FB->getTexture();
    g_pHyprOpenGL->setCapStatus(GL_STENCIL_TEST, MASKED);
    if (!blurred)
        return 0.F;

    const auto SAVEDMODIF  = ctx.m_data.renderModif;
    ctx.m_data.renderModif = {};
    g_pHyprOpenGL->renderTexture(ctx, blurred, box,
                                 {
                                     .damage                      = &damage,
                                     .a                           = ALPHA,
                                     .round                       = round,
                                     .roundingPower               = POWER,
                                     .allowCustomUV               = true,
                                     .allowDim                    = false,
                                     .primarySurfaceUVTopLeft     = box.pos() / blurred->m_size,
                                     .primarySurfaceUVBottomRight = (box.pos() + box.size()) / blurred->m_size,
                                 });
    ctx.m_data.renderModif = SAVEDMODIF;
    return ALPHA;
}

void CCustardBar::renderPass(Render::CRenderContext& ctx, PHLMONITOR pMonitor, const float& a, float blurA, const Render::SWindowRenderPresentation& presentation) {
    const auto  PWINDOW = m_pWindow.lock();

    static auto PENABLEBLURGLOBAL = CConfigValue<Config::BOOL>("decoration:blur:enabled");
    const auto  BARCOLOR          = g_pGlobalState->config.barColor->value();
    const auto  HEIGHT            = g_pGlobalState->config.barHeight->value();
    const auto  PRECEDENCE        = g_pGlobalState->config.barPrecedenceOverBorder->value();
    const auto  ALIGNBUTTONS      = g_pGlobalState->config.barButtonsAlignment->value();
    const auto  ENABLETITLE       = g_pGlobalState->config.barTitleEnabled->value();
    const auto  ENABLEBLUR        = g_pGlobalState->config.barBlur->value();
    const auto  SEPARATOR         = g_pGlobalState->config.separatorSize->value();

    const bool  FOCUSED = PWINDOW == Desktop::focusState()->window();
    if (FOCUSED != m_bWindowHasFocus) {
        m_bWindowHasFocus = FOCUSED;
        m_bButtonsDirty   = true;
    }

    const CHyprColor DEST_COLOR = m_bForcedBarColor.value_or(configColor(BARCOLOR));
    if (DEST_COLOR != m_cRealBarColor->goal())
        *m_cRealBarColor = DEST_COLOR;

    m_fLight    = lightKept(PWINDOW);
    m_fTexLight = std::round(m_fLight * 64.F) / 64.F;

    CHyprColor color = dimmed(m_cRealBarColor->value(), m_fLight);

    color.a *= a;
    const bool BUTTONSRIGHT = ALIGNBUTTONS != "left";
    const bool SHOULDBLUR   = ENABLEBLUR && *PENABLEBLURGLOBAL && color.a < 1.F;

    if (HEIGHT < 1) {
        m_iLastHeight = HEIGHT;
        return;
    }

    const auto PWORKSPACE      = PWINDOW->m_workspace;
    const auto WORKSPACEOFFSET = PWORKSPACE && !(PWINDOW->m_state & Desktop::View::WINDOW_STATE_PINNED) ? PWORKSPACE->m_renderOffset->value() : Vector2D();

    const auto ROUNDING = PWINDOW->presentation().rounding() + (PRECEDENCE ? 0 : PWINDOW->presentation().borderSize());

    const auto scaledRounding = ROUNDING > 0 ? ROUNDING * pMonitor->m_scale - 2 /* idk why but otherwise it looks bad due to the gaps */ : 0;

    m_seExtents = {{0, sc<int>(HEIGHT)}, {}};

    const auto DECOBOX = assignedBoxGlobal();

    const auto BARBUF = DECOBOX.size() * pMonitor->m_scale;

    CBox       titleBarBox = {DECOBOX.x - pMonitor->m_position.x, DECOBOX.y - pMonitor->m_position.y, DECOBOX.w,
                              DECOBOX.h + ROUNDING * 3 /* to fill the bottom cuz we can't disable rounding there */};

    titleBarBox.translate(PWINDOW->presentation().floatingOffset()).scale(pMonitor->m_scale).round();

    if (titleBarBox.w < 1 || titleBarBox.h < 1)
        return;

    g_pHyprOpenGL->scissor(ctx, titleBarBox);

    if (ROUNDING) {
        CBox windowBox = {PWINDOW->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT).x + PWINDOW->presentation().floatingOffset().x - pMonitor->m_position.x,
                          PWINDOW->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT).y + PWINDOW->presentation().floatingOffset().y - pMonitor->m_position.y,
                          PWINDOW->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT).x, PWINDOW->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT).y};

        if (windowBox.w < 1 || windowBox.h < 1)
            return;

        // the stencil write mask may have been left at 0 by an earlier pass (e.g. blur),
        // which would make both the clear and the window cutout below silently do nothing
        glStencilMask(0xFF);
        glClearStencil(0);
        glClear(GL_STENCIL_BUFFER_BIT);

        g_pHyprOpenGL->setCapStatus(GL_STENCIL_TEST, true);

        glStencilFunc(GL_ALWAYS, 1, -1);
        glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);

        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);

        windowBox.translate(WORKSPACEOFFSET).scale(pMonitor->m_scale).round();

        // The bar is cut only where the window covers a pixel whole: along the
        // curve its edge is smoothed, and the bar has to be there behind it.
        // Hyprland draws that curve one pixel less round than it is set. The
        // shape cut is two pixels inside it round the same center, as the
        // stencil takes every pixel it touches. The straight edges, which are
        // not smoothed, are cut one pixel in.
        const auto CUT = [&](const CBox& b, int round) {
            if (b.w >= 1 && b.h >= 1)
                g_pHyprOpenGL->renderRect(ctx, b, CHyprColor(0, 0, 0, 0),
                                          CHyprOpenGLImpl::SRectRenderData{.round = round, .roundingPower = m_pWindow->presentation().roundingPower()});
        };
        const double R = std::round(ROUNDING * pMonitor->m_scale);
        const CBox&  W = windowBox;
        CUT({W.x + 2, W.y + 2, W.w - 4, W.h - 4}, std::max(0, sc<int>(R) - 3));
        CUT({W.x + R, W.y + 1, W.w - 2 * R, W.h - 2}, 0);
        CUT({W.x + 1, W.y + R, W.w - 2, W.h - 2 * R}, 0);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

        // Nothing drawn from here marks what it draws, or the blur would keep
        // the color from going over it.
        glStencilFunc(GL_NOTEQUAL, 1, -1);
        glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
    }

    // Hyprland dims the blur behind a window along with the window, but never
    // the blur behind a rect. Left so, a see-through bar comes out brighter
    // than the window under it, so the blur is darkened here by black of the
    // dim's strength, laid between it and the bar's color.
    const float BLURRED = SHOULDBLUR ? renderBlur(ctx, titleBarBox, sc<int>(scaledRounding), a, blurA, presentation) : 0.F;
    g_pHyprOpenGL->renderRect(ctx, titleBarBox, BLURRED > 0.F ? overBlack(color, (1.F - m_fLight) * BLURRED) : color,
                              CHyprOpenGLImpl::SRectRenderData{.round = sc<int>(scaledRounding), .roundingPower = m_pWindow->presentation().roundingPower()});

    // render title
    const int  SCALEDTEXTSIZE = std::round(g_pGlobalState->config.barTextSize->value() * pMonitor->m_scale);
    const auto TITLE          = m_forcedTitle.value_or(PWINDOW->metadata().title());
    if (ENABLETITLE &&
        (m_szLastTitle != TITLE || m_bWindowSizeChanged || !m_pTextTex || m_pTextTex->m_texID == 0 || m_bTitleColorChanged || m_iLastScaledTextSize != SCALEDTEXTSIZE ||
         m_fTitleLight != m_fTexLight)) {
        m_szLastTitle = TITLE;
        m_fTitleLight = m_fTexLight;
        renderBarTitle(BARBUF, pMonitor->m_scale);
        m_iLastScaledTextSize = SCALEDTEXTSIZE;
    }

    if (ROUNDING) {
        // cleanup stencil
        glClearStencil(0);
        glClear(GL_STENCIL_BUFFER_BIT);
        g_pHyprOpenGL->setCapStatus(GL_STENCIL_TEST, false);
        glStencilMask(-1);
        glStencilFunc(GL_ALWAYS, 1, 0xFF);
    }

    CBox textBox = {titleBarBox.x, titleBarBox.y, BARBUF.x, BARBUF.y};

    // The line between the bar and the window, along the bar's bottom.
    if (SEPARATOR > 0) {
        const double S = std::round(SEPARATOR * pMonitor->m_scale);
        g_pHyprOpenGL->renderRect(ctx, CBox{textBox.x, textBox.y + textBox.h - S, textBox.w, S}, withAlpha(dimmed(configColor(g_pGlobalState->config.separatorColor->value()), m_fLight), a),
                                  {});
    }

    if (ENABLETITLE && m_pTextTex) {
        const auto BARPADDING       = g_pGlobalState->config.barPadding->value();
        const auto BARBUTTONPADDING = g_pGlobalState->config.barButtonPadding->value();
        const auto ALIGN            = g_pGlobalState->config.barTextAlign->value();

        float      buttonSizes = BARBUTTONPADDING;
        for (auto& b : g_pGlobalState->buttons) {
            buttonSizes += b.size + BARBUTTONPADDING;
        }

        const auto scaledBorderSize  = PWINDOW->presentation().borderSize() * pMonitor->m_scale;
        const auto scaledButtonsSize = buttonSizes * pMonitor->m_scale;
        const auto scaledBarPadding  = BARPADDING * pMonitor->m_scale;
        const auto xOffset           = ALIGN == "left" ? std::round(scaledBarPadding + (BUTTONSRIGHT ? 0 : scaledButtonsSize)) :
                                                         std::round(((BARBUF.x - scaledBorderSize) / 2.0 - m_pTextTex->m_size.x / 2.0));
        const auto yOffset           = std::round((BARBUF.y - SEPARATOR * pMonitor->m_scale - m_pTextTex->m_size.y) / 2.0);
        CBox       titleBox          = {textBox.x + xOffset, textBox.y + yOffset, m_pTextTex->m_size.x, m_pTextTex->m_size.y};

        g_pHyprOpenGL->renderTexture(ctx, m_pTextTex, titleBox, {.a = a});
    }

    renderButtons(ctx, textBox, pMonitor->m_scale, a, presentation);
    m_bButtonsDirty = false;

    g_pHyprOpenGL->scissor(ctx, nullptr);

    m_bWindowSizeChanged = false;
    m_bTitleColorChanged = false;

    // dynamic updates change the extents
    if (m_iLastHeight != HEIGHT) {
        PWINDOW->layoutTarget()->recalc();
        m_iLastHeight = HEIGHT;
    }
}

eDecorationType CCustardBar::getDecorationType() {
    return DECORATION_CUSTOM;
}

void CCustardBar::updateWindow(PHLWINDOW pWindow) {
    damageEntire();
}

void CCustardBar::onConfigReloaded() {
    m_bButtonsDirty      = true;
    m_bTitleColorChanged = true;
    m_pTextTex           = nullptr;
    // Every icon, not only those drawn next: a button's other icon, or one
    // that shows on hover, would otherwise come back as it was.
    m_iconFaces.clear();

    // floating_only may have changed.
    updateRules();

    g_pDecorationPositioner->repositionDeco(this);
    damageEntire();
}

void CCustardBar::damageEntire() {
    // With room for the buttons' shadows and lift, which reach past the bar,
    // and for the window's top corners, which the bar goes on under and over.
    CBox box = assignedBoxGlobal().expand(g_pGlobalState->config.buttonShadowOffset->value() + g_pGlobalState->config.buttonShadowRange->value() + 2);
    if (const auto WINDOW = m_pWindow.lock())
        box.h += WINDOW->presentation().rounding() + WINDOW->presentation().borderSize();
    g_pHyprRenderer->damageBox(box);
}

CHyprColor CCustardBar::drawnColor(float a) {
    return withAlpha(dimmed(m_cRealBarColor->value(), m_fLight), a);
}

Vector2D CCustardBar::cursorRelativeToBar() {
    return g_pInputManager->getMouseCoordsInternal() - assignedBoxGlobal().pos();
}

eDecorationLayer CCustardBar::getDecorationLayer() {
    return DECORATION_LAYER_UNDER;
}

uint64_t CCustardBar::getDecorationFlags() {
    return DECORATION_ALLOWS_MOUSE_INPUT | (g_pGlobalState->config.barPartOfWindow->value() ? DECORATION_PART_OF_MAIN_WINDOW : 0);
}

CBox CCustardBar::assignedBoxGlobal() {
    if (!validMapped(m_pWindow))
        return {};

    CBox box = m_bAssignedBox;
    box.translate(g_pDecorationPositioner->getEdgeDefinedPoint(DECORATION_EDGE_TOP, m_pWindow.lock()));

    const auto PWORKSPACE      = m_pWindow->m_workspace;
    const auto WORKSPACEOFFSET = PWORKSPACE && !(m_pWindow->m_state & Desktop::View::WINDOW_STATE_PINNED) ? PWORKSPACE->m_renderOffset->value() : Vector2D();

    return box.translate(WORKSPACEOFFSET);
}

PHLWINDOW CCustardBar::getOwner() {
    return m_pWindow.lock();
}

void CCustardBar::setTitle(std::optional<std::string> title) {
    m_forcedTitle = std::move(title);
    damageEntire();
}

bool CCustardBar::keptAway(PHLWINDOW window) {
    if (g_pGlobalState->config.floatingOnly->value() && !window->isFloating())
        return true;
    // Hyprland draws no decorations on these: splash screens and menus from
    // X11, windows ruled undecorated, and a window filling its monitor.
    return !window->m_ruleApplicator->decorate().valueOrDefault() || window->backend().traits().suggestsNoBorder ||
        Fullscreen::controller()->getFullscreenModes(window).internal == Fullscreen::FSMODE_FULLSCREEN;
}

void CCustardBar::updateRules() {
    const auto PWINDOW              = m_pWindow.lock();
    if (!PWINDOW)
        return;

    auto       prevHidden           = m_hidden;
    auto       prevForcedTitleColor = m_bForcedTitleColor;

    m_bForcedBarColor   = std::nullopt;
    m_bForcedTitleColor = std::nullopt;
    m_hidden            = false;

    if (PWINDOW->m_ruleApplicator->m_otherProps.props.contains(g_pGlobalState->nobarRuleIdx))
        m_hidden = truthy(PWINDOW->m_ruleApplicator->m_otherProps.props.at(g_pGlobalState->nobarRuleIdx)->effect);
    if (PWINDOW->m_ruleApplicator->m_otherProps.props.contains(g_pGlobalState->barColorRuleIdx))
        m_bForcedBarColor = CHyprColor(Config::ParserUtils::parseColor(PWINDOW->m_ruleApplicator->m_otherProps.props.at(g_pGlobalState->barColorRuleIdx)->effect).value_or(0));
    if (PWINDOW->m_ruleApplicator->m_otherProps.props.contains(g_pGlobalState->titleColorRuleIdx))
        m_bForcedTitleColor = CHyprColor(Config::ParserUtils::parseColor(PWINDOW->m_ruleApplicator->m_otherProps.props.at(g_pGlobalState->titleColorRuleIdx)->effect).value_or(0));

    // Hyprland reads a window's rules again when it floats or tiles, so this
    // is where a bar comes and goes with floating.
    m_bKeptAway = keptAway(PWINDOW);
    if (m_bKeptAway)
        m_hidden = true;

    if (prevHidden != m_hidden) {
        m_hoveredButton = -1;
        m_pressedButton = -1;
        g_pDecorationPositioner->repositionDeco(this);
    }
    if (prevForcedTitleColor != m_bForcedTitleColor)
        m_bTitleColorChanged = true;
}
