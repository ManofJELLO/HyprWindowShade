#pragma once

#include <hyprland/src/plugins/PluginAPI.hpp>
#include <hyprland/src/render/Texture.hpp>
#include <hyprland/src/config/values/types/BoolValue.hpp>
#include <hyprland/src/config/values/types/IntValue.hpp>
#include <hyprland/src/config/values/types/StringValue.hpp>
#include <hyprland/src/config/values/types/ColorValue.hpp>
#include <hyprland/src/config/values/types/FontWeightValue.hpp>

#include <optional>

inline HANDLE PHANDLE = nullptr;

// One drawn face of a button's icon: the text or picture, made into a texture
// for one scale, one color and one dim.
struct SIconFace {
    SP<Render::ITexture> tex;
    float                scale = 0;
    CHyprColor           color;
    float                light = 1;
};

struct SCustardButton {
    std::string cmd    = "";
    bool        userfg = false;
    CHyprColor  fgcol  = CHyprColor(1, 1, 1, 1);
    CHyprColor  bgcol  = CHyprColor(0, 0, 0, 0);
    float       size   = 10;
    // The icon's height; 0 for the usual 0.62 of the size.
    float       iconSize = 0;
    // Text, drawn in the bar's font, or a PNG. A PNG is drawn in the icon's
    // color from its alpha unless `tint` is off.
    std::string icon  = "";
    std::string image = "";
    bool        tint  = true;
    // A second icon for when the window is in `activeWhen`: "maximized",
    // "floating", "fullscreen" or "pinned".
    std::string iconActive  = "";
    std::string imageActive = "";
    std::string activeWhen  = "";
};

class CCustardBar;

struct SGlobalState {
    std::vector<SCustardButton> buttons;
    std::vector<WP<CCustardBar>> bars;
    uint32_t                     nobarRuleIdx      = 0;
    uint32_t                     barColorRuleIdx   = 0;
    uint32_t                     titleColorRuleIdx = 0;

    struct {
        SP<Config::Values::CColorValue>      barColor, textColor, inactiveButtonColor, separatorColor, buttonBorderColor, buttonShadowColor, buttonShadowLightColor,
            buttonHoverColor, buttonPressedColor, windowShadowColor;
        SP<Config::Values::CIntValue>        barHeight, barTextSize, barPadding, barButtonPadding, separatorSize, buttonRadius, buttonBorderSize, buttonShadowOffset,
            buttonShadowRange, buttonHoverLift, windowShadowOffset;
        SP<Config::Values::CFontWeightValue> barTextWeight;
        SP<Config::Values::CBoolValue>       barBlur, barTitleEnabled, barPartOfWindow, barPrecedenceOverBorder, enabled, iconOnHover, buttonsOnHover, floatingOnly,
            dimWithWindow;
        SP<Config::Values::CStringValue>     barTextFont, barTextAlign, barButtonsAlignment, onDoubleClick, buttonShadow;
    } config;
};

inline UP<SGlobalState> g_pGlobalState;
