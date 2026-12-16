#pragma once

#define WLR_USE_UNSTABLE

#include <array>

#include <hyprland/src/render/decorations/IHyprWindowDecoration.hpp>
#include <hyprland/src/render/pass/PassElement.hpp>
#include <hyprland/src/render/WindowRenderPresentation.hpp>
#include <hyprland/src/render/gl/GLTexture.hpp>
#include "globals.hpp"

class CCustardBar;

// The bar's color again, over the window's two rounded top corners.
//
// Hyprland smooths the corner of the blur behind a window, and the corner of
// the window over that. A pixel half covered by both keeps a quarter of the
// blur, which is the desktop's: a thin curve of it between the window and its
// bar, whatever the bar draws under them. This draws over that curve.
class CCustardCorners : public IHyprWindowDecoration {
  public:
    CCustardCorners(PHLWINDOW, WP<CCustardBar>);
    virtual ~CCustardCorners() = default;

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
    PHLWINDOWREF    m_window;
    WP<CCustardBar> m_bar;

    // The left and right corner as last drawn, and what for.
    std::array<SP<Render::ITexture>, 2> m_textures;
    int                                 m_round = 0;
    float                               m_power = 0.F;
    CHyprColor                          m_color;
};

class CCustardCornersPassElement : public IPassElement {
  public:
    struct SData {
        CCustardCorners*                  deco = nullptr;
        float                             a    = 1.F;
        Render::SWindowRenderPresentation presentation;
        CBox                              box; // monitor-local, logical
    };

    CCustardCornersPassElement(const SData& data_) : data(data_) {}
    virtual ~CCustardCornersPassElement() = default;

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
        return "CCustardCornersPassElement";
    }
    virtual ePassElementType type() override {
        return EK_CUSTOM;
    }

  private:
    SData data;
};
