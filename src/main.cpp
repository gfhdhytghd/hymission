#include <memory>
#include <stdexcept>
#include <sstream>
#include <string>

#include <hyprland/src/Compositor.hpp>
#include <hyprland/src/config/ConfigManager.hpp>
#include <hyprland/src/config/values/types/ColorValue.hpp>
#include <hyprland/src/config/values/types/FloatValue.hpp>
#include <hyprland/src/config/values/types/IntValue.hpp>
#include <hyprland/src/config/values/types/StringValue.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/plugins/PluginAPI.hpp>
#include <hyprland/src/render/Renderer.hpp>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

#include "state_json.hpp"
#include "overview_controller.hpp"
#include "stage_controller.hpp"
#include "tiles_controller.hpp"
#include "workspace_key.hpp"
#include "dispatcher_names.hpp"

inline HANDLE g_pluginHandle = nullptr;
inline std::unique_ptr<hymission::OverviewController> g_overviewController;
inline std::unique_ptr<hymission::StageController> g_stageController;
inline std::unique_ptr<hymission::TilesController> g_tilesController;
inline SP<IPC::Socket1::SCommand> g_tilesStateCommand;
inline SP<IPC::Socket1::SCommand> g_stageStateCommand;
inline SP<IPC::Socket1::SCommand> g_stageRegionCommand;
inline SP<IPC::Socket1::SCommand> g_overviewStateCommand;
inline SP<IPC::Socket1::SCommand> g_rawWindowRenderCommand;
inline SP<IPC::Socket1::SCommand> g_captureInputCommand;
inline hymission::OwnerBinding<WP<Config::IConfigManager>> g_configManager;
inline CHyprSignalListener g_configPreReload;

wl_event_loop* hymission::hyprlandEventLoop() {
    return Core::compositor() ? Core::compositor()->m_wlEventLoop : nullptr;
}

namespace {
bool addConfigValue(SP<Config::Values::IValue> value) {
    const std::string name = value->name();

    if (HyprlandAPI::addConfigValueV2(g_pluginHandle, value))
        return true;

    HyprlandAPI::addNotification(
        g_pluginHandle,
        "[hymission] failed to register config value " + name,
        CHyprColor(1.0, 0.2, 0.2, 1.0),
        5000);
    return false;
}

bool addIntConfig(const char* name, Config::INTEGER fallback) {
    return addConfigValue(makeShared<Config::Values::CIntValue>(name, "", fallback));
}

bool addFloatConfig(const char* name, Config::FLOAT fallback) {
    return addConfigValue(makeShared<Config::Values::CFloatValue>(name, "", fallback));
}

bool addColorConfig(const char* name, Config::INTEGER fallback) {
    return addConfigValue(makeShared<Config::Values::CColorValue>(name, "", fallback));
}

bool addStringConfig(const char* name, Config::STRING fallback) {
    return addConfigValue(makeShared<Config::Values::CStringValue>(name, "", fallback));
}

SDispatchResult dispatchTile(const std::string& action, const std::string& args) {
    return g_tilesController ? g_tilesController->dispatch(action, args) : SDispatchResult{.success=false,.error="tiles controller unavailable"};
}
SDispatchResult dispatch_tile_add(const std::string& args) { return dispatchTile("tile_add", args); }
SDispatchResult dispatch_tile_resize(const std::string& args) { return dispatchTile("tile_resize", args); }
SDispatchResult dispatch_tile_remove(const std::string& args) { return dispatchTile("tile_remove", args); }
SDispatchResult dispatch_tile_focus(const std::string& args) { return dispatchTile("tile_focus", args); }
SDispatchResult dispatch_tile_move_window(const std::string& args) { return dispatchTile("tile_move_window", args); }
SDispatchResult dispatchToggle(const std::string& args) {
    return g_overviewController ? g_overviewController->toggle(args) : SDispatchResult{.success = false, .error = "overview controller unavailable"};
}

SDispatchResult dispatchStageVisibility(bool visible) {
    return g_stageController && g_stageController->setVisibility(visible) ? SDispatchResult{} :
        SDispatchResult{.success = false, .error = "Stage is unavailable during overview or a workspace gesture"};
}
SDispatchResult dispatchStageOpen(const std::string&) { return dispatchStageVisibility(true); }
SDispatchResult dispatchStageClose(const std::string&) { return dispatchStageVisibility(false); }

SDispatchResult dispatchStageToggle(const std::string&) {
    return g_stageController && g_stageController->toggleVisibility() ? SDispatchResult{} :
        SDispatchResult{.success = false, .error = "Stage is unavailable during overview or a workspace gesture"};
}

SDispatchResult dispatchOpen(const std::string& args) {
    return g_overviewController ? g_overviewController->open(args) : SDispatchResult{.success = false, .error = "overview controller unavailable"};
}

SDispatchResult dispatchClose(const std::string&) {
    return g_overviewController ? g_overviewController->close() : SDispatchResult{.success = false, .error = "overview controller unavailable"};
}

SDispatchResult dispatchFullscreen(const std::string& args) {
    return g_overviewController ? g_overviewController->fullscreen(args) : SDispatchResult{.success = false, .error = "overview controller unavailable"};
}

SDispatchResult dispatchDebugCurrentLayout(const std::string&) {
    return g_overviewController ? g_overviewController->debugCurrentLayout() : SDispatchResult{.success = false, .error = "overview controller unavailable"};
}

IPC::Socket1::SResponse hyprctlOverviewState(const IPC::Socket1::SRequest&) {
    if (g_overviewController)
        return g_overviewController->overviewStateJson();

    return "{\"version\":1,\"active\":false,\"windows\":[]}\n";
}

IPC::Socket1::SResponse hyprctlRawWindowRender(const IPC::Socket1::SRequest& request) {
    const auto& args = request.command;
    if (g_overviewController)
        return g_overviewController->handleRawWindowRenderCommand(args);

    return "error: overview controller unavailable\n";
}

IPC::Socket1::SResponse hyprctlCaptureInput(const IPC::Socket1::SRequest& request) {
    const auto& args = request.command;
    if (g_overviewController)
        return g_overviewController->handleCaptureInputCommand(args);

    return "error: overview controller unavailable\n";
}

int luaDispatchResult(lua_State* L, const SDispatchResult& result) {
    if (result.success)
        return 0;

    lua_pushstring(L, result.error.empty() ? "hymission function failed" : result.error.c_str());
    return lua_error(L);
}

std::string luaOptionalString(lua_State* L, int index) {
    if (lua_gettop(L) < index || lua_isnil(L, index))
        return {};

    return luaL_checkstring(L, index);
}

std::string luaTableStringField(lua_State* L, const char* field, const std::string& fallback = {}) {
    lua_getfield(L, 1, field);
    std::string result = fallback;
    if (!lua_isnil(L, -1))
        result = luaL_checkstring(L, -1);
    lua_pop(L, 1);
    return result;
}

std::string luaRequiredTableStringField(lua_State* L, const char* field) {
    lua_getfield(L, 1, field);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        luaL_error(L, "hl.plugin.hymission.gesture: missing field \"%s\"", field);
        return {};
    }

    std::string result = luaL_checkstring(L, -1);
    lua_pop(L, 1);
    return result;
}

int luaRequiredTableIntegerField(lua_State* L, const char* field) {
    lua_getfield(L, 1, field);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        luaL_error(L, "hl.plugin.hymission.gesture: missing field \"%s\"", field);
        return 0;
    }

    const int result = static_cast<int>(luaL_checkinteger(L, -1));
    lua_pop(L, 1);
    return result;
}

bool luaTableBoolField(lua_State* L, const char* field, bool fallback = false) {
    lua_getfield(L, 1, field);
    const bool result = lua_isnil(L, -1) ? fallback : lua_toboolean(L, -1);
    lua_pop(L, 1);
    return result;
}

bool luaTableHasField(lua_State* L, const char* field) {
    lua_getfield(L, 1, field);
    const bool result = !lua_isnil(L, -1);
    lua_pop(L, 1);
    return result;
}

using hymission::normalizeHymissionDispatcher;

int luaToggle(lua_State* L) {
    return luaDispatchResult(L, dispatchToggle(luaOptionalString(L, 1)));
}

int luaOpen(lua_State* L) {
    return luaDispatchResult(L, dispatchOpen(luaOptionalString(L, 1)));
}

int luaClose(lua_State* L) {
    return luaDispatchResult(L, dispatchClose(""));
}

int luaFullscreen(lua_State* L) {
    std::string mode = "fullscreen";
    std::string action = "toggle";

    if (lua_gettop(L) >= 1 && !lua_isnil(L, 1)) {
        if (!lua_istable(L, 1))
            return luaL_error(L, "hl.plugin.hymission.fullscreen: expected a table or nil");

        mode = luaTableStringField(L, "mode", mode);
        action = luaTableStringField(L, "action", action);
    }

    const auto args = hymission::legacyFullscreenDispatcherArguments(mode, action);
    if (!args)
        return luaL_error(L, "hl.plugin.hymission.fullscreen: invalid mode or action");

    return luaDispatchResult(L, dispatchFullscreen(*args));
}

int luaDebugCurrentLayout(lua_State* L) {
    return luaDispatchResult(L, dispatchDebugCurrentLayout(""));
}

int luaStageOpen(lua_State* L) { return luaDispatchResult(L, dispatchStageOpen("")); }
int luaStageClose(lua_State* L) { return luaDispatchResult(L, dispatchStageClose("")); }
int luaStageRegion(lua_State* L) {
    const std::string monitor = luaL_checkstring(L, 1);
    const auto r = g_stageController ? g_stageController->holdRegion(monitor) : std::nullopt;
    if (!r) { lua_pushnil(L); return 1; }
    lua_createtable(L, 0, 6);
    lua_pushnumber(L, r->x); lua_setfield(L, -2, "x");
    lua_pushnumber(L, r->y); lua_setfield(L, -2, "y");
    lua_pushnumber(L, r->width); lua_setfield(L, -2, "width");
    lua_pushnumber(L, r->height); lua_setfield(L, -2, "height");
    lua_pushlstring(L, monitor.data(), monitor.size()); lua_setfield(L, -2, "monitor");
    lua_pushboolean(L, true); lua_setfield(L, -2, "visible");
    return 1;
}

int luaStageToggle(lua_State* L) {
    return luaDispatchResult(L, dispatchStageToggle(""));
}

void pushJson(lua_State* L, const nlohmann::json& j) {
    if (j.is_null()) lua_pushnil(L);
    else if (j.is_boolean()) lua_pushboolean(L, j.get<bool>());
    else if (j.is_number()) lua_pushnumber(L, j.get<double>());
    else if (j.is_string()) { const auto& v=j.get_ref<const std::string&>(); lua_pushlstring(L,v.data(),v.size()); }
    else {
        lua_createtable(L,j.is_array()?j.size():0,j.is_object()?j.size():0);
        if (j.is_array()) { int i=1; for (const auto& v:j) { pushJson(L,v); lua_rawseti(L,-2,i++); } }
        else for (const auto& [k,v]:j.items()) { pushJson(L,v); lua_setfield(L,-2,k.c_str()); }
    }
}
int luaTilesState(lua_State* L) {
    pushJson(L, nlohmann::json::parse(g_tilesController ? g_tilesController->stateJson() : "{}"));
    return 1;
}
int luaTile(lua_State* L, const char* action) {
    std::string args;
    if (lua_gettop(L) && !lua_isnil(L,1)) {
        if (lua_isstring(L,1)) args=luaL_checkstring(L,1);
        else {
            luaL_checktype(L,1,LUA_TTABLE);
            lua_pushnil(L);
            while (lua_next(L,1)) {
                if (lua_type(L,-2)!=LUA_TSTRING || (!lua_isstring(L,-1) && !lua_isnumber(L,-1))) return luaL_error(L,"tile fields must be strings or numbers");
                const char* key=lua_tostring(L,-2);
                const char* val=lua_tostring(L,-1);
                if (std::string(val).find_first_of(" \t\r\n")!=std::string::npos) return luaL_error(L,"tile field contains whitespace");
                args+=std::string(key)+"="+val+" "; lua_pop(L,1);
            }
        }
    }
    return luaDispatchResult(L,dispatchTile(action,args));
}
int lua_tile_add(lua_State* L) { return luaTile(L,"tile_add"); }
int lua_tile_resize(lua_State* L) { return luaTile(L,"tile_resize"); }
int lua_tile_remove(lua_State* L) { return luaTile(L,"tile_remove"); }
int lua_tile_focus(lua_State* L) { return luaTile(L,"tile_focus"); }
int lua_tile_move_window(lua_State* L) { return luaTile(L,"tile_move_window"); }
int luaDispatch(lua_State* L) {
    const std::string dispatcher = normalizeHymissionDispatcher(luaL_checkstring(L, 1));
    const std::string args       = luaOptionalString(L, 2);

    if (dispatcher.starts_with("hymission:tile_"))
        return luaDispatchResult(L, dispatchTile(dispatcher.substr(10), args));
    if (dispatcher == "hymission:stage_open")
        return luaDispatchResult(L, dispatchStageOpen(args));
    if (dispatcher == "hymission:stage_close")
        return luaDispatchResult(L, dispatchStageClose(args));
    if (dispatcher == "hymission:stage_toggle")
        return luaDispatchResult(L, dispatchStageToggle(args));
    if (dispatcher == "hymission:toggle")
        return luaDispatchResult(L, dispatchToggle(args));
    if (dispatcher == "hymission:open")
        return luaDispatchResult(L, dispatchOpen(args));
    if (dispatcher == "hymission:close")
        return luaDispatchResult(L, dispatchClose(args));
    if (dispatcher == "hymission:debug_current_layout")
        return luaDispatchResult(L, dispatchDebugCurrentLayout(args));

    lua_pushstring(L, ("unknown hymission dispatcher: " + dispatcher).c_str());
    return lua_error(L);
}

std::string luaGestureValueFromTable(lua_State* L) {
    const int         fingers = luaRequiredTableIntegerField(L, "fingers");
    const std::string direction = luaRequiredTableStringField(L, "direction");

    std::string action = luaTableStringField(L, "dispatcher");
    if (action.empty())
        action = luaRequiredTableStringField(L, "action");

    std::ostringstream value;
    value << fingers << ", " << direction;

    const std::string mods = luaTableStringField(L, "mods", luaTableStringField(L, "mod"));
    if (!mods.empty())
        value << ", mod:" << mods;

    if (luaTableHasField(L, "scale")) {
        lua_getfield(L, 1, "scale");
        value << ", scale:" << luaL_checknumber(L, -1);
        lua_pop(L, 1);
    }

    if (action == "workspace") {
        value << ", workspace";
        return value.str();
    }

    const std::string dispatcher = normalizeHymissionDispatcher(action);
    std::string       args       = luaTableStringField(L, "args");
    if (args.empty())
        args = luaTableStringField(L, "scope");
    if (args.empty())
        args = luaTableStringField(L, "mode");
    if (args.empty() && (luaTableBoolField(L, "recommand") || luaTableBoolField(L, "recommend")))
        args = "recommand";
    if (args.empty() && dispatcher == "hymission:scroll")
        args = "layout";

    value << ", dispatcher, " << dispatcher;
    if (!args.empty())
        value << "," << args;

    return value.str();
}

int luaGesture(lua_State* L) {
    std::string keyword = "gesture";
    std::string value;

    if (lua_istable(L, 1)) {
        if (luaTableBoolField(L, "disable_inhibit") || luaTableBoolField(L, "disableInhibit"))
            keyword = "gesturep";
        value = luaGestureValueFromTable(L);
    } else {
        value = luaL_checkstring(L, 1);
        if (lua_gettop(L) >= 2 && lua_isboolean(L, 2) && lua_toboolean(L, 2))
            keyword = "gesturep";
    }

    if (!g_overviewController) {
        lua_pushstring(L, "overview controller unavailable");
        return lua_error(L);
    }

    const auto error = g_overviewController->handleGestureConfigHook(keyword, value);
    if (error) {
        lua_pushstring(L, error->empty() ? "failed to register hymission gesture" : error->c_str());
        return lua_error(L);
    }

    return 0;
}
} // namespace

static void registerConfigValues() {
#define INT_CONF(name, value) addIntConfig("plugin:hymission:" name, Config::INTEGER{value})
#define FLOAT_CONF(name, value) addFloatConfig("plugin:hymission:" name, Config::FLOAT{value})
#define COLOR_CONF(name, value) addColorConfig("plugin:hymission:" name, Config::INTEGER{value})
#define STRING_CONF(name, value) addStringConfig("plugin:hymission:" name, Config::STRING{value})
    INT_CONF("outer_padding", 32);
    INT_CONF("outer_padding_top", 32);
    INT_CONF("outer_padding_right", 32);
    INT_CONF("outer_padding_bottom", 32);
    INT_CONF("outer_padding_left", 32);
    INT_CONF("row_spacing", 32);
    INT_CONF("column_spacing", 32);
    INT_CONF("min_window_length", 120);
    INT_CONF("min_preview_short_edge", 32);
    FLOAT_CONF("small_window_boost", 1.35F);
    FLOAT_CONF("max_preview_scale", 0.95F);
    FLOAT_CONF("workspace_overview_max_preview_scale", 0.95F);
    FLOAT_CONF("min_slot_scale", 0.10F);
    FLOAT_CONF("natural_scale_flex", 0.22F); // Deprecated no-op; accept existing configurations.
    FLOAT_CONF("layout_scale_weight", 1.0F);
    FLOAT_CONF("layout_space_weight", 0.10F);
    // Deprecated compatibility sink. It remains registered to avoid a config
    // parse error, but the controller ignores it and shows a migration notice.
    INT_CONF("expand_selected_window", 0);
    STRING_CONF("hover_relayout_animation", "");
    FLOAT_CONF("hover_relayout_duration", 140.0F);
    STRING_CONF("hover_relayout_curve", "ease_out_cubic");
    FLOAT_CONF("selected_expand_scale", 1.18F);
    FLOAT_CONF("hover_expand_scale", 1.18F);
    INT_CONF("overview_focus_follows_mouse", 1);
    INT_CONF("multi_workspace_sort_recent_first", 1);
    INT_CONF("niri_mode", 0);
    FLOAT_CONF("niri_scroll_pixels_per_delta", 1.0F);
    FLOAT_CONF("niri_workspace_scale", 1.0F);
    INT_CONF("niri_scrolling_preview_gap", 24);
    INT_CONF("gesture_invert_vertical", 0);
    INT_CONF("one_workspace_per_row", 0);
    INT_CONF("only_active_workspace", 0);
    INT_CONF("only_active_monitor", 0);
    INT_CONF("show_special", 0);
    INT_CONF("toggle_switch_mode", 0);
    INT_CONF("switch_toggle_auto_next", 1);
    INT_CONF("workspace_change_keeps_overview", 1);
    INT_CONF("workspace_strip_thickness", 160);
    INT_CONF("stage_enabled", 0);
    INT_CONF("stage_card_min_width", 120);
    INT_CONF("stage_card_max_width", 0);
    FLOAT_CONF("stage_window_rounding", -1.0);
    INT_CONF("stage_window_decorations", 0);
    INT_CONF("tiles_enabled", 0);
    INT_CONF("tile_min_width", 240);
    INT_CONF("tile_divider_hit_width", 8);
    INT_CONF("stage_scrolling_desktop_edge_width", 32);
    INT_CONF("stage_scrolling_preview_edge_width", 16);
    INT_CONF("stage_padding", -1);
    INT_CONF("stage_card_gap", -1);
    INT_CONF("stage_desktop_gap", -1);
    INT_CONF("stage_transition_ms", 300);
    INT_CONF("stage_smartisan_mode", 0);
    INT_CONF("stage_show_empty", 0);
    INT_CONF("stage_show_active", 0);
    INT_CONF("stage_empty_slots", 0);
    INT_CONF("stage_backdrop", 0);
    INT_CONF("stage_active_glow", 0);
    INT_CONF("stage_even_spacing", 0);
    INT_CONF("stage_drop_follow", 0);
    INT_CONF("stage_drag_reorder", 1);
    INT_CONF("stage_click_hover_recenter_guard", 1);
    INT_CONF("stage_maximize_cover_strip", 0);
    INT_CONF("stage_refresh_ms", 16);
    INT_CONF("workspace_strip_gap", 24);
    INT_CONF("workspace_strip_refresh_ms", 500);
    INT_CONF("workspace_strip_force_show", 0);
    INT_CONF("hide_bar_when_strip", 1);
    INT_CONF("hide_hyprbars_during_overview", 0);
    INT_CONF("hide_hyprglass_during_overview", 1);
    INT_CONF("hide_bar_animation", 1);
    INT_CONF("hide_bar_animation_blur", 1);
    FLOAT_CONF("hide_bar_animation_move_multiplier", 0.8F);
    FLOAT_CONF("hide_bar_animation_scale_divisor", 1.1F);
    FLOAT_CONF("hide_bar_animation_alpha_end", 0.0F);
    INT_CONF("bar_single_mission_control", 0);
    INT_CONF("show_focus_indicator", 0);
    INT_CONF("vim_keys", 0);
    INT_CONF("pick_labels_enabled", 0);
    INT_CONF("pick_labels_show", 1);
    STRING_CONF("pick_labels_mode", "sequential");
    STRING_CONF("grouped_windows_policy", "expanded");
    INT_CONF("grouped_windows_collapsed_labels", 1);
    INT_CONF("grouped_windows_collapsed_scroll", 1);
    INT_CONF("pick_labels_direct_activate", 0);
    INT_CONF("window_decoration_enabled", 1);
    INT_CONF("close_button_enabled", 0);
    INT_CONF("close_button_size", 18);
    INT_CONF("close_button_inset", 0);
    FLOAT_CONF("focus_hover_thickness", 2.0F);
    FLOAT_CONF("focus_selected_thickness", 3.0F);
    INT_CONF("backdrop_blur", 0);
    COLOR_CONF("backdrop_color", 0x26000000LL);
    COLOR_CONF("workspace_strip_background_color", 0x3d081224LL);
    COLOR_CONF("workspace_strip_inactive_color", 0x2e0d1726LL);
    COLOR_CONF("workspace_strip_active_color", 0x3d1a2e52LL);
    COLOR_CONF("workspace_strip_empty_color", 0x2e0f1a29LL);
    COLOR_CONF("workspace_strip_new_color", 0x421c293bLL);
    COLOR_CONF("workspace_strip_hover_tint_color", 0x0fffffffLL);
    COLOR_CONF("workspace_strip_active_tint_color", 0x1a5794f2LL);
    COLOR_CONF("workspace_strip_inactive_tint_color", 0x00000000LL);
    COLOR_CONF("workspace_strip_plus_color", 0xe0f7fbffLL);
    COLOR_CONF("focus_hover_color", 0x8cf2f7ffLL);
    COLOR_CONF("focus_selected_color", 0xf23dc7ffLL);
    COLOR_CONF("focus_title_color", 0xffffffffLL);
    COLOR_CONF("close_button_color", 0xeb29292eLL);
    COLOR_CONF("close_button_hover_color", 0xf2f24d47LL);
    COLOR_CONF("close_button_glyph_color", 0xfaffffffLL);
    INT_CONF("debug_logs", 0);
    INT_CONF("gesture_close_restores_focus", 1);
    INT_CONF("debug_surface_logs", 0);
    STRING_CONF("layout_engine", "natural");
    STRING_CONF("layout_engine_forceall", "");
    STRING_CONF("layout_engine_all", "");
    STRING_CONF("layout_engine_onlycurrentworkspace", "");
    STRING_CONF("workspace_strip_anchor", "left");
    STRING_CONF("workspace_strip_empty_mode", "existing");
    STRING_CONF("switch_release_key", "Super_L");
#undef STRING_CONF
#undef COLOR_CONF
#undef FLOAT_CONF
#undef INT_CONF
}

static void registerLuaFunctions() {
    if (Config::mgr() && Config::mgr()->type() == Config::CONFIG_LUA) {
        const auto registerLuaFunction = [&](const char* name, PLUGIN_LUA_FN fn) {
            if (!HyprlandAPI::addLuaFunction(g_pluginHandle, "hymission", name, fn)) {
                HyprlandAPI::addNotification(
                    g_pluginHandle,
                    std::string("[hymission] failed to register lua function hl.plugin.hymission.") + name,
                    CHyprColor(1.0, 0.2, 0.2, 1.0),
                    5000);
            }
        };

        registerLuaFunction("tile_add", lua_tile_add);
        registerLuaFunction("tile_resize", lua_tile_resize);
        registerLuaFunction("tile_remove", lua_tile_remove);
        registerLuaFunction("tile_focus", lua_tile_focus);
        registerLuaFunction("tile_move_window", lua_tile_move_window);
        registerLuaFunction("tiles_state", luaTilesState);
        registerLuaFunction("stage_toggle", luaStageToggle);
        registerLuaFunction("stage_open", luaStageOpen);
        registerLuaFunction("stage_close", luaStageClose);
        registerLuaFunction("stage_region", luaStageRegion);
        registerLuaFunction("toggle", luaToggle);
        registerLuaFunction("open", luaOpen);
        registerLuaFunction("close", luaClose);
        registerLuaFunction("fullscreen", luaFullscreen);
        registerLuaFunction("debug_current_layout", luaDebugCurrentLayout);
        registerLuaFunction("dispatch", luaDispatch);
        registerLuaFunction("gesture", luaGesture);
    }
}

APICALL EXPORT std::string PLUGIN_API_VERSION() {
    return HYPRLAND_API_VERSION;
}

APICALL EXPORT PLUGIN_DESCRIPTION_INFO PLUGIN_INIT(HANDLE handle) {
    g_pluginHandle = handle;

    // PLUGIN_API_VERSION only names the generic plugin API. Hooks and inline
    // headers depend on the exact compositor commit and its library versions;
    // same-named tags of different trees (e.g. the fork and upstream v0.57.0)
    // differ in layout. Refuse to load, before any hook, unless the headers
    // this build used match the running compositor.
    const std::string serverHash = __hyprland_api_get_hash();
    const std::string clientHash = __hyprland_api_get_client_hash();
    if (serverHash != clientHash) {
        HyprlandAPI::addNotification(handle, "[hymission] built against different Hyprland headers; not loading. Rebuild the plugin for this compositor.",
                                     CHyprColor(1.0, 0.2, 0.2, 1.0), 10000);
        throw std::runtime_error("hymission: Hyprland header hash " + clientHash + " does not match running " + serverHash);
    }

    registerConfigValues();

    g_overviewController = std::make_unique<hymission::OverviewController>(g_pluginHandle);
    const bool overviewReady=g_overviewController->initialize();
    if (!overviewReady) {
        HyprlandAPI::addNotification(g_pluginHandle, "[hymission] failed to initialize overview controller", CHyprColor(1.0, 0.2, 0.2, 1.0), 5000);
    }

    g_stageController = std::make_unique<hymission::StageController>(g_pluginHandle, [] {
        return g_overviewController && g_overviewController->suspendsStage();
    }, [](const PHLMONITOR& monitor) {
        return g_overviewController ? g_overviewController->stageOverviewPhase(monitor) : hymission::stage::OverviewPhase::Inactive;
    }, [](const PHLWINDOW& window, const PHLMONITOR& monitor) {
        return g_overviewController ? g_overviewController->stageTransitionFrame(window, monitor) : std::nullopt;
    }, [](const PHLMONITOR& monitor) {
        return g_overviewController ? g_overviewController->stageSidebarProgress(monitor) : std::nullopt;
    }, [] {
        return g_overviewController && g_overviewController->captureInputSuppressed();
    });
    g_stageController->initialize();
    g_tilesController = std::make_unique<hymission::TilesController>(g_pluginHandle, [] { return g_overviewController && g_overviewController->suspendsStage(); }, [] {
        if (g_overviewController) g_overviewController->handleTilesChange();
        if (g_stageController) g_stageController->handleTilesChange();
    }, [] { return g_overviewController && g_overviewController->workspaceScoped(); });
    if (!overviewReady) g_tilesController->fail("overview required hooks are unavailable");
    g_tilesController->initialize();
    g_tilesStateCommand = HyprlandAPI::registerHyprCtlCommand(g_pluginHandle, IPC::Socket1::SCommand{
        .name="hymission-tiles-state", .match=IPC::Socket1::COMMAND_MATCH_EXACT,
        .handler=[](const IPC::Socket1::SRequest&) -> IPC::Socket1::SResponse { return g_tilesController ? g_tilesController->stateJson() : "{}"; },
    });
    g_stageStateCommand = HyprlandAPI::registerHyprCtlCommand(g_pluginHandle, IPC::Socket1::SCommand{
        .name = "hymission-stage-state",
        .match = IPC::Socket1::COMMAND_MATCH_EXACT,
        .handler = [](const IPC::Socket1::SRequest&) -> IPC::Socket1::SResponse { return g_stageController ? g_stageController->stateJson() : "{\"enabled\":false}\n"; },
    });

    g_stageRegionCommand = HyprlandAPI::registerHyprCtlCommand(g_pluginHandle, IPC::Socket1::SCommand{
        .name = "hymission-stage-region", .match = IPC::Socket1::COMMAND_MATCH_PREFIX,
        .handler = [](const IPC::Socket1::SRequest& request) -> IPC::Socket1::SResponse {
            const auto& args = request.command;
            const auto split = args.find(' ');
            const auto r = split != std::string::npos && g_stageController ?
                g_stageController->holdRegion(args.substr(split + 1)) : std::nullopt;
            return r ? hymission::dumpStateJson(nlohmann::json{{"x", r->x}, {"y", r->y}, {"width", r->width}, {"height", r->height},
                                      {"monitor", args.substr(split + 1)}, {"visible", true}}) : "null";
        },
    });

    // Lua configs call the plugin-owned functions registered below directly.
    // Hyprland builds without the legacy config parser keep addDispatcherV2 for
    // ABI compatibility but make it fail, so registering these compatibility
    // dispatchers in Lua mode only produces false startup errors.
    if (Config::mgr() && Config::mgr()->type() != Config::CONFIG_LUA) {
        const auto registerDispatcher = [&](const char* name, auto handler) {
            if (!HyprlandAPI::addDispatcherV2(g_pluginHandle, name, handler)) {
                HyprlandAPI::addNotification(g_pluginHandle, std::string("[hymission] failed to register dispatcher ") + name, CHyprColor(1.0, 0.2, 0.2, 1.0), 5000);
            }
        };

        registerDispatcher("hymission:tile_add", dispatch_tile_add);
        registerDispatcher("hymission:tile_resize", dispatch_tile_resize);
        registerDispatcher("hymission:tile_remove", dispatch_tile_remove);
        registerDispatcher("hymission:tile_focus", dispatch_tile_focus);
        registerDispatcher("hymission:tile_move_window", dispatch_tile_move_window);
        registerDispatcher("hymission:stage_toggle", dispatchStageToggle);
        registerDispatcher("hymission:stage_open", dispatchStageOpen);
        registerDispatcher("hymission:stage_close", dispatchStageClose);
        registerDispatcher("hymission:toggle", dispatchToggle);
        registerDispatcher("hymission:open", dispatchOpen);
        registerDispatcher("hymission:close", dispatchClose);
        registerDispatcher("hymission:debug_current_layout", dispatchDebugCurrentLayout);
    }

    g_overviewStateCommand = HyprlandAPI::registerHyprCtlCommand(g_pluginHandle, IPC::Socket1::SCommand{
        .name = "hymission-overview-state",
        .match = IPC::Socket1::COMMAND_MATCH_EXACT,
        .handler = hyprctlOverviewState,
    });
    if (!g_overviewStateCommand)
        HyprlandAPI::addNotification(g_pluginHandle, "[hymission] failed to register hyprctl command hymission-overview-state",
                                     CHyprColor(1.0, 0.2, 0.2, 1.0), 5000);

    g_rawWindowRenderCommand = HyprlandAPI::registerHyprCtlCommand(g_pluginHandle, IPC::Socket1::SCommand{
        .name = "hymission-raw-window-render",
        .match = IPC::Socket1::COMMAND_MATCH_PREFIX,
        .handler = hyprctlRawWindowRender,
    });
    if (!g_rawWindowRenderCommand)
        HyprlandAPI::addNotification(g_pluginHandle, "[hymission] failed to register hyprctl command hymission-raw-window-render",
                                     CHyprColor(1.0, 0.2, 0.2, 1.0), 5000);

    g_captureInputCommand = HyprlandAPI::registerHyprCtlCommand(g_pluginHandle, IPC::Socket1::SCommand{
        .name = "hymission-capture-input",
        .match = IPC::Socket1::COMMAND_MATCH_PREFIX,
        .handler = hyprctlCaptureInput,
    });
    if (!g_captureInputCommand)
        HyprlandAPI::addNotification(g_pluginHandle, "[hymission] failed to register hyprctl command hymission-capture-input",
                                     CHyprColor(1.0, 0.2, 0.2, 1.0), 5000);

    registerLuaFunctions();
    // A full-reset reload replaces the config manager together with its Lua
    // state, so the values and hl.plugin.hymission.* registered with the old
    // manager are gone. Register them again before the new manager parses the
    // config; an ordinary reload keeps the manager and needs nothing.
    g_configManager.rebind(Config::mgr());
    g_configPreReload = Event::bus()->m_events.config.preReload.listen([] {
        if (g_configManager.rebind(Config::mgr())) {
            registerConfigValues();
            registerLuaFunctions();
        }
    });

    if (!HyprlandAPI::reloadConfig()) {
        HyprlandAPI::addNotification(g_pluginHandle, "[hymission] reloadConfig failed", CHyprColor(1.0, 0.2, 0.2, 1.0), 5000);
    }

    return {
        .name = "hymission",
        .description = "Mission Control style overview prototype",
        .author = "wilf",
        .version = "0.13.0",
    };
}

APICALL EXPORT void PLUGIN_EXIT() {
    g_configPreReload.reset();
    // The pass survives endRender until the next beginRender. Its smart-pointer
    // deleters can live in this DSO even for native pass element types. Destroy
    // them before dlclose, while both the code and controller callbacks exist.
    if (Render::renderer())
        Render::renderer()->context().m_pass.clear();
    if (g_stageRegionCommand) {
        HyprlandAPI::unregisterHyprCtlCommand(g_pluginHandle, g_stageRegionCommand);
        g_stageRegionCommand.reset();
    }
    if (g_stageStateCommand) {
        HyprlandAPI::unregisterHyprCtlCommand(g_pluginHandle, g_stageStateCommand);
        g_stageStateCommand.reset();
    }
    if (g_tilesStateCommand) { HyprlandAPI::unregisterHyprCtlCommand(g_pluginHandle,g_tilesStateCommand); g_tilesStateCommand.reset(); }
    g_tilesController.reset();
    g_stageController.reset();
    if (g_overviewStateCommand) {
        HyprlandAPI::unregisterHyprCtlCommand(g_pluginHandle, g_overviewStateCommand);
        g_overviewStateCommand.reset();
    }
    if (g_rawWindowRenderCommand) {
        HyprlandAPI::unregisterHyprCtlCommand(g_pluginHandle, g_rawWindowRenderCommand);
        g_rawWindowRenderCommand.reset();
    }
    if (g_captureInputCommand) {
        HyprlandAPI::unregisterHyprCtlCommand(g_pluginHandle, g_captureInputCommand);
        g_captureInputCommand.reset();
    }
    g_overviewController.reset();
    if (Render::renderer())
        Render::renderer()->context().m_pass.clear();
    // Last, after every controller: no queued readiness callback (plugin code)
    // may stay queued past dlclose.
    hymission::finishWorkspaceReadiness();
}
