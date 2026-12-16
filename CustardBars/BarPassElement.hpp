#pragma once
#include <hyprland/src/render/pass/PassElement.hpp>
#include <hyprland/src/render/WindowRenderPresentation.hpp>

class CCustardBar;

class CCustardBarPassElement : public IPassElement {
  public:
    struct SBarData {
        CCustardBar* deco = nullptr;
        float        a    = 1.F;
        // The window's fade alone, without its opacity, which the blur behind
        // takes in its own way.
        float                             blurA = 1.F;
        Render::SWindowRenderPresentation presentation;
    };

    CCustardBarPassElement(const SBarData& data_);
    virtual ~CCustardBarPassElement() = default;

    virtual std::vector<UP<IPassElement>> draw(Render::CRenderContext& ctx) override;
    virtual bool                          needsLiveBlur(Render::CRenderContext&) override;
    virtual bool                          needsPrecomputeBlur(Render::CRenderContext&) override;
    virtual std::optional<CBox>           boundingBox(Render::CRenderContext& ctx) override;

    virtual const char*                   passName() override {
        return "CCustardBarPassElement";
    }

    virtual ePassElementType type() override {
        return EK_CUSTOM;
    }

  private:
    bool     blurs();
    bool     blurIsReady(Render::CRenderContext& ctx);

    SBarData data;
};
