#include "Globals.hpp"

// Hyprland (v0.57) links liblua.so.5.5 and /usr/include/lua.h is 5.5; symbols
// resolve from the host process at dlopen, so we don't link -llua ourselves.
#include <lua.hpp>
#include <hyprland/src/managers/eventLoop/EventLoopManager.hpp>

// --- DEFINE EXTERN VARIABLES ---
HANDLE                                                PHANDLE = nullptr;
std::vector<CHyprSignalListener>                      g_Listeners;
std::unordered_map<Desktop::View::CWindow*, std::string>        g_mWindowManualShaders;
std::unordered_map<Desktop::View::CWindow*, std::string>        g_mWindowBorderShaders;
std::unordered_map<Desktop::View::CWindow*, WindowShaderState>  g_mWindowRuleShaders;
std::map<std::string, std::string>                    g_mLayerNamespaceShaderMap;
std::map<std::string, std::string>                    g_mWindowClassShaderMap;
std::map<std::string, std::string>                    g_mWindowClassBorderShaderMap;
std::string                                           g_sActiveBorderShader;
std::string                                           g_sActiveWindowShader;
int                                                   g_iBorderSizeOverride = 0;
int                                                   g_iUserBorderSize     = 0;
float                                                 g_themePalette[16] = {0.07f, 0.12f, 0.19f, 1.0f, 0.45f, 0.95f, 1.0f, 1.0f,
                                                                            0.25f, 0.70f, 0.95f, 1.0f, 0.60f, 0.92f, 1.0f, 1.0f};
bool                                                  g_themePaletteLoaded = false;

// Where the theme palette lives: $XDG_CONFIG_HOME (or ~/.config) +
// /hypr/shaders/umbriel/palette.txt. Resolved once; empty if neither is set.
const std::string& themePalettePath() {
    static const std::string path = [] {
        if (const char* xdg = getenv("XDG_CONFIG_HOME"); xdg && *xdg)
            return std::string(xdg) + "/hypr/shaders/umbriel/palette.txt";
        if (const char* home = getenv("HOME"); home && *home)
            return std::string(home) + "/.config/hypr/shaders/umbriel/palette.txt";
        return std::string();
    }();
    return path;
}

// (Re)reads the palette file into g_themePalette. 4 lines of "r g b a" floats
// in 0..1; '#' comments and blank lines skipped. Returns true when a valid
// file was loaded; a malformed file drops back to the built-in fallback.
bool loadThemePaletteFile() {
    if (themePalettePath().empty()) return false;
    std::ifstream f(themePalettePath());
    if (!f.is_open()) return false;
    float pal[16];
    for (int i = 0; i < 4; ++i) {
        std::string line;
        bool got = false;
        while (std::getline(f, line)) {
            const size_t p = line.find_first_not_of(" \t\r");
            if (p == std::string::npos || line[p] == '#') continue; // blank or comment
            std::istringstream ss(line.substr(p));
            bool lineOk = true;
            for (int c = 0; c < 4; ++c)
                if (!(ss >> pal[i * 4 + c])) { lineOk = false; break; }
            if (!lineOk) { g_themePaletteLoaded = false; return false; } // malformed: fallback
            got = true;
            break;
        }
        if (!got) { g_themePaletteLoaded = false; return false; }
    }
    for (int i = 0; i < 16; ++i) g_themePalette[i] = pal[i];
    g_themePaletteLoaded = true;
    return true;
}
std::map<std::string, CompiledShader>                 g_mCompiledCShaders;
std::map<std::string, time_t>                         g_mFailedShaderMtimes;
std::map<std::string, time_t>                         g_mDurationWarnedMtimes;
std::map<std::string, AnimSpec>                       g_mLayerOpenAnims;
std::map<std::string, AnimSpec>                       g_mLayerCloseAnims;
std::unordered_map<Desktop::View::CWindow*, std::chrono::steady_clock::time_point> g_mWindowOpenTimes;
std::unordered_map<Desktop::View::CLayerSurface*, std::chrono::steady_clock::time_point> g_mLayerOpenTimes;
std::unordered_map<Desktop::IFadeout*, FadeoutAnim>   g_mFadeoutAnims;
std::unordered_map<Desktop::View::CWindow*, MotionRecord> g_mWindowMotion;
std::unordered_map<Desktop::View::CWindow*, OneShotAnim>  g_mWindowOneShots;
std::unordered_map<Desktop::View::CWindow*, RetimedMove> g_mRetimedMoves;
PreCloseSnapshot                                      g_preCloseSnapshot;
PendingLayerRetime                                    g_pendingLayerRetime;
CFunctionHook*                                        g_pGLDrawTexHook          = nullptr;
CFunctionHook*                                        g_pUseShaderHook          = nullptr;
CFunctionHook*                                        g_pBorderDrawHook         = nullptr;
CFunctionHook*                                        g_pFadeoutCreateHook      = nullptr;
CFunctionHook*                                        g_pFadeoutDoneHook        = nullptr;
CFunctionHook*                                        g_pLayerFadeoutCreateHook = nullptr;
CFunctionHook*                                        g_pLayerFadeoutDoneHook   = nullptr;
CFunctionHook*                                        g_pFadeoutRenderBoxHook      = nullptr;
CFunctionHook*                                        g_pLayerFadeoutRenderBoxHook = nullptr;
CFunctionHook*                                        g_pArrangeLayersHook         = nullptr;

// Tracks the most recently activated window so togglewindowshader doesn't have
// to linear-scan Desktop::windowState()->windows() asking isWindowActive on each.
static PHLWINDOWREF g_lastActiveWindow;

// --- SHADER ACTIONS ---
// Each function below is the canonical body of one shader action, called by
// the Lua C wrappers further down.
namespace shadeActions {
    // A layer has no window to damage, and a namespace (or the catch-all) can
    // match surfaces on any output, so every monitor is dirtied — the same call
    // reloadShaders makes, for the same reason. Without it an idle desktop keeps
    // drawing the old shader until something else on that monitor moves.
    static void damageAllMonitors() {
        for (auto& m : State::monitorState()->monitors()) if (m) g_pHyprRenderer->damageMonitor(m);
    }

    static void setLayerShader(const std::string& ns, const std::string& path) {
        if (path == "clear" || path == "none") g_mLayerNamespaceShaderMap.erase(ns);
        else                                   g_mLayerNamespaceShaderMap[ns] = path;
        damageAllMonitors();
    }

    // Layer open/close animations. Same "clear"/"none" convention as the layer
    // shader setters above; the path may carry an `@<sec>` duration override.
    // No damage: these are read when a layer next opens or closes, so nothing
    // already on screen changes.
    static void setLayerOpenAnim(const std::string& ns, const std::string& arg) {
        if (arg == "clear" || arg == "none") g_mLayerOpenAnims.erase(ns);
        else                                 g_mLayerOpenAnims[ns] = parseAnimSpec(arg);
    }

    static void setLayerCloseAnim(const std::string& ns, const std::string& arg) {
        if (arg == "clear" || arg == "none") g_mLayerCloseAnims.erase(ns);
        else                                 g_mLayerCloseAnims[ns] = parseAnimSpec(arg);
    }

    static void toggleLayerShader(const std::string& ns, const std::string& path) {
        if (g_mLayerNamespaceShaderMap.find(ns) != g_mLayerNamespaceShaderMap.end())
            g_mLayerNamespaceShaderMap.erase(ns);
        else
            g_mLayerNamespaceShaderMap[ns] = path;
        damageAllMonitors();
    }

    static void toggleWindowShader(const std::string& path) {
        if (path.empty()) return;

        PHLWINDOW pWindow = g_lastActiveWindow.lock();
        if (!pWindow) return;

        Desktop::View::CWindow* rawWin = pWindow.get();
        if (path == "clear" || path == "none" || g_mWindowManualShaders.find(rawWin) != g_mWindowManualShaders.end())
            g_mWindowManualShaders.erase(rawWin);
        else
            g_mWindowManualShaders[rawWin] = path;
        g_pHyprRenderer->damageWindow(pWindow);
    }

    // --- BORDER SHADER ACTIONS ---
    // Same conventions as the window-shader actions: "clear"/"none" removes,
    // every change damages the windows it affects. bordershader targets the
    // most recently active window (toggle semantics); classbordershader keys by
    // class like classshader.
    //
    // Ring width: a border shader declares what it needs (`// @border <px>`)
    // because the ring is Hyprland's own general:border_size, a global config
    // value with no per-shader equivalent. syncBorderGeom below keeps it at the
    // widest live declaration (never below the user's own width) and hands the
    // user's value back after the last.

    // Writes a runtime config table through the same path the user's own
    // `hyprctl dispatch 'hl.config({...})'` takes — but as a lua FUNCTION, so
    // the dispatch shorthand treats it as a callable action instead of erroring
    // on hl.config's nil return ("expected a dispatcher" toast).
    static void setRuntimeConfig(const std::string& luaTable) {
        HyprlandAPI::invokeHyprctlCommand("dispatch", "function() hl.config(" + luaTable + ") end");
    }

    static int currentConfigInt(const std::string& name) {
        static std::unordered_map<std::string, CConfigValue<Config::INTEGER>> s_values;
        auto it = s_values.try_emplace(name, name).first;
        return sc<int>(*it->second);
    }

    static void writeBorderSize(int px) {
        setRuntimeConfig(std::format("{{ general = {{ border_size = {} }} }}", px));
    }

    // Widest ring any live border assignment declares with `// @border <px>`.
    static int neededBorderWidth() {
        int need = 0;
        if (!g_sActiveBorderShader.empty()) need = std::max(need, declaredBorderWidth(g_sActiveBorderShader));
        for (auto& [_, p] : g_mWindowBorderShaders) need = std::max(need, declaredBorderWidth(p));
        for (auto& [_, p] : g_mWindowClassBorderShaderMap) need = std::max(need, declaredBorderWidth(p));
        return need;
    }

    // The one place general:border_size is written. While any border
    // assignment declares a ring it is the widest of them; once none does, the
    // user's own value goes back. The user's value is read when the override
    // starts, so a second shader never saves the plugin's own number as
    // "the user's". Gaps are never touched: the ring paints over the spacing.
    // Windows without a border shader keep drawing their native ring at the
    // user's width meanwhile (drawNativeBorder in Hooks.cpp).
    static void syncBorderGeom(bool force = false) {
        int need = neededBorderWidth();
        if (need <= 0) {
            if (g_iBorderSizeOverride > 0) {
                // Clear the override before writing, so nothing the write
                // might trigger can mistake the user's value for a reset.
                g_iBorderSizeOverride = 0;
                writeBorderSize(g_iUserBorderSize);
            }
            return;
        }
        if (g_iBorderSizeOverride <= 0)
            g_iUserBorderSize = currentConfigInt("general:border_size");
        // @border is what an effect NEEDS: never narrower than the user's own
        // width, so unshaded windows keep the room their borders already take.
        need = std::max(need, g_iUserBorderSize);
        if (force || need != g_iBorderSizeOverride) {
            g_iBorderSizeOverride = need;
            writeBorderSize(need);
        }
    }

    // A config reload re-applies the user's values: take the (possibly
    // edited) border_size it put back as the user's, then re-assert the ring.
    static void reassertBorderGeomAfterReload() {
        if (g_iBorderSizeOverride > 0) {
            const int cur = currentConfigInt("general:border_size");
            if (cur == g_iBorderSizeOverride) {
                syncBorderGeom(); // the reload left it alone
                return;
            }
            g_iUserBorderSize = cur;
        }
        syncBorderGeom(true);
    }

    // PLUGIN_EXIT: hand the user's border_size back regardless of what is
    // still assigned — the maps are about to be cleared anyway.
    static void restoreBorderGeomOnExit() {
        if (g_iBorderSizeOverride <= 0) return;
        g_iBorderSizeOverride = 0;
        writeBorderSize(g_iUserBorderSize);
    }

    // window.destroy can drop the last per-window assignment. The config write
    // relayouts every window, so it waits for the next idle instead of running
    // inside the destroy event.
    static bool     g_bBorderSyncPending = false;
    static uint64_t g_borderSyncSeq      = 0;
    static void scheduleBorderSync() {
        if (g_bBorderSyncPending) return;
        g_bBorderSyncPending = true;
        g_borderSyncSeq      = g_pEventLoopManager->doLater([] {
            g_bBorderSyncPending = false;
            syncBorderGeom();
        });
    }
    static void cancelBorderSync() {
        if (!g_bBorderSyncPending) return;
        g_pEventLoopManager->removeDoLater(g_borderSyncSeq);
        g_bBorderSyncPending = false;
    }

    static void toggleBorderShader(const std::string& path) {
        if (path.empty()) return;

        PHLWINDOW pWindow = g_lastActiveWindow.lock();
        if (!pWindow) return;

        Desktop::View::CWindow* rawWin = pWindow.get();
        if (path == "clear" || path == "none" || g_mWindowBorderShaders.find(rawWin) != g_mWindowBorderShaders.end())
            g_mWindowBorderShaders.erase(rawWin);
        else
            g_mWindowBorderShaders[rawWin] = path;
        releaseBorderRings(rawWin);
        syncBorderGeom();
        g_pHyprRenderer->damageWindow(pWindow);
    }

    static void setClassBorderShader(const std::string& cls, const std::string& path) {
        if (path == "clear" || path == "none") g_mWindowClassBorderShaderMap.erase(cls);
        else                                   g_mWindowClassBorderShaderMap[cls] = path;
        releaseBorderRings(nullptr);
        syncBorderGeom();

        for (auto& w : Desktop::windowState()->windows())
            if (w && (w->metadata().initialAppID() == cls || w->metadata().appID() == cls))
                g_pHyprRenderer->damageWindow(w);
    }

    // Active-focus border shader: one path, applied to whichever window has
    // focus. Every window's ring can change (the effect moves with focus), so
    // set/clear damages all monitors — the cheap, unambiguous version.
    static void setActiveBorderShader(const std::string& path) {
        if (path == "clear" || path == "none") g_sActiveBorderShader.clear();
        else                                   g_sActiveBorderShader = path;
        releaseBorderRings(nullptr);
        syncBorderGeom();
        damageAllMonitors();
    }

    // Active-focus window shader: same convention as setActiveBorderShader —
    // the overlay follows the focused window, pairing with the active border
    // for the Umbriel preset model (ring outside + effect painted over the
    // content). "clear"/"none" turns the mode off; every change damages all
    // monitors because the effect moves with focus.
    static void setActiveWindowShader(const std::string& path) {
        if (path == "clear" || path == "none") g_sActiveWindowShader.clear();
        else                                   g_sActiveWindowShader = path;
        damageAllMonitors();
    }

    static void setClassShader(const std::string& cls, const std::string& path) {
        if (path == "clear" || path == "none") g_mWindowClassShaderMap.erase(cls);
        else                                   g_mWindowClassShaderMap[cls] = path;

        for (auto& w : Desktop::windowState()->windows())
            if (w && (w->metadata().initialAppID() == cls || w->metadata().appID() == cls))
                g_pHyprRenderer->damageWindow(w);
    }

    static void toggleClassShader(const std::string& cls, const std::string& path) {
        if (g_mWindowClassShaderMap.find(cls) != g_mWindowClassShaderMap.end())
            g_mWindowClassShaderMap.erase(cls);
        else
            g_mWindowClassShaderMap[cls] = path;

        for (auto& w : Desktop::windowState()->windows())
            if (w && (w->metadata().initialAppID() == cls || w->metadata().appID() == cls))
                g_pHyprRenderer->damageWindow(w);
    }

    static void reloadShaders() {
        g_mCompiledCShaders.clear();
        g_mFailedShaderMtimes.clear();
        // Same intent as the failure cache: an explicit reload means "report
        // everything again", including animation shaders missing a duration.
        g_mDurationWarnedMtimes.clear();
        // damageMonitor, not scheduleFrame: a scheduled frame with a clean damage
        // ring reaches renderMonitor() and stops there, because the draw itself
        // sits behind `if (!finalDamage.empty())`. Nothing would be redrawn with
        // the newly compiled shaders. This also covers every window, every layer
        // and every fadeout on the monitor in one call.
        //
        // damageMonitor skips mirrors, and that is correct rather than a gap: a
        // mirror is never damaged directly. renderMonitor damages each mirror
        // from its SOURCE's frame damage on the way out, so damaging the sources
        // here — which this loop does — is what carries a reload to them.
        damageAllMonitors();
        HyprlandAPI::addNotification(PHANDLE, "[HyprWindowShade] Shaders Reloaded from Disk!", CHyprColor(0.2f, 1.0f, 0.2f, 1.0f), 3000.0f);
    }
}

// --- LUA C WRAPPERS ---
// Registered via HyprlandAPI::addLuaFunction so users on Lua-based Hyprland
// configs can bind keys like: function() hl.plugin.HyprWindowShade.<name>(...) end
// (Plugin dispatchers aren't surfaced to the Lua config layer, per vaxry, and
// since 0.57 Lua is the only config format — so these are the plugin's whole
// action surface.)
//
// Every argument is read into a plain `const char*` before the action is
// called. luaL_checkstring raises a Lua error by longjmp, and liblua is C: if
// it ran inside the argument list, a std::string already built for another
// argument would be jumped over without its destructor running.
static int luaLayerShader(lua_State* L) {
    const char* a = luaL_checkstring(L, 1);
    const char* b = luaL_checkstring(L, 2);
    shadeActions::setLayerShader(a, b);
    return 0;
}
static int luaToggleLayerShader(lua_State* L) {
    const char* a = luaL_checkstring(L, 1);
    const char* b = luaL_checkstring(L, 2);
    shadeActions::toggleLayerShader(a, b);
    return 0;
}
static int luaToggleWindowShader(lua_State* L) {
    const char* path = luaL_checkstring(L, 1);
    shadeActions::toggleWindowShader(path);
    return 0;
}
static int luaClassShader(lua_State* L) {
    const char* a = luaL_checkstring(L, 1);
    const char* b = luaL_checkstring(L, 2);
    shadeActions::setClassShader(a, b);
    return 0;
}
static int luaToggleBorderShader(lua_State* L) {
    const char* path = luaL_checkstring(L, 1);
    shadeActions::toggleBorderShader(path);
    return 0;
}
static int luaClassBorderShader(lua_State* L) {
    const char* a = luaL_checkstring(L, 1);
    const char* b = luaL_checkstring(L, 2);
    shadeActions::setClassBorderShader(a, b);
    return 0;
}
static int luaActiveBorderShader(lua_State* L) {
    const char* path = luaL_checkstring(L, 1);
    shadeActions::setActiveBorderShader(path);
    return 0;
}
static int luaActiveWindowShader(lua_State* L) {
    const char* path = luaL_checkstring(L, 1);
    shadeActions::setActiveWindowShader(path);
    return 0;
}
static int luaToggleClassShader(lua_State* L) {
    const char* a = luaL_checkstring(L, 1);
    const char* b = luaL_checkstring(L, 2);
    shadeActions::toggleClassShader(a, b);
    return 0;
}
static int luaLayerOpenAnim(lua_State* L) {
    const char* a = luaL_checkstring(L, 1);
    const char* b = luaL_checkstring(L, 2);
    shadeActions::setLayerOpenAnim(a, b);
    return 0;
}
static int luaLayerCloseAnim(lua_State* L) {
    const char* a = luaL_checkstring(L, 1);
    const char* b = luaL_checkstring(L, 2);
    shadeActions::setLayerCloseAnim(a, b);
    return 0;
}
static int luaReloadShaders(lua_State* L) {
    (void)L;
    shadeActions::reloadShaders();
    return 0;
}

APICALL EXPORT std::string PLUGIN_API_VERSION() { return HYPRLAND_API_VERSION; }

APICALL EXPORT PLUGIN_DESCRIPTION_INFO PLUGIN_INIT(HANDLE handle) {
    PHANDLE = handle;

    // --- V0.57 HOOK 1: CGLElementRenderer::draw(CRenderContext, CTexPassElement, CRegion) ---
    // The concrete, exported method that draws every textured surface element.
    // Hyprland's findFunctionsByName matches the MANGLED `nm -D -j` dump but fills
    // SFunctionMatch::demangled by line index into a second, demangled dump — and its
    // `if (!address) continue;` skips the lineNo++. Every match whose dlsym() fails
    // (any `sym@VERSION` import, which dlsym never resolves) therefore shifts the
    // demangled field of all later matches out of alignment. Searching "create" hits
    // timerfd_create@GLIBC_2.8 and libinput_config_accel_create@LIBINPUT_1.23, so
    // demangled lands 2 symbols early and every fadeout lookup silently missed.
    // Match on m.signature — the raw mangled line that matched — which is always right.
    // The digits are Itanium ABI name lengths (13CLayerFadeout, 14CWindowFadeout...).
    auto methodsDraw = HyprlandAPI::findFunctionsByName(PHANDLE, "draw");
    void* drawAddr = nullptr;
    for (auto& m : methodsDraw) {
        if (m.signature.find("18CGLElementRenderer4draw") != std::string::npos &&
            m.signature.find("15CTexPassElement")         != std::string::npos) {
            drawAddr = m.address;
            break;
        }
    }
    if (drawAddr) {
        g_pGLDrawTexHook = HyprlandAPI::createFunctionHook(PHANDLE, drawAddr, (void*)&hkGLDrawTex);
        g_pGLDrawTexHook->hook();
    } else {
        HyprlandAPI::addNotification(PHANDLE, "[HyprWindowShade] FATAL: CGLElementRenderer::draw(CTexPassElement) not found!", CHyprColor(1.0f, 0.0f, 0.0f, 1.0f), 10000.0f);
    }

    // --- V0.57-border HOOK 2b: CGLElementRenderer::draw(CBorderPassElement) ---
    // Optional, like the close hooks: if the symbol is missing, border shaders
    // are unavailable and everything else keeps working.
    for (auto& m : methodsDraw) {
        if (m.signature.find("18CGLElementRenderer4draw") != std::string::npos &&
            m.signature.find("CBorderPassElement")         != std::string::npos) {
            void* borderDrawAddr = m.address;
            if (borderDrawAddr) {
                g_pBorderDrawHook = HyprlandAPI::createFunctionHook(PHANDLE, borderDrawAddr, (void*)&hkBorderDraw);
                g_pBorderDrawHook->hook();
            }
            break;
        }
    }
    if (!g_pBorderDrawHook)
        HyprlandAPI::addNotification(PHANDLE, "[HyprWindowShade] Border pass hook not found — bordershader: disabled.",
                                     CHyprColor(1.0f, 0.7f, 0.2f, 1.0f), 8000.0f);

    // --- V0.56 HOOK 2: useShader ---
    auto methodsUse = HyprlandAPI::findFunctionsByName(PHANDLE, "useShader");
    void* useAddr = nullptr;
    for (auto& m : methodsUse) {
        if (m.signature.find("15CHyprOpenGLImpl9useShader") != std::string::npos) {
            useAddr = m.address;
            break;
        }
    }
    if (useAddr) {
        g_pUseShaderHook = HyprlandAPI::createFunctionHook(PHANDLE, useAddr, (void*)&hkUseShader);
        g_pUseShaderHook->hook();
    } else {
        HyprlandAPI::addNotification(PHANDLE, "[HyprWindowShade] FATAL: useShader not found!", CHyprColor(1.0f, 0.0f, 0.0f, 1.0f), 10000.0f);
    }

    // --- V0.56 HOOK 3+4: close animations (optional) ---
    // Both live on Desktop::CWindowFadeout. If either is missing we simply don't
    // do close animations — everything else keeps working.
    // findFunctionsByName is documented as slow, so both symbol lists are walked
    // once and all four addresses picked out of them.
    auto  methodsCreate         = HyprlandAPI::findFunctionsByName(PHANDLE, "create");
    void* fadeoutCreateAddr     = nullptr;
    void* layerFadeoutCreateAddr = nullptr;
    for (auto& m : methodsCreate) {
        if (!fadeoutCreateAddr && m.signature.find("14CWindowFadeout6create") != std::string::npos)
            fadeoutCreateAddr = m.address;
        else if (!layerFadeoutCreateAddr && m.signature.find("13CLayerFadeout6create") != std::string::npos)
            layerFadeoutCreateAddr = m.address;

        if (fadeoutCreateAddr && layerFadeoutCreateAddr) break;
    }

    auto  methodsDone         = HyprlandAPI::findFunctionsByName(PHANDLE, "done");
    void* fadeoutDoneAddr     = nullptr;
    void* layerFadeoutDoneAddr = nullptr;
    for (auto& m : methodsDone) {
        if (!fadeoutDoneAddr && m.signature.find("14CWindowFadeout4done") != std::string::npos)
            fadeoutDoneAddr = m.address;
        else if (!layerFadeoutDoneAddr && m.signature.find("13CLayerFadeout4done") != std::string::npos)
            layerFadeoutDoneAddr = m.address;

        if (fadeoutDoneAddr && layerFadeoutDoneAddr) break;
    }

    // renderBox holds the snapshot still for the shader's declared duration. Looked
    // up separately because it is optional: without it close animations still run,
    // they just collapse on Hyprland's schedule the way they always did.
    auto  methodsRenderBox         = HyprlandAPI::findFunctionsByName(PHANDLE, "renderBox");
    void* fadeoutRenderBoxAddr     = nullptr;
    void* layerFadeoutRenderBoxAddr = nullptr;
    for (auto& m : methodsRenderBox) {
        if (!fadeoutRenderBoxAddr && m.signature.find("14CWindowFadeout9renderBox") != std::string::npos)
            fadeoutRenderBoxAddr = m.address;
        else if (!layerFadeoutRenderBoxAddr && m.signature.find("13CLayerFadeout9renderBox") != std::string::npos)
            layerFadeoutRenderBoxAddr = m.address;

        if (fadeoutRenderBoxAddr && layerFadeoutRenderBoxAddr) break;
    }

    // Window and layer close animations are installed independently, so one
    // missing symbol doesn't take the other down with it.
    if (fadeoutCreateAddr && fadeoutDoneAddr) {
        g_pFadeoutCreateHook = HyprlandAPI::createFunctionHook(PHANDLE, fadeoutCreateAddr, (void*)&hkFadeoutCreate);
        g_pFadeoutDoneHook   = HyprlandAPI::createFunctionHook(PHANDLE, fadeoutDoneAddr,   (void*)&hkFadeoutDone);
        g_pFadeoutCreateHook->hook();
        g_pFadeoutDoneHook->hook();
        if (fadeoutRenderBoxAddr) {
            g_pFadeoutRenderBoxHook = HyprlandAPI::createFunctionHook(PHANDLE, fadeoutRenderBoxAddr, (void*)&hkFadeoutRenderBox);
            g_pFadeoutRenderBoxHook->hook();
        }
    } else {
        HyprlandAPI::addNotification(PHANDLE, "[HyprWindowShade] CWindowFadeout hooks not found — shader_close: disabled.",
                                     CHyprColor(1.0f, 0.7f, 0.2f, 1.0f), 8000.0f);
    }

    if (layerFadeoutCreateAddr && layerFadeoutDoneAddr) {
        g_pLayerFadeoutCreateHook = HyprlandAPI::createFunctionHook(PHANDLE, layerFadeoutCreateAddr, (void*)&hkLayerFadeoutCreate);
        g_pLayerFadeoutDoneHook   = HyprlandAPI::createFunctionHook(PHANDLE, layerFadeoutDoneAddr,   (void*)&hkLayerFadeoutDone);
        g_pLayerFadeoutCreateHook->hook();
        g_pLayerFadeoutDoneHook->hook();
        if (layerFadeoutRenderBoxAddr) {
            g_pLayerFadeoutRenderBoxHook = HyprlandAPI::createFunctionHook(PHANDLE, layerFadeoutRenderBoxAddr, (void*)&hkLayerFadeoutRenderBox);
            g_pLayerFadeoutRenderBoxHook->hook();
        }
    } else {
        HyprlandAPI::addNotification(PHANDLE, "[HyprWindowShade] CLayerFadeout hooks not found — layercloseanim disabled.",
                                     CHyprColor(1.0f, 0.7f, 0.2f, 1.0f), 8000.0f);
    }

    // --- V0.56 HOOK 5: arrangeLayersForMonitor (optional) ---
    // Lets a closing layer's reflow be retimed inside the same onUnmap call that
    // caused it, rather than a frame later where unrelated motion could be
    // mistaken for it. Purely additive: without it layer closes keep vanilla
    // reflow timing and everything else is unaffected.
    auto  methodsArrange = HyprlandAPI::findFunctionsByName(PHANDLE, "arrangeLayersForMonitor");
    void* arrangeAddr    = nullptr;
    for (auto& m : methodsArrange) {
        if (m.signature.find("13IHyprRenderer23arrangeLayersForMonitor") != std::string::npos) {
            arrangeAddr = m.address;
            break;
        }
    }
    if (arrangeAddr) {
        g_pArrangeLayersHook = HyprlandAPI::createFunctionHook(PHANDLE, arrangeAddr, (void*)&hkArrangeLayersForMonitor);
        g_pArrangeLayersHook->hook();
    } else {
        HyprlandAPI::addNotification(PHANDLE, "[HyprWindowShade] arrangeLayersForMonitor not found — layer closes won't retime the reflow.",
                                     CHyprColor(1.0f, 0.7f, 0.2f, 1.0f), 8000.0f);
    }

    // --- LISTENERS ---
    g_Listeners.push_back(Event::bus()->m_events.window.updateRules.listen([](PHLWINDOW window) {
        try { applyShaderRulesSafe(window); } catch (...) {}
    }));

    // Record only WHEN the window opened. The shader itself is resolved at first
    // draw, because window.open and updateRules have no guaranteed ordering and
    // reading the rule here would silently miss whenever open fires first.
    g_Listeners.push_back(Event::bus()->m_events.window.open.listen([](PHLWINDOW window) {
        if (!window) return;
        g_mWindowOpenTimes[window.get()] = std::chrono::steady_clock::now();
        g_pHyprRenderer->damageWindow(window);
    }));

    // Fires inside CWindow::unmapWindow, before the layout detaches the closing
    // window — the last moment the workspace can be measured as it was. What the
    // reflow does with that is decided later, once the fadeout exists and the
    // close shader is known; see retimeMovesForClose.
    g_Listeners.push_back(Event::bus()->m_events.window.close.listen([](PHLWINDOW window) {
        if (!window) return;
        try { capturePreCloseGoals(window.get(), window.get()); } catch (...) {}
    }));

    // Same for layer surfaces — bars, notifications, rofi/wofi. Layers have no
    // destroy event on the bus, so `closed` doubles as the cleanup point.
    g_Listeners.push_back(Event::bus()->m_events.layer.opened.listen([](PHLLS layer) {
        if (!layer) return;
        g_mLayerOpenTimes[layer.get()] = std::chrono::steady_clock::now();
        // Same reason as reloadShaders: scheduleFrame() alone wakes the output
        // but leaves the damage ring clean, and renderMonitor() draws nothing.
        // A layer open animation on an otherwise idle monitor would never get
        // its first frame. A mirror cannot reach here — it renders through
        // renderMirrored(), which never walks the layer path.
        if (auto mon = layer->m_monitor.lock())
            g_pHyprRenderer->damageMonitor(mon);
    }));

    g_Listeners.push_back(Event::bus()->m_events.layer.closed.listen([](PHLLS layer) {
        if (!layer) return;
        g_mLayerOpenTimes.erase(layer.get());
        // Emitted at the top of CLayerSurface::onUnmap, before the exclusive
        // zone is given up — so this is the last moment the tiled windows can be
        // measured as the layer left them. An exclusive-zone layer closing
        // reflows them exactly the way a tiled window close does; a layer that
        // reserved nothing moves nothing, and the snapshot costs one walk.
        try { capturePreCloseGoals(layer.get()); } catch (...) {}
    }));

    // Seed the cache from the current focus: window.active only fires on a
    // CHANGE of focus, so without this a plugin loaded mid-session (i.e. every
    // build.sh run) leaves g_lastActiveWindow empty and togglewindowshader
    // silently does nothing until the user focuses something else.
    if (Desktop::focusState())
        g_lastActiveWindow = Desktop::focusState()->window();

    g_Listeners.push_back(Event::bus()->m_events.window.active.listen([](auto window, auto reason) {
        // Only the previously- and currently-active windows can change appearance.
        if (auto prev = g_lastActiveWindow.lock(); prev && g_mWindowRuleShaders.find(prev.get()) != g_mWindowRuleShaders.end()) {
            latchOneShot(prev.get(), ONESHOT_UNFOCUS);
            g_pHyprRenderer->damageWindow(prev);
        }
        if (window && g_mWindowRuleShaders.find(window.get()) != g_mWindowRuleShaders.end()) {
            latchOneShot(window.get(), ONESHOT_FOCUS);
            g_pHyprRenderer->damageWindow(window);
        }
        // The active-focus effects move with focus: repaint both ends whether
        // or not the windows have rules. Hyprland's own focus damage covers
        // only the border band, not a window overlay or a padded canvas.
        if (!g_sActiveWindowShader.empty() || !g_sActiveBorderShader.empty()) {
            if (auto prev = g_lastActiveWindow.lock()) {
                g_pHyprRenderer->damageWindow(prev);
                releaseBorderRings(prev.get()); // its padded canvas reaches past damageWindow
            }
            if (window) g_pHyprRenderer->damageWindow(window);
        }
        g_lastActiveWindow = window;
    }));

    g_Listeners.push_back(Event::bus()->m_events.window.urgent.listen([](PHLWINDOW window) {
        if (!window) return;
        latchOneShot(window.get(), ONESHOT_URGENT);
        g_pHyprRenderer->damageWindow(window);
    }));

    // Both listeners read the state AFTER the flip — measured, these events fire
    // once the toggle has already taken effect, so the direction is whatever the
    // window now reports rather than something that has to be tracked.
    g_Listeners.push_back(Event::bus()->m_events.window.fullscreen.listen([](auto window) {
        if (!window) return;
        latchTransformFlavour(window.get(), Fullscreen::controller()->isFullscreen(window)
                                                ? FLAVOUR_FULLSCREEN_ENTER : FLAVOUR_FULLSCREEN_EXIT);
        g_pHyprRenderer->damageWindow(window);
    }));

    g_Listeners.push_back(Event::bus()->m_events.window.floating.listen([](PHLWINDOW window) {
        if (!window) return;
        latchTransformFlavour(window.get(), window->isFloating() ? FLAVOUR_FLOAT : FLAVOUR_TILE);
        g_pHyprRenderer->damageWindow(window);
    }));

    // Sample window motion once per frame, before anything is drawn, so every
    // surface in the frame reads one consistent snapshot. Velocity has to be
    // differentiated CPU-side — a fragment shader has no memory between frames —
    // and doing it here rather than in the draw hook means a window with
    // subsurfaces gets one velocity instead of one per surface.
    g_Listeners.push_back(Event::bus()->m_events.render.stage.listen([](const Event::SRenderStageEvent& ev) {
        if (ev.stage != RENDER_PRE_WINDOWS) return;
        try { updateMotionRecords(); } catch (...) {}
        // Cheap no-op unless a close is currently retiming a reflow.
        try { tickRetimedMoves(); }    catch (...) {}
    }));

    // Drop entries keyed by raw CWindow* when the window is destroyed so they
    // can't accidentally match a future window at the same address.
    // V0.56: window.destroy emits PHLWINDOWREF (the shared ref is already gone
    // by the time it fires), so take the weak ref and read the raw pointer off
    // it — we only ever use it as a map key, never dereference it here.
    g_Listeners.push_back(Event::bus()->m_events.window.destroy.listen([](PHLWINDOWREF window) {
        if (!window) return;
        Desktop::View::CWindow* rawWin = window.get();
        g_mWindowManualShaders.erase(rawWin);
        g_mWindowRuleShaders.erase(rawWin);
        if (g_mWindowBorderShaders.erase(rawWin))
            shadeActions::scheduleBorderSync(); // may have been the widest ring
        releaseBorderRings(rawWin);
        g_mWindowOpenTimes.erase(rawWin);
        g_mWindowMotion.erase(rawWin);
        g_mWindowOneShots.erase(rawWin);
        // Drop, don't restore: the variables that referenced the retimed config
        // died with the window, so there is nothing left to point back at
        // windowsMove.
        g_mRetimedMoves.erase(rawWin);
        if (g_preCloseSnapshot.owner == rawWin) {
            g_preCloseSnapshot.owner = nullptr;
            g_preCloseSnapshot.goals.clear();
        }
        g_preCloseSnapshot.goals.erase(rawWin);
    }));

    // --- LUA FUNCTIONS (hl.plugin.HyprWindowShade.* — for Lua-based configs) ---
    // Removed automatically on plugin unload (per PluginAPI.hpp), but PLUGIN_EXIT
    // calls removeLuaFunction defensively to keep teardown symmetric.
    // --- BORDER RING RE-ASSERT ON CONFIG RELOAD ---
    // A reload re-applies the user's general:border_size, which collapses the
    // ring a border shader declared with `// @border <px>`. While any border
    // assignment is live, the widest declared ring is re-applied right after.
    g_Listeners.push_back(Event::bus()->m_events.config.reloaded.listen([]() {
        shadeActions::reassertBorderGeomAfterReload();
        loadThemePaletteFile(); // a theme switch rewrites the palette file
    }));

    HyprlandAPI::addLuaFunction(PHANDLE, "HyprWindowShade", "layershader",        &luaLayerShader);
    HyprlandAPI::addLuaFunction(PHANDLE, "HyprWindowShade", "togglelayershader",  &luaToggleLayerShader);
    HyprlandAPI::addLuaFunction(PHANDLE, "HyprWindowShade", "togglewindowshader", &luaToggleWindowShader);
    HyprlandAPI::addLuaFunction(PHANDLE, "HyprWindowShade", "classshader",        &luaClassShader);
    HyprlandAPI::addLuaFunction(PHANDLE, "HyprWindowShade", "toggleclassshader",  &luaToggleClassShader);
    HyprlandAPI::addLuaFunction(PHANDLE, "HyprWindowShade", "bordershader",       &luaToggleBorderShader);
    HyprlandAPI::addLuaFunction(PHANDLE, "HyprWindowShade", "classbordershader",  &luaClassBorderShader);
    HyprlandAPI::addLuaFunction(PHANDLE, "HyprWindowShade", "activebordershader", &luaActiveBorderShader);
    HyprlandAPI::addLuaFunction(PHANDLE, "HyprWindowShade", "activewindowshader", &luaActiveWindowShader);
    HyprlandAPI::addLuaFunction(PHANDLE, "HyprWindowShade", "layeropenanim",      &luaLayerOpenAnim);
    HyprlandAPI::addLuaFunction(PHANDLE, "HyprWindowShade", "layercloseanim",     &luaLayerCloseAnim);
    HyprlandAPI::addLuaFunction(PHANDLE, "HyprWindowShade", "reloadshaders",      &luaReloadShaders);

    // Version is deliberately empty: releases are GitHub tags, and hyprpm ships
    // whatever commit `commit_pins` names. A number maintained here would be a
    // second source of truth that silently drifts from both.
    return {"HyprWindowShade", "Native CShader Injection (v0.57)", "ManofJELLO", ""};
}

APICALL EXPORT void PLUGIN_EXIT() {
    g_Listeners.clear();

    // Hand the ring geometry back before anything else: the mode's config
    // writes must not outlive the hooks that re-assert them.
    shadeActions::cancelBorderSync();
    shadeActions::restoreBorderGeomOnExit();

    g_mWindowManualShaders.clear();
    g_mWindowRuleShaders.clear();
    g_mWindowBorderShaders.clear();
    g_mWindowClassBorderShaderMap.clear();
    g_sActiveBorderShader.clear();
    g_sActiveWindowShader.clear();
    g_mLayerNamespaceShaderMap.clear();
    g_mWindowClassShaderMap.clear();
    g_mFailedShaderMtimes.clear();
    g_mDurationWarnedMtimes.clear();
    g_mLayerOpenAnims.clear();
    g_mLayerCloseAnims.clear();
    g_mWindowOpenTimes.clear();
    g_mLayerOpenTimes.clear();
    g_mWindowMotion.clear();
    g_mWindowOneShots.clear();
    // Before the config objects go: an animated variable holds its config by
    // CWeakPointer and cannot animate at all once that dangles, so a survivor
    // left pointing at a freed config would stop animating for the rest of the
    // session rather than merely finish this move on the wrong clock.
    restoreAllRetimedMoves();
    g_preCloseSnapshot.owner = nullptr;
    g_preCloseSnapshot.goals.clear();
    g_pendingLayerRetime = PendingLayerRetime{};
    // Any fadeout we were holding open falls back to Hyprland's own `done` as
    // soon as the hooks come off below.
    g_mFadeoutAnims.clear();

    // Intentionally leak compiled shaders: their CShader destructors call into
    // GL state owned by Hyprland, which may already be torn down at this point.
    // Moving the map into a heap allocation suppresses dtors at plugin unload.
    auto leak = new std::map<std::string, CompiledShader>(std::move(g_mCompiledCShaders));
    (void)leak;

    // Same reasoning for the stacking render targets: CGLFramebuffer's
    // destructor deletes GL objects. Drop the pointer and let the pool leak
    // rather than tearing them down against a context that may be gone.
    g_pStageFBs = nullptr;

    if (g_pGLDrawTexHook)      HyprlandAPI::removeFunctionHook(PHANDLE, g_pGLDrawTexHook);
    if (g_pUseShaderHook)      HyprlandAPI::removeFunctionHook(PHANDLE, g_pUseShaderHook);
    if (g_pFadeoutCreateHook)      HyprlandAPI::removeFunctionHook(PHANDLE, g_pFadeoutCreateHook);
    if (g_pFadeoutDoneHook)        HyprlandAPI::removeFunctionHook(PHANDLE, g_pFadeoutDoneHook);
    if (g_pLayerFadeoutCreateHook) HyprlandAPI::removeFunctionHook(PHANDLE, g_pLayerFadeoutCreateHook);
    if (g_pLayerFadeoutDoneHook)   HyprlandAPI::removeFunctionHook(PHANDLE, g_pLayerFadeoutDoneHook);
    if (g_pFadeoutRenderBoxHook)      HyprlandAPI::removeFunctionHook(PHANDLE, g_pFadeoutRenderBoxHook);
    if (g_pLayerFadeoutRenderBoxHook) HyprlandAPI::removeFunctionHook(PHANDLE, g_pLayerFadeoutRenderBoxHook);
    if (g_pArrangeLayersHook)         HyprlandAPI::removeFunctionHook(PHANDLE, g_pArrangeLayersHook);
    if (g_pBorderDrawHook)            HyprlandAPI::removeFunctionHook(PHANDLE, g_pBorderDrawHook);

    HyprlandAPI::removeLuaFunction(PHANDLE, "HyprWindowShade", "layershader");
    HyprlandAPI::removeLuaFunction(PHANDLE, "HyprWindowShade", "togglelayershader");
    HyprlandAPI::removeLuaFunction(PHANDLE, "HyprWindowShade", "togglewindowshader");
    HyprlandAPI::removeLuaFunction(PHANDLE, "HyprWindowShade", "classshader");
    HyprlandAPI::removeLuaFunction(PHANDLE, "HyprWindowShade", "toggleclassshader");
    HyprlandAPI::removeLuaFunction(PHANDLE, "HyprWindowShade", "bordershader");
    HyprlandAPI::removeLuaFunction(PHANDLE, "HyprWindowShade", "classbordershader");
    HyprlandAPI::removeLuaFunction(PHANDLE, "HyprWindowShade", "activebordershader");
    HyprlandAPI::removeLuaFunction(PHANDLE, "HyprWindowShade", "activewindowshader");
    HyprlandAPI::removeLuaFunction(PHANDLE, "HyprWindowShade", "layeropenanim");
    HyprlandAPI::removeLuaFunction(PHANDLE, "HyprWindowShade", "layercloseanim");
    HyprlandAPI::removeLuaFunction(PHANDLE, "HyprWindowShade", "reloadshaders");
}