#pragma once

#define WLR_USE_UNSTABLE

#include <hyprland/src/render/decorations/IHyprWindowDecoration.hpp>
#include <hyprland/src/render/pass/PassElement.hpp>
#include <hyprland/src/render/WindowRenderPresentation.hpp>
#include "globals.hpp"

class CCustardBar;

// The hard drop shadow under a window with a bar, down and to the right, as
// neubrutalism casts it. It is cut out under the window and its bar, so a
// see-through window does not show it through itself.
class CCustardShadow : public IHyprWindowDecoration {
  public:
    CCustardShadow(PHLWINDOW, WP<CCustardBar>);
    virtual ~CCustardShadow() = default;

    virtual SDecorationPositioningInfo getPositioningInfo();
    virtual void                       onPositioningReply(const SDecorationPositioningReply& reply);
    virtual void                       draw(Render::CRenderContext& ctx, PHLMONITOR monitor, const float& a, const Render::SWindowRenderPresentation& presentation);
    virtual eDecorationType            getDecorationType();
    virtual void                       updateWindow(PHLWINDOW);
    virtual void                       damageEntire();
    virtual eDecorationLayer           getDecorationLayer();
    virtual uint64_t                   getDecorationFlags();
    virtual std::string                getDisplayName();

    void                               renderPass(Render::CRenderContext& ctx, PHLMONITOR, float a, const Render::SWindowRenderPresentation& presentation);

  private:
    // How far the shadow falls now; 0 when there is none to draw.
    int             offset();

    PHLWINDOWREF    m_window;
    WP<CCustardBar> m_bar;
    int             m_reportedOffset = 0;
};

class CCustardShadowPassElement : public IPassElement {
  public:
    struct SData {
        CCustardShadow*                   deco = nullptr;
        float                             a    = 1.F;
        Render::SWindowRenderPresentation presentation;
        CBox                              box; // monitor-local, logical, for occlusion
    };

    CCustardShadowPassElement(const SData& data_) : data(data_) {}
    virtual ~CCustardShadowPassElement() = default;

    virtual std::vector<UP<IPassElement>> draw(Render::CRenderContext& ctx) override;
    virtual bool                          needsLiveBlur(Render::CRenderContext&) override {
        return false;
    }
    virtual bool needsPrecomputeBlur(Render::CRenderContext&) override {
        return false;
    }
    virtual std::optional<CBox> boundingBox(Render::CRenderContext& ctx) override {
        return data.box;
    }
    virtual const char* passName() override {
        return "CCustardShadowPassElement";
    }
    virtual ePassElementType type() override {
        return EK_CUSTOM;
    }

  private:
    SData data;
};
