#pragma once

#define WLR_USE_UNSTABLE

#include <array>

#include <hyprland/src/render/decorations/IHyprWindowDecoration.hpp>
#include <hyprland/src/render/OpenGL.hpp>
#include <hyprland/src/render/gl/GLTexture.hpp>
#include <hyprland/src/render/WindowRenderPresentation.hpp>
#include <hyprland/src/devices/IPointer.hpp>
#include <hyprland/src/devices/ITouch.hpp>
#include <hyprland/src/desktop/rule/windowRule/WindowRule.hpp>
#include <hyprland/src/helpers/AnimatedVariable.hpp>
#include <hyprland/src/helpers/time/Time.hpp>
#include <hyprland/src/helpers/signal/Signal.hpp>
#include "globals.hpp"

#define private public
#include <hyprland/src/managers/input/InputManager.hpp>
#undef private

namespace Event {
    struct SCallbackInfo;
}

class CCustardBar : public IHyprWindowDecoration {
  public:
    static constexpr const char* NAME = "CustardBar";

    CCustardBar(PHLWINDOW);
    virtual ~CCustardBar();

    virtual SDecorationPositioningInfo getPositioningInfo();

    virtual void                       onPositioningReply(const SDecorationPositioningReply& reply);

    virtual void                       draw(Render::CRenderContext& ctx, PHLMONITOR monitor, const float& a, const Render::SWindowRenderPresentation& presentation);

    virtual eDecorationType            getDecorationType();

    virtual void                       updateWindow(PHLWINDOW);

    virtual void                       damageEntire();

    virtual eDecorationLayer           getDecorationLayer();

    virtual uint64_t                   getDecorationFlags();

    bool                               m_bButtonsDirty = true;

    virtual std::string                getDisplayName();

    PHLWINDOW                          getOwner();

    void                               updateRules();
    void                               setTitle(std::optional<std::string> title);
    void                               onConfigReloaded();

    // Whether the bar is drawn: enabled, not ruled out, and on a window that
    // has one (see keptAway). What is not drawn takes no input either.
    bool                               shown();

    CBox                               assignedBoxGlobal();

    // The bar's color as it was last drawn, dim and all, at opacity `a`.
    CHyprColor                         drawnColor(float a);

    WP<CCustardBar>                    m_self;

  private:
    // A button's place on the bar, in logical pixels from the bar's top left.
    struct SSlot {
        size_t index;
        CBox   box;
    };

    SBoxExtents                m_seExtents;

    PHLWINDOWREF               m_pWindow;

    CBox                       m_bAssignedBox;

    SP<Render::ITexture>       m_pTextTex;

    bool                       m_bWindowSizeChanged = false;
    bool                       m_hidden             = false;
    bool                       m_bTitleColorChanged = false;
    bool                       m_bBarHovered        = false;
    bool                       m_bLastEnabledState  = false;
    bool                       m_bWindowHasFocus    = false;
    // Whether the window was one without a bar when the rules were last read.
    bool                       m_bKeptAway          = false;
    std::optional<CHyprColor>  m_bForcedBarColor;
    std::optional<CHyprColor>  m_bForcedTitleColor;
    std::optional<std::string> m_forcedTitle;

    // The button under the pointer, and the one a press began on; -1 for none.
    int                        m_hoveredButton = -1;
    int                        m_pressedButton = -1;

    Time::steady_tp            m_lastMouseDown = Time::steadyNow();

    PHLANIMVAR<CHyprColor>     m_cRealBarColor;

    // How much of its color the bar keeps under the window's dim, 1 for all
    // of it; and the same for the textures, in steps, so a dim fading in
    // redraws the title and icons a few times rather than every frame.
    float                      m_fLight      = 1.F;
    float                      m_fTexLight   = 1.F;
    float                      m_fTitleLight = 1.F;

    // Each button's icon as this bar last drew it, plain and active: kept
    // per bar, since an unfocused bar may draw them dimmed.
    std::vector<std::array<SIconFace, 2>> m_iconFaces;

    Vector2D                   cursorRelativeToBar();

    void renderPass(Render::CRenderContext& ctx, PHLMONITOR, float const& a, float blurA, const Render::SWindowRenderPresentation& presentation);
    void renderBarTitle(const Vector2D& bufferSize, const float scale);
    void renderButtons(Render::CRenderContext& ctx, const CBox& barBox, const float scale, const float a, const Render::SWindowRenderPresentation& presentation);
    SP<Render::ITexture> iconTexture(size_t index, bool active, float scale, const CHyprColor& color);
    static float         lightKept(PHLWINDOW window);
    // The blur behind the bar, the very one Hyprland draws behind the window.
    // How opaque it was drawn, 0 if there was none to draw.
    float                renderBlur(Render::CRenderContext& ctx, const CBox& box, int round, float a, float fadeA, const Render::SWindowRenderPresentation& presentation);
    bool                 buttonActive(const SCustardButton& button);
    // Whether the window has no bar to draw, whatever the rules of the bar's
    // own say: tiled under floating_only, undecorated, or fullscreen.
    static bool          keptAway(PHLWINDOW window);

    std::vector<SSlot>   buttonSlots(double barWidth);
    int                  buttonAt(const Vector2D& coords);

    // Whether a press or a pointer at `pos`, in the layout's coordinates, is
    // this window's bar's to take.
    bool                 inputIsValid(const Vector2D& pos);
    // Whether a bind of the user's takes this mouse button as it is pressed now.
    static bool          boundElsewhere(uint32_t button);
    void                 onMouseButton(Event::SCallbackInfo& info, IPointer::SButtonEvent e);
    void                 onTouchDown(Event::SCallbackInfo& info, ITouch::SDownEvent e);
    void                 onTouchUp(Event::SCallbackInfo& info, ITouch::SUpEvent e);
    void                 onMouseMove(Vector2D coords);
    void                 onTouchMove(Event::SCallbackInfo& info, ITouch::SMotionEvent e);

    void                 handleDownEvent(Event::SCallbackInfo& info, std::optional<ITouch::SDownEvent> touchEvent);
    void                 handleUpEvent(Event::SCallbackInfo& info);
    bool                 startTopEdgeResize(Event::SCallbackInfo& info, PHLWINDOW window, const Vector2D& coords);
    void                 handleMovement();
    void                 endDrag();
    Vector2D             touchPosition(const Vector2D& pos);

    CHyprSignalListener  m_pMouseButtonCallback;
    CHyprSignalListener  m_pTouchDownCallback;
    CHyprSignalListener  m_pTouchUpCallback;

    CHyprSignalListener  m_pTouchMoveCallback;
    CHyprSignalListener  m_pMouseMoveCallback;

    std::string          m_szLastTitle;
    int                  m_iLastScaledTextSize = 0;

    bool                 m_bDraggingThis  = false;
    bool                 m_bTouchEv       = false;
    bool                 m_bDragPending   = false;
    bool                 m_bCancelledDown = false;
    int                  m_touchId        = 0;

    // Buttons other than the left one pressed on the bar, whose releases are
    // kept from the window as their presses were.
    std::vector<uint32_t> m_swallowed;

    // A touch: the monitor it is on and where it began. And its drag: where
    // the pointer was then, and what it did to the window that its end undoes.
    PHLMONITORREF        m_touchMonitor;
    Vector2D             m_touchFrom;
    Vector2D             m_pointerFrom;
    bool                 m_touchFloated   = false;
    bool                 m_touchPinned    = false;

    // for dynamic updates
    int m_iLastHeight = 0;

    friend class CCustardBarPassElement;
};
