// CustardBars: title bars for Hyprland windows, drawn to match hyprcustard's
// styles. Began as hyprbars (see LICENSE); what it adds:
//  - bars on floating windows only, unless floating_only is off;
//  - button faces with a radius, border, hard or soft shadow, and hover and
//    press states, and icons from PNGs as well as text;
//  - a second icon for when the window is maximized, floating, fullscreen or
//    pinned;
//  - a hard drop shadow under a window with a bar, cut out under the window;
//  - the bar's blur faded only with the window, as Hyprland fades the
//    window's own, not dimmed again by the window's opacity;
//  - a button acts on release, over the button it was pressed on, so a press
//    can be taken back by moving off.
#define WLR_USE_UNSTABLE

#include <unistd.h>

#include <any>
#include <hyprland/src/Compositor.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/view/window/WindowPresentation.hpp>
#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/config/ConfigManager.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/desktop/rule/windowRule/WindowRuleEffectContainer.hpp>
#include <hyprland/src/config/lua/bindings/LuaBindingsInternal.hpp>
#include <hyprland/src/config/lua/types/LuaConfigColor.hpp>
#include <hyprland/src/state/MonitorState.hpp>

#include <algorithm>

#include "barDeco.hpp"
#include "shadowDeco.hpp"
#include "cornerDeco.hpp"
#include "globals.hpp"

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

// Do NOT change this function.
APICALL EXPORT std::string PLUGIN_API_VERSION() {
    return HYPRLAND_API_VERSION;
}

static void onNewWindow(PHLWINDOW window) {
    if (std::ranges::any_of(window->presentation().decorations(), [](const auto& d) { return d->getDisplayName() == CCustardBar::NAME; }))
        return;

    auto bar = Hyprutils::Memory::makeShared<CCustardBar>(window);
    g_pGlobalState->bars.emplace_back(bar);
    bar->m_self = bar;
    bar->updateRules();

    auto shadow  = Hyprutils::Memory::makeShared<CCustardShadow>(window, bar);
    auto corners = Hyprutils::Memory::makeShared<CCustardCorners>(window, bar);
    HyprlandAPI::addWindowDecoration(PHANDLE, window, std::move(bar));
    HyprlandAPI::addWindowDecoration(PHANDLE, window, std::move(shadow));
    HyprlandAPI::addWindowDecoration(PHANDLE, window, std::move(corners));
}

static void onPreConfigReload() {
    g_pGlobalState->buttons.clear();
}

static void onConfigReloaded() {
    for (auto& b : g_pGlobalState->bars) {
        if (!b)
            continue;

        b->onConfigReloaded();
    }
}

static void onUpdateWindowRules(PHLWINDOW window) {
    const auto BARIT = std::find_if(g_pGlobalState->bars.begin(), g_pGlobalState->bars.end(), [window](const auto& bar) { return bar && bar->getOwner() == window; });

    if (BARIT == g_pGlobalState->bars.end())
        return;

    (*BARIT)->updateRules();
    window->updateWindowData();
}

// A string field of the table at index 1; absent leaves `out` alone. False
// for a field that is there but not a string.
static bool optString(lua_State* L, const char* field, std::string& out) {
    Hyprutils::Utils::CScopeGuard x([L] { lua_pop(L, 1); });
    lua_getfield(L, 1, field);
    if (lua_isnoneornil(L, -1))
        return true;
    if (!lua_isstring(L, -1))
        return false;
    out = lua_tostring(L, -1);
    return true;
}

// A color field; absent leaves `out` alone.
static bool optColor(lua_State* L, const char* field, CHyprColor& out, bool* set = nullptr) {
    Hyprutils::Utils::CScopeGuard x([L] { lua_pop(L, 1); });
    lua_getfield(L, 1, field);
    if (lua_isnoneornil(L, -1))
        return true;

    Config::Lua::CLuaConfigColor parser(0);
    auto                         err = parser.parse(L);
    if (err.errorCode != Config::Lua::PARSE_ERROR_OK)
        return false;

    out = parser.parsed();
    if (set)
        *set = true;
    return true;
}

static bool optNumber(lua_State* L, const char* field, float& out, bool required) {
    Hyprutils::Utils::CScopeGuard x([L] { lua_pop(L, 1); });
    lua_getfield(L, 1, field);
    if (lua_isnoneornil(L, -1))
        return !required;
    if (!lua_isnumber(L, -1))
        return false;
    out = lua_tonumber(L, -1);
    return true;
}

int newLuaButton(lua_State* L) {
    using Config::Lua::Bindings::Internal::configError;

    if (!lua_istable(L, 1))
        return configError(L, "add_button: expected a table { size, action, icon or image, ... }");

    SCustardButton button;

    if (!optColor(L, "bg_color", button.bgcol))
        return configError(L, "add_button: failed to parse bg_color");
    if (!optColor(L, "fg_color", button.fgcol, &button.userfg))
        return configError(L, "add_button: failed to parse fg_color");
    if (!optNumber(L, "size", button.size, true))
        return configError(L, "add_button: size must be a number");
    if (!optNumber(L, "icon_size", button.iconSize, false))
        return configError(L, "add_button: icon_size must be a number");
    if (!optString(L, "icon", button.icon))
        return configError(L, "add_button: icon must be a string");
    if (!optString(L, "image", button.image))
        return configError(L, "add_button: image must be a path");
    if (!optString(L, "icon_active", button.iconActive))
        return configError(L, "add_button: icon_active must be a string");
    if (!optString(L, "image_active", button.imageActive))
        return configError(L, "add_button: image_active must be a path");
    if (!optString(L, "active_when", button.activeWhen))
        return configError(L, "add_button: active_when must be a string");
    if (!button.activeWhen.empty() && button.activeWhen != "maximized" && button.activeWhen != "floating" && button.activeWhen != "fullscreen" &&
        button.activeWhen != "pinned")
        return configError(L, "add_button: active_when must be maximized, floating, fullscreen or pinned");
    if (!optString(L, "action", button.cmd))
        return configError(L, "add_button: action must be a string");

    {
        Hyprutils::Utils::CScopeGuard x([L] { lua_pop(L, 1); });
        lua_getfield(L, 1, "tint");
        if (!lua_isnoneornil(L, -1))
            button.tint = lua_toboolean(L, -1);
    }

    g_pGlobalState->buttons.push_back(std::move(button));

    for (auto& b : g_pGlobalState->bars) {
        if (b)
            b->m_bButtonsDirty = true;
    }

    return 0;
}

int setLuaTitle(lua_State* L) {
    const auto WINDOW = Config::Lua::Bindings::Internal::windowFromLuaSelectorOrObject(L, 1, "hl.plugin.custardbars.set_title");
    if (!WINDOW)
        return Config::Lua::Bindings::Internal::configError(L, "hl.plugin.custardbars.set_title: expected a window");

    const auto BARIT = std::ranges::find_if(g_pGlobalState->bars, [&WINDOW](const auto& bar) { return bar && bar->getOwner() == WINDOW; });
    if (BARIT == g_pGlobalState->bars.end())
        return Config::Lua::Bindings::Internal::configError(L, "hl.plugin.custardbars.set_title: the window has no bar");

    (*BARIT)->setTitle(lua_isnoneornil(L, 2) ? std::nullopt : std::optional<std::string>{luaL_checkstring(L, 2)});
    return 0;
}

APICALL EXPORT PLUGIN_DESCRIPTION_INFO PLUGIN_INIT(HANDLE handle) {
    PHANDLE = handle;

    const std::string HASH        = __hyprland_api_get_hash();
    const std::string CLIENT_HASH = __hyprland_api_get_client_hash();

    if (HASH != CLIENT_HASH) {
        HyprlandAPI::addNotification(PHANDLE, "[CustardBars] Failure in initialization: Version mismatch (headers ver is not equal to running hyprland ver)",
                                     CHyprColor{1.0, 0.2, 0.2, 1.0}, 5000);
        throw std::runtime_error("[CustardBars] Version mismatch");
    }

    g_pGlobalState                    = makeUnique<SGlobalState>();
    g_pGlobalState->nobarRuleIdx      = Desktop::Rule::windowEffects()->registerEffect("custardbars:no_bar");
    g_pGlobalState->barColorRuleIdx   = Desktop::Rule::windowEffects()->registerEffect("custardbars:bar_color");
    g_pGlobalState->titleColorRuleIdx = Desktop::Rule::windowEffects()->registerEffect("custardbars:title_color");

    static auto P  = Event::bus()->m_events.window.open.listen([&](PHLWINDOW w) { onNewWindow(w); });
    static auto P3 = Event::bus()->m_events.window.updateRules.listen([&](PHLWINDOW w) { onUpdateWindowRules(w); });

    auto&      c      = g_pGlobalState->config;
    const auto color  = [](const char* key, const char* desc, uint64_t def) { return makeShared<Config::Values::CColorValue>(key, desc, def); };
    const auto number = [](const char* key, const char* desc, int64_t def) { return makeShared<Config::Values::CIntValue>(key, desc, def); };
    const auto flag   = [](const char* key, const char* desc, bool def) { return makeShared<Config::Values::CBoolValue>(key, desc, def); };
    const auto text   = [](const char* key, const char* desc, const char* def) { return makeShared<Config::Values::CStringValue>(key, desc, def); };

    c.barColor               = color("plugin:custardbars:bar_color", "The bar's color", 0xff2b2b2b);
    c.textColor              = color("plugin:custardbars:col.text", "The title's color", 0xffffffff);
    c.inactiveButtonColor    = color("plugin:custardbars:inactive_button_color", "Button faces on an unfocused window; 0 for their own color", 0x00000000);
    c.separatorColor         = color("plugin:custardbars:col.separator", "The line between the bar and the window", 0xff000000);
    c.buttonBorderColor      = color("plugin:custardbars:col.button_border", "The buttons' border", 0xff000000);
    c.buttonShadowColor      = color("plugin:custardbars:col.button_shadow", "The buttons' shadow: hard, or the dark side of soft", 0xff000000);
    c.buttonShadowLightColor = color("plugin:custardbars:col.button_shadow_light", "The lit side of a soft shadow", 0x30ffffff);
    c.buttonHoverColor       = color("plugin:custardbars:col.button_hover", "Laid over a button under the pointer; 0 for none", 0x00000000);
    c.buttonPressedColor     = color("plugin:custardbars:col.button_pressed", "Laid over a button held down; 0 for none", 0x00000000);
    c.windowShadowColor      = color("plugin:custardbars:col.window_shadow", "The hard shadow under a window with a bar", 0xff000000);

    c.barHeight          = number("plugin:custardbars:bar_height", "The bar's height", 30);
    c.barTextSize        = number("plugin:custardbars:bar_text_size", "The title's size", 11);
    c.barPadding         = number("plugin:custardbars:bar_padding", "Room at the bar's ends", 10);
    c.barButtonPadding   = number("plugin:custardbars:bar_button_padding", "Room between buttons", 6);
    c.separatorSize      = number("plugin:custardbars:separator_size", "The line between the bar and the window; 0 for none", 0);
    c.buttonRadius       = number("plugin:custardbars:button_radius", "The buttons' corner radius; -1 for round buttons", -1);
    c.buttonBorderSize   = number("plugin:custardbars:button_border_size", "The buttons' border", 0);
    c.buttonShadowOffset = number("plugin:custardbars:button_shadow_offset", "How far the buttons' shadow falls", 2);
    c.buttonShadowRange  = number("plugin:custardbars:button_shadow_range", "How soft a soft shadow is", 4);
    c.buttonHoverLift    = number("plugin:custardbars:button_hover_lift", "How far a button under the pointer rises off a hard shadow; 0 for none", 0);
    c.windowShadowOffset = number("plugin:custardbars:window_shadow_offset", "A hard shadow under a window with a bar, this far down and right; 0 for none", 0);

    c.barTextWeight = makeShared<Config::Values::CFontWeightValue>("plugin:custardbars:bar_text_weight", "The title's weight (\"bold\" or 100-1000)", 400);

    c.barBlur                 = flag("plugin:custardbars:bar_blur", "Blur behind a see-through bar", false);
    c.barTitleEnabled         = flag("plugin:custardbars:bar_title_enabled", "Show the window's title", true);
    c.barPartOfWindow         = flag("plugin:custardbars:bar_part_of_window", "The bar is part of the window (shadows and borders go round both)", true);
    c.barPrecedenceOverBorder = flag("plugin:custardbars:bar_precedence_over_border", "The border goes round the bar too", true);
    c.enabled                 = flag("plugin:custardbars:enabled", "Draw bars", true);
    c.iconOnHover             = flag("plugin:custardbars:icon_on_hover", "Icons show only while the pointer is over a button", false);
    c.buttonsOnHover          = flag("plugin:custardbars:buttons_on_hover", "Buttons show only while the pointer is over the bar", false);
    c.floatingOnly            = flag("plugin:custardbars:floating_only", "Bars on floating windows only", true);
    c.dimWithWindow           = flag("plugin:custardbars:dim_with_window", "Dim the bar with its window (decoration:dim_inactive)", true);

    c.barTextFont         = text("plugin:custardbars:bar_text_font", "The title's font", "Sans");
    c.barTextAlign        = text("plugin:custardbars:bar_text_align", "The title's place: left or center", "center");
    c.barButtonsAlignment = text("plugin:custardbars:bar_buttons_alignment", "The buttons' end of the bar: right or left", "right");
    c.onDoubleClick       = text("plugin:custardbars:on_double_click", "The command a double click on the bar runs", "");
    c.buttonShadow        = text("plugin:custardbars:button_shadow", "The buttons' shadow: none, hard or soft", "none");

    for (const auto& v : std::initializer_list<SP<Config::Values::IValue>>{
             c.barColor,           c.textColor,         c.inactiveButtonColor, c.separatorColor,    c.buttonBorderColor,       c.buttonShadowColor,
             c.buttonShadowLightColor, c.buttonHoverColor, c.buttonPressedColor, c.windowShadowColor, c.barHeight,               c.barTextSize,
             c.barPadding,         c.barButtonPadding,  c.separatorSize,       c.buttonRadius,      c.buttonBorderSize,        c.buttonShadowOffset,
             c.buttonShadowRange,  c.buttonHoverLift,   c.windowShadowOffset,  c.barTextWeight,     c.barBlur,                 c.barTitleEnabled,
             c.barPartOfWindow,    c.barPrecedenceOverBorder, c.enabled,       c.iconOnHover,       c.buttonsOnHover,          c.floatingOnly,
             c.dimWithWindow,      c.barTextFont,       c.barTextAlign,        c.barButtonsAlignment, c.onDoubleClick,         c.buttonShadow}) {
        HyprlandAPI::addConfigValueV2(PHANDLE, v);
    }

    HyprlandAPI::addLuaFunction(PHANDLE, "custardbars", "add_button", ::newLuaButton);
    HyprlandAPI::addLuaFunction(PHANDLE, "custardbars", "set_title", ::setLuaTitle);

    static auto P4 = Event::bus()->m_events.config.preReload.listen([&] { onPreConfigReload(); });
    static auto P5 = Event::bus()->m_events.config.reloaded.listen([&] { onConfigReloaded(); });

    // add deco to existing windows
    for (auto& w : Desktop::windowState()->windows()) {
        if (w->isHidden() || !validMapped(w))
            continue;

        onNewWindow(w);
    }

    HyprlandAPI::reloadConfig();

    return {"CustardBars", "Title bars drawn to match hyprcustard's styles.", "ManofJELLO", "0.1"};
}

APICALL EXPORT void PLUGIN_EXIT() {
    for (auto& m : State::monitorState()->monitors())
        m->m_scheduledRecalc = true;

    g_pHyprRenderer->context().m_pass.removeAllOfType("CCustardBarPassElement");
    g_pHyprRenderer->context().m_pass.removeAllOfType("CCustardShadowPassElement");
    g_pHyprRenderer->context().m_pass.removeAllOfType("CCustardCornersPassElement");

    Desktop::Rule::windowEffects()->unregisterEffect(g_pGlobalState->barColorRuleIdx);
    Desktop::Rule::windowEffects()->unregisterEffect(g_pGlobalState->titleColorRuleIdx);
    Desktop::Rule::windowEffects()->unregisterEffect(g_pGlobalState->nobarRuleIdx);
}
