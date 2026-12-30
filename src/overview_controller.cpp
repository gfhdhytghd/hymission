#include "native_function_lookup.hpp"
#include "hook_broker.hpp"
#include "hook_abi.hpp"
#include "corner_radii.hpp"
#include "numeric_config.hpp"
#include "overview_expansion.hpp"
#include "search_geometry.hpp"
#include "snapshot_framebuffer.hpp"
#include "stage_controller.hpp"
#include "tiles_controller.hpp"
#include "hook_symbols.hpp"
#include <linux/input-event-codes.h>

#include <algorithm>
#include <any>
#include <cmath>
#include <cctype>
#include <cstdlib>
#include <expected>
#include <dlfcn.h>
#include <fcntl.h>
#include <fstream>
#include <filesystem>
#include <limits>
#include <spawn.h>
#include <signal.h>
#include <linux/input-event-codes.h>
#include <numeric>
#include <optional>
#include <ranges>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "state_json.hpp"

// Overview keeps forced focus until the next input event. refocusForced()
// clears it immediately, and there is no public API for a persistent target.
// visibleOn now owns the native visibility check; recover its owning window.
#define private public
#include <hyprland/src/desktop/view/window/WindowPresentation.hpp>
#include <hyprland/src/input/InputManager.hpp>
#undef private
#include "overview_controller.hpp"

#define private public
#include <hyprland/src/layout/algorithm/tiled/scrolling/ScrollingAlgorithm.hpp>
#include <hyprland/src/input/trackpad/TrackpadGestures.hpp>
#undef private

#include <hyprland/src/Compositor.hpp>
#include <hyprland/src/state/MonitorState.hpp>
#include <hyprland/src/state/workspace/State.hpp>
#include <hyprland/src/desktop/state/GlobalWindowController.hpp>
#include <hyprland/src/desktop/state/FadingOutState.hpp>
#include <hyprland/src/desktop/state/ViewState.hpp>
#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/config/ConfigValue.hpp>
#include <hyprland/src/desktop/state/FocusState.hpp>
#include <hyprland/src/desktop/view/Group.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/view/window/WindowGroupMembership.hpp>
#include <hyprland/src/desktop/view/window/WindowMetadata.hpp>
#include <hyprland/src/desktop/view/window/WindowPresentation.hpp>
#include <hyprland/src/desktop/history/WorkspaceHistoryTracker.hpp>
#include <hyprland/src/devices/IKeyboard.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/config/ConfigManager.hpp>
#include <hyprland/src/config/shared/animation/AnimationTree.hpp>
#include <hyprland/src/config/shared/workspace/WorkspaceRuleManager.hpp>
#include <hyprland/src/debug/log/Logger.hpp>
#include <hyprland/src/output/Damage.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/helpers/MiscFunctions.hpp>
#include <hyprland/src/helpers/math/Math.hpp>
#include <hyprland/src/helpers/time/Time.hpp>
#include <hyprland/src/layout/LayoutManager.hpp>
#include <hyprland/src/animation/AnimationManager.hpp>
#include <hyprland/src/fullscreen/FullscreenController.hpp>
#include <hyprland/src/pointer/PointerManager.hpp>
#include <hyprland/src/pointer/cursor/CursorShapeOverrideController.hpp>
#include <hyprland/src/keybinds/Resolver.hpp>
#include <hyprland/src/actions/Actions.hpp>
#include <hyprland/src/seat/SeatManager.hpp>
#include <hyprland/src/sessionLock/SessionLockManager.hpp>
#include <hyprland/src/ipc/s2/S2.hpp>
#include <hyprland/src/eventLoop/EventLoopManager.hpp>
#include <hyprland/src/eventLoop/EventLoopTimer.hpp>
#include <hyprland/src/input/trackpad/gestures/ITrackpadGesture.hpp>
#include <hyprland/src/input/trackpad/gestures/ScrollMoveGesture.hpp>
#include <hyprland/src/input/trackpad/gestures/WorkspaceSwipeGesture.hpp>
#include <hyprland/src/input/UnifiedWorkspaceSwipeGesture.hpp>
#include <hyprland/src/protocols/core/Compositor.hpp>
#include <hyprland/src/protocols/LayerShell.hpp>
#include <hyprland/src/render/GLRenderer.hpp>
#include <hyprland/src/render/OpenGL.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/render/decorations/CHyprDropShadowDecoration.hpp>
#include <hyprland/src/render/pass/BorderPassElement.hpp>
#include <hyprland/src/render/pass/PassElement.hpp>
#include <hyprland/src/output/MonitorResources.hpp>
#include <hyprutils/math/Region.hpp>

// Check the private capture entry point's type and query its native scanout source.
#define private public
#include <hyprland/src/screenshare/ScreenshareManager.hpp>
#undef private

#include "overview_logic.hpp"
#include "render_context.hpp"
#include "decoration_gradient.hpp"
#include "action_hooks.hpp"
#include "private_debug_log.hpp"
#include "input_guard.hpp"
#include "config_command.hpp"

extern char** environ;

namespace hymission {


bool sessionLocked() {
    return sessionLocked(SessionLock::mgr().get());
}

namespace {
void searchHelperAnchor() {}

std::size_t inputGeneration = 0;

std::string searchHelperPath() {
    Dl_info info{};
    if (dladdr(hooks::target(&searchHelperAnchor), &info) && info.dli_fname) {
        std::filesystem::path sibling = std::filesystem::path(info.dli_fname).parent_path() / "hymission-search-input";
        if (access(sibling.c_str(), X_OK) == 0)
            return sibling.string();
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        const auto installed = std::filesystem::path(home) / ".local/bin/hymission-search-input";
        if (access(installed.c_str(), X_OK) == 0)
            return installed.string();
    }
    for (const char* path : {"/usr/lib/hymission-search-input", "/usr/libexec/hymission-search-input", "/usr/local/libexec/hymission-search-input"}) {
        if (access(path, X_OK) == 0)
            return path;
    }
    return {};
}
} // namespace

class OverviewOverlayPassElement final : public IPassElement {
  public:
    OverviewOverlayPassElement(OverviewController* controller, const PHLMONITOR& monitor) : m_controller(controller), m_monitor(monitor) {
    }

    std::vector<UP<IPassElement>> draw(Render::CRenderContext& ctx) override {
        RenderContextScope contextScope{ctx};
        const auto renderMonitor = renderContext().m_data.pMonitor.lock();
        if (!m_controller || !renderMonitor)
            return {};

        const auto expectedMonitor = m_monitor.lock();
        if (!expectedMonitor || renderMonitor != expectedMonitor)
            return {};

        m_controller->refreshDraggedWindowCompositeTexture();
        m_controller->renderHiddenStripLayerProxies();
        m_controller->renderSelectionChrome();
        m_controller->renderCollapsedGroupLabels();
        m_controller->renderPickLabels();
        m_controller->renderCloseButtons();
        m_controller->renderWorkspaceStrip();
        m_controller->renderDraggedWindowPreview();
        return {};
    }

    bool needsLiveBlur(Render::CRenderContext& ctx) override {
        return false;
    }

    bool needsPrecomputeBlur(Render::CRenderContext& ctx) override {
        return false;
    }

    bool undiscardable(Render::CRenderContext& ctx) override {
        return true;
    }

    std::optional<CBox> boundingBox(Render::CRenderContext& ctx) override {
        const auto monitor = m_monitor.lock();
        if (!monitor)
            return std::nullopt;

        return CBox{{}, monitor->m_size};
    }

    CRegion opaqueRegion(Render::CRenderContext& ctx) override {
        return {};
    }

    const char* passName() override {
        return "OverviewOverlayPassElement";
    }

    ePassElementType type() override {
        return EK_CUSTOM;
    }

  private:
    OverviewController* m_controller = nullptr;
    PHLMONITORREF       m_monitor;
};

class OverviewShadowPassElement final : public IPassElement {
  public:
    OverviewShadowPassElement(CBox box, Math::SCornerRadii round, float roundingPower, int range, CHyprColor color, float alpha,
                              PHLWINDOW cutoutWindow = {}, CBox cutoutSource = {}, CBox cutoutTarget = {}, Math::SCornerRadii cutoutRadius = {}, std::optional<CBox> shadowClip = {}) :
        m_box(box), m_round(round), m_roundingPower(roundingPower), m_range(range), m_color(color), m_alpha(alpha),
        m_cutoutWindow(cutoutWindow), m_cutoutSource(cutoutSource), m_cutoutTarget(cutoutTarget), m_cutoutRadius(cutoutRadius), m_shadowClip(shadowClip) {
    }

    std::vector<UP<IPassElement>> draw(Render::CRenderContext& ctx) override {
        RenderContextScope contextScope{ctx};
        if (!Render::GL::gl() || m_box.width < 1 || m_box.height < 1 || m_range <= 0 || m_alpha <= 0.001F)
            return {};

        auto& state = renderContext().m_data;
        const auto savedClip = state.clipBox;
        Hyprutils::Utils::CScopeGuard restoreClip{[&] { state.clipBox = savedClip; }};
        const auto window = m_cutoutWindow.lock();
        if (window && m_cutoutSource.w > 0 && m_cutoutSource.h > 0 && m_cutoutTarget.w > 0 && m_cutoutTarget.h > 0) {
            // The body keeps its Stage card crop; its outer shadow needs the
            // full output or the first expanding frame acquires straight cuts.
            state.clipBox = m_shadowClip.value_or(CBox{Vector2D{}, state.pMonitor->m_transformedSize});
            const auto savedWindow = state.currentWindow;
            const auto savedModif = state.renderModif;
            Hyprutils::Utils::CScopeGuard restore{[&] { state.currentWindow = savedWindow; state.renderModif = savedModif; }};
            const double scale = std::min(m_cutoutTarget.w / m_cutoutSource.w, m_cutoutTarget.h / m_cutoutSource.h);
            state.currentWindow = window;
            state.renderModif = {};
            state.renderModif.modifs.emplace_back(Render::SRenderModifData::RMOD_TYPE_TRANSLATE, -m_cutoutSource.pos());
            state.renderModif.modifs.emplace_back(Render::SRenderModifData::RMOD_TYPE_SCALE, static_cast<float>(scale));
            state.renderModif.modifs.emplace_back(Render::SRenderModifData::RMOD_TYPE_TRANSLATE, m_cutoutTarget.pos());
            // The shadow box is already in preview coordinates. Undo that
            // mapping for the input, letting native rendering transform BOTH
            // the shadow and its window cutout together exactly once.
            CBox nativeBox = m_box;
            nativeBox.translate(-m_cutoutTarget.pos()).scale(1.0 / scale).translate(m_cutoutSource.pos());
            // Native shadow exclusion scales window rounding with renderModif,
            // while overview surfaces retain their displayed corner radius.
            const auto nativeRadius = m_cutoutRadius / (state.pMonitor->m_scale * scale);
            StageController::withWindowRounding(window, nativeRadius, [&] {
                Render::GL::gl()->renderRoundedShadow(renderContext(), nativeBox, m_round, m_roundingPower, m_range,
                    Config::CGradientValueData{m_color}, m_alpha, window->presentation().renderPresentation());
            });
        } else
            Render::GL::gl()->renderRoundedShadow(renderContext(), m_box, m_round, m_roundingPower, m_range,
                Config::CGradientValueData{m_color}, m_alpha,
                state.currentWindow ? state.currentWindow->presentation().renderPresentation() : Render::SWindowRenderPresentation{});
        return {};
    }

    bool needsLiveBlur(Render::CRenderContext& ctx) override {
        return false;
    }

    bool needsPrecomputeBlur(Render::CRenderContext& ctx) override {
        return false;
    }

    const char* passName() override {
        return "OverviewShadowPassElement";
    }

    ePassElementType type() override {
        return EK_CUSTOM;
    }

  private:
    CBox       m_box;
    Math::SCornerRadii m_round;
    float      m_roundingPower = 2.0F;
    int        m_range = 0;
    CHyprColor m_color;
    float      m_alpha = 1.0F;
    PHLWINDOWREF m_cutoutWindow;
    CBox       m_cutoutSource;
    CBox       m_cutoutTarget;
    Math::SCornerRadii m_cutoutRadius;
    std::optional<CBox> m_shadowClip;
};

namespace {

Math::SCornerRadii roundPreviewRadii(const Math::SCornerRadii& radii, double scale) {
    return mapCornerRadii(radii, [=](float radius) { return std::max(0.0, std::round(radius * scale)); });
}

Math::SCornerRadii clampPreviewRadii(const Math::SCornerRadii& radii, const Vector2D& size) {
    // Preview passes keep their existing whole-pixel radius limit.
    return radii.clamped({2 * std::floor(size.x * 0.5), 2 * std::floor(size.y * 0.5)});
}

Math::SCornerRadii previewSurfaceRadii(const Math::SCornerRadii& radii, double scale, const Vector2D& size) {
    // The native surface data previously truncated to whole pixels before
    // applying the preview scale. Keep that order for each corner.
    const auto pixels = mapCornerRadii(radii, [=](float radius) { return std::max(0.0, std::round(std::trunc(radius) * scale)); });
    return clampPreviewRadii(pixels, size);
}

Math::SCornerRadii outerPreviewRadii(const Math::SCornerRadii& radii, double scale, double outset, double renderScale) {
    const bool rounded = radii.isRounded();
    return mapCornerRadii(radii, [=](float radius) {
        // Keep the legacy outset for an entirely square preview. In a mixed
        // shape, Hyprland keeps each square corner square when expanding it.
        if (rounded && radius <= 0.F)
            return 0.0;
        return std::max(0.0, std::round((radius * scale + outset) * renderScale));
    });
}

constexpr double OPEN_DURATION_MS = 180.0;
constexpr double CLOSE_DURATION_MS = 140.0;
constexpr double RELAYOUT_DURATION_MS = 140.0;
constexpr double WORKSPACE_TRANSITION_DURATION_MS = 180.0;
constexpr double CLOSE_SETTLE_TIMEOUT_MS = 80.0;
constexpr auto   NATIVE_ANIMATION_DISABLE_DURATION = std::chrono::milliseconds(320);
constexpr double CLOSE_SETTLE_EPSILON = 0.75;
constexpr std::size_t CLOSE_SETTLE_STABLE_FRAMES = 2;
constexpr double BACKDROP_ALPHA = 0.42;
constexpr double OUTLINE_THICKNESS = 3.0;
constexpr double HOVER_THICKNESS = 2.0;
constexpr double TITLE_PADDING = 12.0;
constexpr double STRIP_CARD_PADDING = 0.0;
constexpr double STRIP_THUMB_PADDING = 0.0;
constexpr double STRIP_LABEL_HEIGHT = 0.0;
constexpr double STRIP_MIN_THUMB_LENGTH = 12.0;
constexpr double RECOMMAND_STAGE_TRANSFER = 0.18;
constexpr double SELECTED_WINDOW_LAYOUT_EMPHASIS = 1.18;
constexpr double HOVER_SELECTION_RETARGET_DISTANCE = 18.0;
constexpr double DRAG_PREVIEW_SCALE = 0.65;
constexpr double DRAG_PREVIEW_STRIP_WIDTH_RATIO = 0.80;
constexpr auto   DRAG_PREVIEW_SHRINK_DURATION = std::chrono::milliseconds(120);
constexpr auto   DRAG_RETURN_ANIMATION_DURATION = std::chrono::milliseconds(180);
constexpr auto   STRIP_DRAG_DIM_DURATION = std::chrono::milliseconds(110);
constexpr auto   STRIP_DROP_ANIMATION_DURATION = std::chrono::milliseconds(220);
constexpr double STRIP_DRAG_DIM_ALPHA = 0.28;
// Cursor must hover-pause on a candidate window for this long before the
// expand-on-hover relayout kicks in. 48ms was short enough that fast mouse
// motion toward a target would dwell on intermediate windows just long
// enough to trigger a relayout, which then shifted the target out from
// under the cursor. 150ms is still well under human reaction time but
// filters out incidental cross-through.
constexpr auto   HOVER_SELECTION_RETARGET_DWELL = std::chrono::milliseconds(150);
constexpr auto   TOGGLE_SWITCH_RELEASE_POLL_INTERVAL = std::chrono::milliseconds(16);
constexpr auto   RAW_WINDOW_RENDER_TIMEOUT = std::chrono::seconds(10);
constexpr auto   CAPTURE_INPUT_SUPPRESS_TIMEOUT = std::chrono::seconds(10);
constexpr auto   PICK_LABEL_PREFIX_TIMEOUT = std::chrono::milliseconds(1500);
constexpr auto   MISSION_CONTROL_WORKSPACE_NAME = "Mission Control";
constexpr auto   MISSION_CONTROL_HIDDEN_WORKSPACE_PREFIX = "__hymission_hidden__:";
// Official hyprbars, and Omarchy's titlebars plugin, which registers itself as
// "hyprbars" but draws its floating-window bars with its own pass element.
constexpr std::string_view HYPRBARS_PASS_ELEMENT_NAMES[] = {"CBarPassElement", "COmarchyFloatingBarPassElement"};
constexpr auto   HYPRGLASS_PASS_ELEMENT_NAME = "CGlassPassElement";
OverviewController* g_controller = nullptr;

float overviewPreviewAlphaForWindow(const PHLWINDOW& window, bool revealGroupedWindow = false, bool withoutActive = false) {
    if (!window)
        return 0.0F;

    // Fullscreen is compositor occlusion, not user opacity. Expanded group
    // members also need their layout occlusion removed. Keep active opacity
    // separate so focus/rule updates can be applied without re-sampling fade.
    float alpha = 1.0F;
    for (uint8_t value = Desktop::View::WINDOW_ALPHA_FADE; value < Desktop::View::WINDOW_ALPHA_LAST; ++value) {
        const auto type = static_cast<Desktop::View::eWindowAlpha>(value);
        if (type == Desktop::View::WINDOW_ALPHA_FULLSCREEN ||
            (type == Desktop::View::WINDOW_ALPHA_LAYOUT && revealGroupedWindow && window->grouping().group()) ||
            (type == Desktop::View::WINDOW_ALPHA_ACTIVE && withoutActive))
            continue;
        alpha *= window->presentation().alphaValue(type);
    }
    return std::clamp(alpha, 0.0F, 1.0F);
}

enum class GestureDispatcherKind : uint8_t {
    Toggle,
    Open,
};

class ScopedFlag {
  public:
    explicit ScopedFlag(bool& flag, bool value = true) : m_flag(flag), m_previous(flag) {
        m_flag = value;
    }

    ~ScopedFlag() {
        m_flag = m_previous;
    }

  private:
    bool& m_flag;
    bool  m_previous;
};

std::vector<PHLWORKSPACE> workspaceStateWorkspaces() {
    return ::State::Workspace::state() ? ::State::Workspace::state()->workspacesCopy() : std::vector<PHLWORKSPACE>{};
}

bool coveredByFullscreen(const PHLWINDOW& window) {
    const bool pinned = static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED);
    return fullscreenAlphaCovered(pinned, [&] { return window->isBlockedByFullscreen(); });
}

bool isWindowFadingOut(const PHLWINDOW&) {
    // v0.56 moved fadeouts out of CWindow. A fading window is no longer kept
    // in the live view list, so live-window callers can treat it as visible.
    return false;
}

std::optional<TilesController::View> tileDesktopDropTarget(const PHLWINDOW& window, const PHLMONITOR& monitor, const Vector2D& pointer) {
    auto* tiles=TilesController::get();
    if (!window || !tiles || !tiles->enabled(monitor)) return {};
    for (const auto& view:tiles->views(monitor))
        if (view.workspace!=window->m_workspace && view.allocation.containsPoint(pointer)) return view;
    return {};
}

void moveWindowToWorkspaceForThumbnailDrop(const PHLWINDOW& window, const PHLWORKSPACE& workspace, uint64_t targetTile=0) {
    if (!window || !workspace || !window->m_workspace || !workspace->space() || !window->layoutTarget())
        return;

    if (static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED) && (workspace->type() == Workspace::eWorkspaceType::SPECIAL))
        return;

    if (window->m_workspace == workspace)
        return;

    if (auto* tiles=TilesController::get();tiles && tiles->available() && workspace->type()!=Workspace::eWorkspaceType::SPECIAL) {
        const auto mon=workspace->m_monitor.lock();
        std::vector<PHLWINDOW> members;
        if (const auto group=window->grouping().group()) { for (const auto& ref:group->windows()) if (auto member=ref.lock()) members.push_back(member); }
        else members.push_back(window);
        (void)tiles->moveWindows(members,mon,targetTile?targetTile:tiles->preferredTile(workspace,mon),workspace);
        return;
    }

    const bool fullscreen = Fullscreen::controller()->isFullscreen(window);
    const auto fullscreenMode = Fullscreen::controller()->getFullscreenModes(window).internal;
    const bool wasVisible = window->m_workspace->visible();
    const auto targetMonitor = workspace->m_monitor.lock();
    const auto positionOnMonitor = window->position(Desktop::View::IGeometric::GEOMETRIC_GOAL) - (window->m_monitor ? window->m_monitor->m_position : Vector2D{});

    if (fullscreen)
        Fullscreen::controller()->setFullscreenMode(window, FSMODE_NONE);

    window->moveToWorkspace(workspace);
    window->m_monitor = workspace->m_monitor;

    if (window->isFloating() && targetMonitor)
        window->layoutTarget()->setPositionGlobal(CBox{positionOnMonitor + targetMonitor->m_position, window->layoutTarget()->position().size()});

    window->updateToplevel();
    if (window->m_ruleApplicator)
        window->m_ruleApplicator->propertiesChanged(Desktop::Rule::RULE_PROP_ON_WORKSPACE);
    window->presentation().uncacheDecorations();

    if (window->grouping().group())
        window->grouping().group()->updateWorkspace(workspace);

    Layout::mgr()->newTarget(window->layoutTarget(), workspace->space());

    if (fullscreen)
        Fullscreen::controller()->setFullscreenMode(window, fullscreenMode);

    workspace->updateWindows();
    if (window->m_workspace)
        window->m_workspace->updateWindows();
    Desktop::globalWindowController()->updateSuspendedStates();

    if (!wasVisible && window->m_workspace && window->m_workspace->visible()) {
        window->presentation().alpha(Desktop::View::WINDOW_ALPHA_MOVE_FROM_WORKSPACE)->setValueAndWarp(0.F);
        *window->presentation().alpha(Desktop::View::WINDOW_ALPHA_MOVE_FROM_WORKSPACE) = 1.F;
    }
}

long getConfigInt(HANDLE handle, const char* name, long fallback) {
    (void)handle;

    const auto value = Config::mgr()->getConfigValue(name);
    if (!value.dataptr || !value.type)
        return fallback;

    if (*value.type == typeid(bool))
        return **reinterpret_cast<bool* const*>(value.dataptr) ? 1L : 0L;

    if (*value.type == typeid(Config::INTEGER))
        return static_cast<long>(**reinterpret_cast<Config::INTEGER* const*>(value.dataptr));

    return fallback;
}

double getConfigFloat(HANDLE handle, const char* name, double fallback, double minimum, double maximum) {
    (void)handle;

    const auto value = Config::mgr()->getConfigValue(name);
    if (!value.dataptr || !value.type)
        return fallback;

    if (*value.type == typeid(Config::FLOAT))
        return finiteConfig(static_cast<double>(**reinterpret_cast<Config::FLOAT* const*>(value.dataptr)), fallback, minimum, maximum);

    if (*value.type == typeid(Config::INTEGER))
        return finiteConfig(static_cast<double>(**reinterpret_cast<Config::INTEGER* const*>(value.dataptr)), fallback, minimum, maximum);

    return fallback;
}

CHyprColor getConfigColor(HANDLE handle, const char* name, uint64_t fallback) {
    return CHyprColor(static_cast<uint64_t>(getConfigInt(handle, name, static_cast<long>(fallback))));
}

CHyprColor colorWithAlphaMultiplier(const CHyprColor& color, double multiplier) {
    return color.modifyA(static_cast<float>(std::clamp(color.a * multiplier, 0.0, 1.0)));
}

// Shared "create-once, reschedule after" boilerplate for one-shot timers owned
// by a single SP<EventLoop::CEventLoopTimer> member.
void armOrRescheduleTimer(SP<EventLoop::CEventLoopTimer>& timer, std::chrono::milliseconds timeout,
                           std::function<void(SP<EventLoop::CEventLoopTimer> self, void* data)> onFire) {
    if (!EventLoop::mgr())
        return;

    if (!timer) {
        timer = makeShared<EventLoop::CEventLoopTimer>(timeout, std::move(onFire), nullptr);
        EventLoop::mgr()->addTimer(timer);
        return;
    }

    timer->updateTimeout(timeout);
}

void cancelAndClearTimer(SP<EventLoop::CEventLoopTimer>& timer) {
    if (!timer)
        return;

    timer->cancel();
    if (EventLoop::mgr())
        EventLoop::mgr()->removeTimer(timer);
    timer.reset();
}

std::string getConfigString(HANDLE handle, const char* name, std::string fallback) {
    (void)handle;

    const auto value = Config::mgr()->getConfigValue(name);
    if (!value.dataptr || !value.type)
        return fallback;

    if (*value.type == typeid(Config::STRING))
        return **reinterpret_cast<Config::STRING* const*>(value.dataptr);

    return fallback;
}

ConfigCommandAdapter configCommands;

std::string setConfigKeyword(const std::string& name, const std::string& value) {
    return configCommands.set(name, value, [](const std::string& command, const std::string& args) {
        return HyprlandAPI::invokeHyprctlCommand(command, args);
    });
}

std::optional<uint32_t> parseSwitchReleaseKeycode(const std::string& value) {
    if (value.empty())
        return std::nullopt;

    const auto parseCode = [](const std::string& digits) -> std::optional<uint32_t> {
        if (digits.empty() || !std::ranges::all_of(digits, [](unsigned char ch) { return std::isdigit(ch) != 0; }))
            return std::nullopt;

        try {
            return static_cast<uint32_t>(std::stoul(digits));
        } catch (...) {
            return std::nullopt;
        }
    };

    if (value.starts_with("code:"))
        return parseCode(value.substr(5));

    const auto parsed = parseCode(value);
    if (parsed && *parsed > 9)
        return parsed;

    return std::nullopt;
}

std::string asciiLowerCopy(std::string value) {
    std::ranges::transform(value, value.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return value;
}

LayoutEngine parseLayoutEngine(std::string value) {
    return parseOverviewLayoutEngine(value);
}

std::optional<uint32_t> switchReleaseModifierMask(const std::string& value) {
    const auto lowered = asciiLowerCopy(value);
    if (lowered == "shift" || lowered == "shift_l" || lowered == "shift_r")
        return static_cast<uint32_t>(Input::HL_MODIFIER_SHIFT);
    if (lowered == "ctrl" || lowered == "control" || lowered == "control_l" || lowered == "control_r" || lowered == "ctrl_l" || lowered == "ctrl_r")
        return static_cast<uint32_t>(Input::HL_MODIFIER_CTRL);
    if (lowered == "alt" || lowered == "alt_l" || lowered == "alt_r")
        return static_cast<uint32_t>(Input::HL_MODIFIER_ALT);
    if (lowered == "super" || lowered == "super_l" || lowered == "super_r" || lowered == "meta" || lowered == "meta_l" || lowered == "meta_r")
        return static_cast<uint32_t>(Input::HL_MODIFIER_META);

    return std::nullopt;
}

xkb_keysym_t keysymFromConfiguredSwitchReleaseKey(const std::string& value) {
    if (value.empty())
        return XKB_KEY_NoSymbol;

    return xkb_keysym_from_name(value.c_str(), XKB_KEYSYM_CASE_INSENSITIVE);
}

std::optional<char> spatialPickLabelForPhysicalKeycode(uint32_t keycode) {
    switch (keycode) {
        case KEY_GRAVE: return '`';
        case KEY_1: return '1';
        case KEY_2: return '2';
        case KEY_3: return '3';
        case KEY_4: return '4';
        case KEY_5: return '5';
        case KEY_6: return '6';
        case KEY_7: return '7';
        case KEY_8: return '8';
        case KEY_9: return '9';
        case KEY_0: return '0';
        case KEY_MINUS: return '-';
        case KEY_EQUAL: return '=';
        case KEY_Q: return 'Q';
        case KEY_W: return 'W';
        case KEY_E: return 'E';
        case KEY_R: return 'R';
        case KEY_T: return 'T';
        case KEY_Y: return 'Y';
        case KEY_U: return 'U';
        case KEY_I: return 'I';
        case KEY_O: return 'O';
        case KEY_P: return 'P';
        case KEY_LEFTBRACE: return '[';
        case KEY_RIGHTBRACE: return ']';
        case KEY_BACKSLASH: return '\\';
        case KEY_A: return 'A';
        case KEY_S: return 'S';
        case KEY_D: return 'D';
        case KEY_F: return 'F';
        case KEY_G: return 'G';
        case KEY_H: return 'H';
        case KEY_J: return 'J';
        case KEY_K: return 'K';
        case KEY_L: return 'L';
        case KEY_SEMICOLON: return ';';
        case KEY_APOSTROPHE: return '\'';
        case KEY_Z: return 'Z';
        case KEY_X: return 'X';
        case KEY_C: return 'C';
        case KEY_V: return 'V';
        case KEY_B: return 'B';
        case KEY_N: return 'N';
        case KEY_M: return 'M';
        case KEY_COMMA: return ',';
        case KEY_DOT: return '.';
        case KEY_SLASH: return '/';
        default: return std::nullopt;
    }
}

std::optional<uint32_t> spatialPickPhysicalKeycodeForLabel(char label) {
    switch (label) {
        case '`': return KEY_GRAVE;
        case '1': return KEY_1;
        case '2': return KEY_2;
        case '3': return KEY_3;
        case '4': return KEY_4;
        case '5': return KEY_5;
        case '6': return KEY_6;
        case '7': return KEY_7;
        case '8': return KEY_8;
        case '9': return KEY_9;
        case '0': return KEY_0;
        case '-': return KEY_MINUS;
        case '=': return KEY_EQUAL;
        case 'Q': return KEY_Q;
        case 'W': return KEY_W;
        case 'E': return KEY_E;
        case 'R': return KEY_R;
        case 'T': return KEY_T;
        case 'Y': return KEY_Y;
        case 'U': return KEY_U;
        case 'I': return KEY_I;
        case 'O': return KEY_O;
        case 'P': return KEY_P;
        case '[': return KEY_LEFTBRACE;
        case ']': return KEY_RIGHTBRACE;
        case '\\': return KEY_BACKSLASH;
        case 'A': return KEY_A;
        case 'S': return KEY_S;
        case 'D': return KEY_D;
        case 'F': return KEY_F;
        case 'G': return KEY_G;
        case 'H': return KEY_H;
        case 'J': return KEY_J;
        case 'K': return KEY_K;
        case 'L': return KEY_L;
        case ';': return KEY_SEMICOLON;
        case '\'': return KEY_APOSTROPHE;
        case 'Z': return KEY_Z;
        case 'X': return KEY_X;
        case 'C': return KEY_C;
        case 'V': return KEY_V;
        case 'B': return KEY_B;
        case 'N': return KEY_N;
        case 'M': return KEY_M;
        case ',': return KEY_COMMA;
        case '.': return KEY_DOT;
        case '/': return KEY_SLASH;
        default: return std::nullopt;
    }
}

std::string spatialPickDisplayLabel(const SP<IKeyboard>& keyboard, char physicalLabel) {
    const auto fallback = std::string(1, physicalLabel);
    if (!keyboard || !keyboard->m_xkbState)
        return fallback;

    const auto physicalKeycode = spatialPickPhysicalKeycodeForLabel(physicalLabel);
    const auto layout = keyboard->getActiveLayoutIndex();
    auto* const keymap = xkb_state_get_keymap(keyboard->m_xkbState);
    if (!physicalKeycode || !layout || !keymap)
        return fallback;

    const xkb_keysym_t* symbols = nullptr;
    const auto symbolCount = xkb_keymap_key_get_syms_by_level(keymap, *physicalKeycode + 8, *layout, 0, &symbols);
    if (symbolCount <= 0 || !symbols)
        return fallback;

    char utf8[64] = {};
    if (xkb_keysym_to_utf8(xkb_keysym_to_upper(symbols[0]), utf8, sizeof(utf8)) <= 0 || utf8[0] == '\0')
        return fallback;

    return utf8;
}

bool keyboardHasPressedKeysym(const SP<IKeyboard>& keyboard, xkb_keysym_t target) {
    if (!keyboard || !keyboard->m_xkbState || target == XKB_KEY_NoSymbol)
        return false;

    xkb_keymap* const keymap = xkb_state_get_keymap(keyboard->m_xkbState);
    if (!keymap)
        return false;

    for (xkb_keycode_t keycode = xkb_keymap_min_keycode(keymap); keycode <= xkb_keymap_max_keycode(keymap); ++keycode) {
        if (!keyboard->getPressed(keycode))
            continue;

        if (xkb_state_key_get_one_sym(keyboard->m_xkbState, keycode) == target)
            return true;
    }

    return false;
}

template <typename Predicate>
bool anyKeyboardWithState(Predicate&& predicate) {
    for (const auto& candidate : Input::mgr()->m_keyboards) {
        if (!candidate || !candidate->m_xkbState)
            continue;

        if (predicate(candidate))
            return true;
    }

    return false;
}

int recommandScopeSign(OverviewController::ScopeOverride scope) {
    return scope == OverviewController::ScopeOverride::ForceAll ? 1 : -1;
}

int signedUnit(double value) {
    if (value > 0.0001)
        return 1;
    if (value < -0.0001)
        return -1;
    return 0;
}

const char* trackpadDirectionName(eTrackpadGestureDirection direction) {
    switch (direction) {
        case TRACKPAD_GESTURE_DIR_HORIZONTAL: return "horizontal";
        case TRACKPAD_GESTURE_DIR_VERTICAL: return "vertical";
        case TRACKPAD_GESTURE_DIR_LEFT: return "left";
        case TRACKPAD_GESTURE_DIR_RIGHT: return "right";
        case TRACKPAD_GESTURE_DIR_UP: return "up";
        case TRACKPAD_GESTURE_DIR_DOWN: return "down";
        case TRACKPAD_GESTURE_DIR_SWIPE: return "swipe";
        case TRACKPAD_GESTURE_DIR_PINCH: return "pinch";
        case TRACKPAD_GESTURE_DIR_PINCH_IN: return "pinch_in";
        case TRACKPAD_GESTURE_DIR_PINCH_OUT: return "pinch_out";
        default: return "none";
    }
}

const char* gestureAxisName(GestureAxis axis) {
    return axis == GestureAxis::Vertical ? "vertical" : "horizontal";
}

const char* scrollingDirectionName(ScrollingLayoutDirection direction) {
    switch (direction) {
        case ScrollingLayoutDirection::Left: return "left";
        case ScrollingLayoutDirection::Down: return "down";
        case ScrollingLayoutDirection::Up: return "up";
        case ScrollingLayoutDirection::Right:
        default: return "right";
    }
}

double swipeDistanceForDirection(const ITrackpadGesture::STrackpadGestureBegin& e) {
    if (!e.swipe)
        return 0.0;

    if (e.direction == TRACKPAD_GESTURE_DIR_LEFT || e.direction == TRACKPAD_GESTURE_DIR_RIGHT || e.direction == TRACKPAD_GESTURE_DIR_HORIZONTAL)
        return static_cast<double>(e.scale) * (e.direction == TRACKPAD_GESTURE_DIR_LEFT ? -e.swipe->delta.x : e.swipe->delta.x);

    if (e.direction == TRACKPAD_GESTURE_DIR_UP || e.direction == TRACKPAD_GESTURE_DIR_DOWN || e.direction == TRACKPAD_GESTURE_DIR_VERTICAL)
        return static_cast<double>(e.scale) * (e.direction == TRACKPAD_GESTURE_DIR_UP ? -e.swipe->delta.y : e.swipe->delta.y);

    if (e.direction == TRACKPAD_GESTURE_DIR_SWIPE)
        return static_cast<double>(e.scale) * e.swipe->delta.size();

    return static_cast<double>(e.scale) * e.swipe->delta.size();
}

double swipeDistanceForDirection(const ITrackpadGesture::STrackpadGestureUpdate& e) {
    return swipeDistanceForDirection(ITrackpadGesture::STrackpadGestureBegin{
        .swipe = e.swipe,
        .pinch = e.pinch,
        .direction = e.direction,
        .scale = e.scale,
    });
}

bool shouldWrapWorkspaceIds(const WorkspaceKey targetId, const WorkspaceKey currentId) {
    static auto PWORKSPACEWRAPAROUND = CConfigValue<Config::INTEGER>("animations:workspace_wraparound");

    if (!*PWORKSPACEWRAPAROUND)
        return false;

    WorkspaceKey lowestID = INT64_MAX;
    WorkspaceKey highestID = INT64_MIN;

    for (const auto& workspace : workspaceStateWorkspaces()) {
        if (!workspace || workspaceKey(workspace) < 0 || (workspace->type() == Workspace::eWorkspaceType::SPECIAL))
            continue;

        lowestID = std::min(lowestID, workspaceKey(workspace));
        highestID = std::max(highestID, workspaceKey(workspace));
    }

    return std::min(targetId, currentId) == lowestID && std::max(targetId, currentId) == highestID;
}

Vector2D predictedWorkspaceAnimationOffset(HANDLE handle, const PHLMONITOR& monitor, const PHLWORKSPACE& workspace, bool left, bool incoming) {
    if (!monitor || !workspace)
        return {};

    std::string style = workspace->m_renderOffset->getStyle();
    std::ranges::transform(style, style.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });

    bool vert = style.starts_with("slidevert") || style.starts_with("slidefadevert");
    if (style.find(" top") != std::string::npos) {
        left = false;
        vert = true;
    } else if (style.find(" bottom") != std::string::npos) {
        left = true;
        vert = true;
    } else if (style.find(" left") != std::string::npos) {
        left = false;
        vert = false;
    } else if (style.find(" right") != std::string::npos) {
        left = true;
        vert = false;
    }

    const float movePercent = animationMovePercent(style) / 100.F;

    if (style == "fade")
        return {};

    if (style.starts_with("slidefade")) {
        const double primaryDistance = incoming ? (left ? 1.0 : -1.0) : (left ? -1.0 : 1.0);
        if (vert)
            return Vector2D{0.0, primaryDistance * monitor->m_size.y * movePercent};

        return Vector2D{primaryDistance * monitor->m_size.x * movePercent, 0.0};
    }

    if (vert) {
        const double distance = (static_cast<double>(monitor->m_size.y) + static_cast<double>(getConfigInt(handle, "general:gaps_workspaces", 0))) * movePercent;
        return Vector2D{0.0, incoming ? (left ? distance : -distance) : (left ? -distance : distance)};
    }

    const double distance = (static_cast<double>(monitor->m_size.x) + static_cast<double>(getConfigInt(handle, "general:gaps_workspaces", 0))) * movePercent;
    return Vector2D{incoming ? (left ? distance : -distance) : (left ? -distance : distance), 0.0};
}

double clampUnit(double value) {
    return finiteConfig(value, 1.0, 0.0, 1.0);
}

bool hasUsableWindowSize(const Vector2D& size) {
    return size.x >= 1.0 && size.y >= 1.0;
}

Rect makeRect(double x, double y, double width, double height) {
    return {
        x,
        y,
        std::max(1.0, width),
        std::max(1.0, height),
    };
}

Rect translateRect(const Rect& rect, double dx, double dy) {
    return makeRect(rect.x + dx, rect.y + dy, rect.width, rect.height);
}



Rect clampRectInside(const Rect& rect, const Rect& bounds) {
    const double width = std::min(rect.width, bounds.width);
    const double height = std::min(rect.height, bounds.height);
    double x = rect.x;
    double y = rect.y;

    if (x < bounds.x)
        x = bounds.x;
    if (x + width > bounds.x + bounds.width)
        x = bounds.x + bounds.width - width;

    if (y < bounds.y)
        y = bounds.y;
    if (y + height > bounds.y + bounds.height)
        y = bounds.y + bounds.height - height;

    return makeRect(x, y, width, height);
}







struct EdgeMotionAffinity {
    double verticalEdge = 0.0;
    double horizontalEdge = 0.0;
    double corner = 0.0;
};

EdgeMotionAffinity edgeMotionAffinityForRect(const Rect& rect, const Rect& bounds) {
    if (bounds.width <= 1.0 || bounds.height <= 1.0)
        return {};

    const double centerX = rect.centerX();
    const double centerY = rect.centerY();
    const double leftDistance = std::max(0.0, centerX - bounds.x);
    const double rightDistance = std::max(0.0, bounds.x + bounds.width - centerX);
    const double topDistance = std::max(0.0, centerY - bounds.y);
    const double bottomDistance = std::max(0.0, bounds.y + bounds.height - centerY);

    EdgeMotionAffinity affinity;
    affinity.verticalEdge = clampUnit(1.0 - std::min(leftDistance, rightDistance) / std::max(1.0, bounds.width * 0.24));
    affinity.horizontalEdge = clampUnit(1.0 - std::min(topDistance, bottomDistance) / std::max(1.0, bounds.height * 0.24));
    affinity.corner = affinity.verticalEdge * affinity.horizontalEdge;
    return affinity;
}

double edgeAwareMotionDistance2(const Rect& source, const Rect& target, const Rect& bounds) {
    const EdgeMotionAffinity affinity = edgeMotionAffinityForRect(source, bounds);
    const double             dx = target.centerX() - source.centerX();
    const double             dy = target.centerY() - source.centerY();
    const double             xWeight = 1.0 + affinity.verticalEdge * 7.0 + affinity.corner * 10.0;
    const double             yWeight = 1.0 + affinity.horizontalEdge * 7.0 + affinity.corner * 10.0;
    return dx * dx * xWeight + dy * dy * yWeight;
}

Rect inflateRect(const Rect& rect, double amountX, double amountY) {
    return makeRect(rect.x - amountX, rect.y - amountY, rect.width + amountX * 2.0, rect.height + amountY * 2.0);
}

Rect deflateRectFromCenter(const Rect& rect, double amountX, double amountY) {
    const double width = std::max(1.0, rect.width - amountX * 2.0);
    const double height = std::max(1.0, rect.height - amountY * 2.0);
    return makeRect(rect.centerX() - width * 0.5, rect.centerY() - height * 0.5, width, height);
}

bool rectsOverlap(const Rect& lhs, const Rect& rhs) {
    return lhs.x < rhs.x + rhs.width && lhs.x + lhs.width > rhs.x && lhs.y < rhs.y + rhs.height && lhs.y + lhs.height > rhs.y;
}

void emitWorkspaceActiveEvents(const PHLWORKSPACE& workspace) {
    if (!workspace || (workspace->type() == Workspace::eWorkspaceType::SPECIAL))
        return;

    if (IPC::Socket2::sock()) {
        IPC::Socket2::sock()->postEvent(IPC::Socket2::SEvent{"workspace", workspace->addressableName()});
        IPC::Socket2::sock()->postEvent(IPC::Socket2::SEvent{"workspacev2", std::format("{},{}", workspace->addressableName(), workspace->displayName())});
    }
    Event::bus()->m_events.workspace.active.emit(workspace);
}

Rect moveRectOutsideBoundsAlongDirection(const Rect& rect, const Rect& bounds, double directionX, double directionY) {
    constexpr double OUTSIDE_MARGIN = 32.0;

    double directionLength = std::hypot(directionX, directionY);
    if (directionLength <= 0.001) {
        directionX = rect.centerX() >= bounds.centerX() ? 1.0 : -1.0;
        directionY = 0.0;
        directionLength = 1.0;
    }

    directionX /= directionLength;
    directionY /= directionLength;

    std::vector<double> distances;
    distances.reserve(4);
    const auto appendDistance = [&](double distance) {
        if (std::isfinite(distance) && distance >= 0.0)
            distances.push_back(distance);
    };

    if (directionX > 0.001)
        appendDistance((bounds.x + bounds.width + OUTSIDE_MARGIN - rect.x) / directionX);
    else if (directionX < -0.001)
        appendDistance((bounds.x - OUTSIDE_MARGIN - (rect.x + rect.width)) / directionX);

    if (directionY > 0.001)
        appendDistance((bounds.y + bounds.height + OUTSIDE_MARGIN - rect.y) / directionY);
    else if (directionY < -0.001)
        appendDistance((bounds.y - OUTSIDE_MARGIN - (rect.y + rect.height)) / directionY);

    std::ranges::sort(distances);
    for (const double distance : distances) {
        const Rect candidate = translateRect(rect, directionX * distance, directionY * distance);
        if (!rectsOverlap(candidate, bounds))
            return candidate;
    }

    const double fallbackDistance = std::max({bounds.width, bounds.height, rect.width, rect.height}) + OUTSIDE_MARGIN;
    return translateRect(rect, directionX * fallbackDistance, directionY * fallbackDistance);
}



CBox toBox(const Rect& rect) {
    return {
        rect.x,
        rect.y,
        rect.width,
        rect.height,
    };
}

Rect rectToMonitorLocal(const Rect& rect, const PHLMONITOR& monitor) {
    if (!monitor)
        return rect;

    return makeRect(rect.x - monitor->m_position.x, rect.y - monitor->m_position.y, rect.width, rect.height);
}

double renderScaleForMonitor(const PHLMONITOR& monitor) {
    if (!monitor || monitor->m_scale <= 0.0)
        return 1.0;

    return monitor->m_scale;
}

Rect scaleRectForRender(const Rect& rect, const PHLMONITOR& monitor) {
    const double scale = renderScaleForMonitor(monitor);
    return makeRect(rect.x * scale, rect.y * scale, rect.width * scale, rect.height * scale);
}

Rect rectToMonitorRenderLocal(const Rect& rect, const PHLMONITOR& monitor) {
    return scaleRectForRender(rectToMonitorLocal(rect, monitor), monitor);
}

SP<Render::IFramebuffer> createFramebuffer(const std::string& name) {
    return Render::renderer() ? Render::renderer()->createFB(name) : nullptr;
}

SP<Render::IFramebuffer> layerFramebufferFor(const PHLLS& layer) {
    if (!layer || !Render::renderer())
        return nullptr;

    return Render::renderer()->makeSnapshotFB(layer);
}

void setTextureLinearFiltering(const SP<Render::ITexture>& texture) {
    if (!texture)
        return;

    texture->setTexParameter(GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    texture->setTexParameter(GL_TEXTURE_MIN_FILTER, GL_LINEAR);
}

void setFramebufferLinearFiltering(Render::IFramebuffer& framebuffer) {
    setTextureLinearFiltering(framebuffer.getTexture());
}

std::optional<GLuint> framebufferId(Render::IFramebuffer& framebuffer) {
    auto* glFramebuffer = dynamic_cast<Render::GL::CGLFramebuffer*>(&framebuffer);
    if (!glFramebuffer)
        return std::nullopt;

    return glFramebuffer->getFBID();
}

struct FramebufferBlitRect {
    GLint left = 0;
    GLint bottom = 0;
    GLint right = 0;
    GLint top = 0;
};

std::optional<FramebufferBlitRect> rectToFramebufferBlitRect(const Rect& rect, const Vector2D& framebufferSize) {
    if (!std::isfinite(rect.x) || !std::isfinite(rect.y) || !std::isfinite(rect.width) || !std::isfinite(rect.height) ||
        !std::isfinite(framebufferSize.x) || !std::isfinite(framebufferSize.y) || framebufferSize.x < 1.0 || framebufferSize.y < 1.0 ||
        framebufferSize.x > std::numeric_limits<GLint>::max() || framebufferSize.y > std::numeric_limits<GLint>::max())
        return std::nullopt;
    const GLint framebufferWidth = static_cast<GLint>(framebufferSize.x);
    const GLint framebufferHeight = static_cast<GLint>(framebufferSize.y);

    const GLint left = static_cast<GLint>(std::clamp(std::floor(rect.x), 0.0, static_cast<double>(framebufferWidth)));
    const GLint right = static_cast<GLint>(std::clamp(std::ceil(rect.x + rect.width), 0.0, static_cast<double>(framebufferWidth)));
    const GLint topFromTop = static_cast<GLint>(std::clamp(std::floor(rect.y), 0.0, static_cast<double>(framebufferHeight)));
    const GLint bottomFromTop = static_cast<GLint>(std::clamp(std::ceil(rect.y + rect.height), 0.0, static_cast<double>(framebufferHeight)));
    const GLint bottom = framebufferHeight - bottomFromTop;
    const GLint top = framebufferHeight - topFromTop;

    if (left >= right || bottom >= top)
        return std::nullopt;

    return FramebufferBlitRect{
        .left = left,
        .bottom = bottom,
        .right = right,
        .top = top,
    };
}

bool blitFramebufferRegion(Render::IFramebuffer& sourceFramebuffer, Render::IFramebuffer& targetFramebuffer, const Rect& sourceRect, const Rect& targetRect) {
    // GLES2 has no glBlitFramebuffer nor separate read/draw framebuffer targets.
    if (legacyGLES2Renderer() || !sourceFramebuffer.isAllocated() || !targetFramebuffer.isAllocated())
        return false;

    const auto sourceBlitRect = rectToFramebufferBlitRect(sourceRect, sourceFramebuffer.m_size);
    const auto targetBlitRect = rectToFramebufferBlitRect(targetRect, targetFramebuffer.m_size);
    if (!sourceBlitRect || !targetBlitRect)
        return false;
    const auto sourceFramebufferId = framebufferId(sourceFramebuffer);
    const auto targetFramebufferId = framebufferId(targetFramebuffer);
    if (!sourceFramebufferId || !targetFramebufferId)
        return false;

    GLint       previousReadFramebuffer = 0;
    GLint       previousDrawFramebuffer = 0;
    GLfloat     previousClearColor[4] = {};
    const bool  scissorEnabled = glIsEnabled(GL_SCISSOR_TEST);

    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previousReadFramebuffer);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previousDrawFramebuffer);
    glGetFloatv(GL_COLOR_CLEAR_VALUE, previousClearColor);

    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, *targetFramebufferId);
    glClearColor(0.0F, 0.0F, 0.0F, 0.0F);
    glClear(GL_COLOR_BUFFER_BIT);

    glBindFramebuffer(GL_READ_FRAMEBUFFER, *sourceFramebufferId);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, *targetFramebufferId);
    glBlitFramebuffer(sourceBlitRect->left, sourceBlitRect->bottom, sourceBlitRect->right, sourceBlitRect->top, targetBlitRect->left, targetBlitRect->bottom,
                      targetBlitRect->right, targetBlitRect->top, GL_COLOR_BUFFER_BIT, GL_LINEAR);

    glClearColor(previousClearColor[0], previousClearColor[1], previousClearColor[2], previousClearColor[3]);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, previousReadFramebuffer);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, previousDrawFramebuffer);
    if (scissorEnabled)
        glEnable(GL_SCISSOR_TEST);
    else
        glDisable(GL_SCISSOR_TEST);

    return glGetError() == GL_NO_ERROR;
}

bool renderTextureIntoFramebuffer(const PHLMONITOR& monitor, const SP<Render::IFramebuffer>& targetFramebuffer, const SP<Render::ITexture>& texture,
                                  const CBox& destinationBox, std::optional<eTransform> textureTransform = std::nullopt) {
    if (!monitor || !Render::renderer() || !Render::GL::gl() || !texture || !targetFramebuffer || !targetFramebuffer->isAllocated())
        return false;

    setTextureLinearFiltering(texture);
    setFramebufferLinearFiltering(*targetFramebuffer);

    const bool previousBlockScreenShader = renderContext().m_data.blockScreenShader;
    CRegion     fakeDamage{0, 0, targetFramebuffer->m_size.x, targetFramebuffer->m_size.y};
    if (!Render::renderer()->beginFullFakeRender(monitor, fakeDamage, targetFramebuffer)) {
        renderContext().m_data.blockScreenShader = previousBlockScreenShader;
        return false;
    }

    Render::renderer()->setViewport(0, 0, static_cast<int>(std::lround(targetFramebuffer->m_size.x)),
                                 static_cast<int>(std::lround(targetFramebuffer->m_size.y)));
    renderContext().m_data.blockScreenShader = true;
    // Match Hyprland's own arbitrary-size framebuffer path (getBackground):
    // export projection uses framebuffer-local coordinates and its damage must
    // not be transformed back into physical output orientation. Otherwise a
    // 90-degree output constrains the copy to a width/height-swapped scissor.
    renderContext().m_data.fbSize = targetFramebuffer->m_size;
    renderContext().m_data.transformDamage = false;
    Render::renderer()->setProjectionType(renderContext(), Render::RPT_EXPORT);
    Render::renderer()->draw(renderContext(), CClearPassElement::SClearData{.color = CHyprColor{0.0, 0.0, 0.0, 0.0}}, fakeDamage);
    const auto previousTextureTransform = texture->m_transform;
    if (textureTransform)
        texture->m_transform = *textureTransform;
    Render::GL::gl()->renderTexture(renderContext(), texture, destinationBox, {.a = 1.0F});
    texture->m_transform = previousTextureTransform;
    Render::renderer()->endRender();
    renderContext().m_data.blockScreenShader = previousBlockScreenShader;
    return true;
}

SP<Render::IFramebuffer> normalizeMonitorFramebuffer(const PHLMONITOR& monitor, const SP<Render::IFramebuffer>& sourceFramebuffer,
                                                     const std::string& name) {
    if (!monitor || !sourceFramebuffer || !sourceFramebuffer->isAllocated() || !sourceFramebuffer->getTexture())
        return nullptr;

    if (monitor->m_transform == WL_OUTPUT_TRANSFORM_NORMAL)
        return sourceFramebuffer;

    const int width = std::max(1, static_cast<int>(std::lround(monitor->m_transformedSize.x)));
    const int height = std::max(1, static_cast<int>(std::lround(monitor->m_transformedSize.y)));
    auto normalized = createFramebuffer(name);
    if (!normalized || !allocateSnapshotFramebufferLike(*normalized, *sourceFramebuffer, width, height))
        return nullptr;

    setFramebufferLinearFiltering(*normalized);
    // Hyprland snapshots use the output's physical buffer dimensions. Convert
    // them back to transformed monitor space before logical crops or scaling.
    // Mat3x3::projectBox applies a texture transform inside the destination
    // rectangle; it does not rotate that rectangle's dimensions. Therefore the
    // destination must already use the transformed framebuffer size. Centering
    // the physical-sized rectangle adds half the width/height delta as an
    // artificial offset (344 px for a 2752x2064 -> 2064x2752 rotation).
    const auto inverseTransform = Math::wlTransformToHyprutils(Math::invertTransform(monitor->m_transform));
    if (!renderTextureIntoFramebuffer(monitor, normalized, sourceFramebuffer->getTexture(), CBox{0, 0, width, height}, inverseTransform))
        return nullptr;

    return normalized;
}

struct GaussianBlurPipeline {
    GLuint program = 0;
    GLuint vertexShader = 0;
    GLuint fragmentShader = 0;
    GLuint vao = 0;
    GLuint vbo = 0;
    GLint  textureLocation = -1;
    GLint  texelSizeLocation = -1;
    GLint  directionLocation = -1;
    GLint  radiusLocation = -1;
    bool   ready = false;
    bool   failed = false;
};

GaussianBlurPipeline& gaussianBlurPipeline() {
    static GaussianBlurPipeline pipeline;
    return pipeline;
}

GLuint compileShaderStage(GLenum type, const char* source) {
    const GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);

    GLint compiled = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (compiled == GL_TRUE)
        return shader;

    GLint infoLogLength = 0;
    glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &infoLogLength);
    std::string infoLog(std::max(1, infoLogLength), '\0');
    glGetShaderInfoLog(shader, infoLogLength, nullptr, infoLog.data());
    glDeleteShader(shader);
    if (Log::logger())
        LOG(Log::ERR, "[hymission] gaussian blur shader compile failed: " + infoLog);
    return 0;
}

bool ensureGaussianBlurPipeline() {
    auto& pipeline = gaussianBlurPipeline();
    if (pipeline.ready)
        return true;
    if (legacyGLES2Renderer())
        return false; // the blur shaders are GLES 3.2
    if (pipeline.failed)
        return false;
    if (!Render::renderer())
        return false;

    Render::GL::gl()->makeEGLCurrent();

    static constexpr char kVertexSource[] = R"(#version 320 es
precision highp float;
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aTexCoord;
out vec2 vTexCoord;
void main() {
    vTexCoord = aTexCoord;
    gl_Position = vec4(aPos, 0.0, 1.0);
}
)";

    static constexpr char kFragmentSource[] = R"(#version 320 es
precision highp float;
in vec2 vTexCoord;
layout(location = 0) out vec4 fragColor;
uniform sampler2D uTexture;
uniform vec2 uTexelSize;
uniform vec2 uDirection;
uniform float uRadius;
void main() {
    vec2 stepVec = uTexelSize * uDirection * uRadius;
    vec4 color = texture(uTexture, vTexCoord) * 0.2270270270;
    color += texture(uTexture, vTexCoord + stepVec * 1.3846153846) * 0.3162162162;
    color += texture(uTexture, vTexCoord - stepVec * 1.3846153846) * 0.3162162162;
    color += texture(uTexture, vTexCoord + stepVec * 3.2307692308) * 0.0702702703;
    color += texture(uTexture, vTexCoord - stepVec * 3.2307692308) * 0.0702702703;
    fragColor = color;
}
)";

    pipeline.vertexShader = compileShaderStage(GL_VERTEX_SHADER, kVertexSource);
    pipeline.fragmentShader = compileShaderStage(GL_FRAGMENT_SHADER, kFragmentSource);
    if (!pipeline.vertexShader || !pipeline.fragmentShader) {
        pipeline.failed = true;
        return false;
    }

    pipeline.program = glCreateProgram();
    glAttachShader(pipeline.program, pipeline.vertexShader);
    glAttachShader(pipeline.program, pipeline.fragmentShader);
    glLinkProgram(pipeline.program);

    GLint linked = GL_FALSE;
    glGetProgramiv(pipeline.program, GL_LINK_STATUS, &linked);
    if (linked != GL_TRUE) {
        GLint infoLogLength = 0;
        glGetProgramiv(pipeline.program, GL_INFO_LOG_LENGTH, &infoLogLength);
        std::string infoLog(std::max(1, infoLogLength), '\0');
        glGetProgramInfoLog(pipeline.program, infoLogLength, nullptr, infoLog.data());
        if (Log::logger())
            LOG(Log::ERR, "[hymission] gaussian blur shader link failed: " + infoLog);
        glDeleteProgram(pipeline.program);
        pipeline.program = 0;
        pipeline.failed = true;
        return false;
    }

    static constexpr std::array<float, 16> kQuadVertices = {
        -1.0F, -1.0F, 0.0F, 0.0F,
         1.0F, -1.0F, 1.0F, 0.0F,
        -1.0F,  1.0F, 0.0F, 1.0F,
         1.0F,  1.0F, 1.0F, 1.0F,
    };

    glGenVertexArrays(1, &pipeline.vao);
    glGenBuffers(1, &pipeline.vbo);
    glBindVertexArray(pipeline.vao);
    glBindBuffer(GL_ARRAY_BUFFER, pipeline.vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(kQuadVertices), kQuadVertices.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), reinterpret_cast<void*>(0));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), reinterpret_cast<void*>(2 * sizeof(float)));
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindVertexArray(0);

    pipeline.textureLocation = glGetUniformLocation(pipeline.program, "uTexture");
    pipeline.texelSizeLocation = glGetUniformLocation(pipeline.program, "uTexelSize");
    pipeline.directionLocation = glGetUniformLocation(pipeline.program, "uDirection");
    pipeline.radiusLocation = glGetUniformLocation(pipeline.program, "uRadius");
    pipeline.ready = pipeline.textureLocation >= 0 && pipeline.texelSizeLocation >= 0 && pipeline.directionLocation >= 0 && pipeline.radiusLocation >= 0;
    pipeline.failed = !pipeline.ready;
    return pipeline.ready;
}

void destroyGaussianBlurPipeline() {
    auto& pipeline = gaussianBlurPipeline();
    if (!pipeline.ready && !pipeline.failed && pipeline.program == 0 && pipeline.vao == 0 && pipeline.vbo == 0 && pipeline.vertexShader == 0 && pipeline.fragmentShader == 0)
        return;

    if (Render::renderer())
        Render::GL::gl()->makeEGLCurrent();

    if (pipeline.vbo)
        glDeleteBuffers(1, &pipeline.vbo);
    if (pipeline.vao)
        glDeleteVertexArrays(1, &pipeline.vao);
    if (pipeline.program)
        glDeleteProgram(pipeline.program);
    if (pipeline.vertexShader)
        glDeleteShader(pipeline.vertexShader);
    if (pipeline.fragmentShader)
        glDeleteShader(pipeline.fragmentShader);
    pipeline = {};
}

bool renderGaussianBlurPass(Render::IFramebuffer& sourceFramebuffer, Render::IFramebuffer& targetFramebuffer, const Vector2D& direction, float radius) {
    if (!ensureGaussianBlurPipeline() || !sourceFramebuffer.isAllocated() || !targetFramebuffer.isAllocated())
        return false;
    const auto targetFramebufferId = framebufferId(targetFramebuffer);
    if (!targetFramebufferId)
        return false;

    auto texture = sourceFramebuffer.getTexture();
    if (!texture)
        return false;

    setTextureLinearFiltering(texture);
    setFramebufferLinearFiltering(targetFramebuffer);

    GLint previousFramebuffer = 0;
    GLint previousProgram = 0;
    GLint previousVAO = 0;
    GLint previousArrayBuffer = 0;
    GLint previousActiveTexture = 0;
    GLint previousTexture0 = 0;
    GLint previousViewport[4] = {};
    const GLboolean blendEnabled = glIsEnabled(GL_BLEND);
    const GLboolean scissorEnabled = glIsEnabled(GL_SCISSOR_TEST);

    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previousFramebuffer);
    glGetIntegerv(GL_CURRENT_PROGRAM, &previousProgram);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &previousVAO);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &previousArrayBuffer);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &previousActiveTexture);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture0);
    glGetIntegerv(GL_VIEWPORT, previousViewport);

    glBindFramebuffer(GL_FRAMEBUFFER, *targetFramebufferId);
    glViewport(0, 0, static_cast<GLsizei>(std::lround(targetFramebuffer.m_size.x)), static_cast<GLsizei>(std::lround(targetFramebuffer.m_size.y)));
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0.0F, 0.0F, 0.0F, 0.0F);
    glClear(GL_COLOR_BUFFER_BIT);

    const auto& pipeline = gaussianBlurPipeline();
    glUseProgram(pipeline.program);
    glBindVertexArray(pipeline.vao);
    texture->bind();
    glUniform1i(pipeline.textureLocation, 0);
    glUniform2f(pipeline.texelSizeLocation, 1.0F / static_cast<float>(std::max(1.0, sourceFramebuffer.m_size.x)),
                1.0F / static_cast<float>(std::max(1.0, sourceFramebuffer.m_size.y)));
    glUniform2f(pipeline.directionLocation, static_cast<float>(direction.x), static_cast<float>(direction.y));
    glUniform1f(pipeline.radiusLocation, radius);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    texture->unbind();

    glBindTexture(GL_TEXTURE_2D, previousTexture0);
    glActiveTexture(previousActiveTexture);
    glBindBuffer(GL_ARRAY_BUFFER, previousArrayBuffer);
    glBindVertexArray(previousVAO);
    glUseProgram(previousProgram);
    glBindFramebuffer(GL_FRAMEBUFFER, previousFramebuffer);
    glViewport(previousViewport[0], previousViewport[1], previousViewport[2], previousViewport[3]);
    if (blendEnabled)
        glEnable(GL_BLEND);
    else
        glDisable(GL_BLEND);
    if (scissorEnabled)
        glEnable(GL_SCISSOR_TEST);
    else
        glDisable(GL_SCISSOR_TEST);
    return true;
}

bool buildBlurredProxyFramebuffers(const SP<Render::IFramebuffer>& sourceFramebuffer, const std::array<SP<Render::IFramebuffer>, 4>& blurredFramebuffers) {
    if (!Render::renderer() || !sourceFramebuffer || !sourceFramebuffer->isAllocated())
        return false;

    Render::GL::gl()->makeEGLCurrent();

    const int framebufferWidth = static_cast<int>(std::lround(sourceFramebuffer->m_size.x));
    const int framebufferHeight = static_cast<int>(std::lround(sourceFramebuffer->m_size.y));
    auto      horizontalFramebuffer = createFramebuffer("hymission hidden strip horizontal blur");
    auto      verticalFramebuffer = createFramebuffer("hymission hidden strip vertical blur");
    if (!horizontalFramebuffer || !verticalFramebuffer ||
        !allocateSnapshotFramebufferLike(*horizontalFramebuffer, *sourceFramebuffer, framebufferWidth, framebufferHeight) ||
        !allocateSnapshotFramebufferLike(*verticalFramebuffer, *sourceFramebuffer, framebufferWidth, framebufferHeight))
        return false;
    setFramebufferLinearFiltering(*horizontalFramebuffer);
    setFramebufferLinearFiltering(*verticalFramebuffer);

    constexpr std::array<int, 4> kBlurIterations = {1, 3, 6, 10};
    constexpr float              kGaussianStepRadius = 1.35F;
    std::size_t                  blurLevelIndex = 0;
    int                          completedIterations = 0;
    Render::IFramebuffer*        currentSource = sourceFramebuffer.get();

    while (blurLevelIndex < blurredFramebuffers.size()) {
        if (!blurredFramebuffers[blurLevelIndex] || !blurredFramebuffers[blurLevelIndex]->isAllocated())
            return false;
        setFramebufferLinearFiltering(*blurredFramebuffers[blurLevelIndex]);

        if (!renderGaussianBlurPass(*currentSource, *horizontalFramebuffer, Vector2D{1.0, 0.0}, kGaussianStepRadius))
            return false;
        if (!renderGaussianBlurPass(*horizontalFramebuffer, *verticalFramebuffer, Vector2D{0.0, 1.0}, kGaussianStepRadius))
            return false;

        ++completedIterations;
        currentSource = verticalFramebuffer.get();

        if (completedIterations < kBlurIterations[blurLevelIndex])
            continue;

        if (!blitFramebufferRegion(*currentSource, *blurredFramebuffers[blurLevelIndex], makeRect(0.0, 0.0, currentSource->m_size.x, currentSource->m_size.y),
                                   makeRect(0.0, 0.0, blurredFramebuffers[blurLevelIndex]->m_size.x, blurredFramebuffers[blurLevelIndex]->m_size.y)))
            return false;

        ++blurLevelIndex;
    }

    return true;
}

double scaleLengthForRender(const PHLMONITOR& monitor, double logicalLength) {
    return logicalLength * renderScaleForMonitor(monitor);
}

int scaleFontSizeForRender(const PHLMONITOR& monitor, int logicalSize) {
    return std::max(1, static_cast<int>(std::lround(scaleLengthForRender(monitor, logicalSize))));
}

void expandRenderDamageToFullMonitor(const PHLMONITOR& monitor) {
    if (!monitor)
        return;

    CRegion fullMonitorDamage{0.0, 0.0, monitor->m_transformedSize.x, monitor->m_transformedSize.y};
    CRegion damage = renderContext().m_data.damage.copy();
    damage.add(fullMonitorDamage);
    CRegion finalDamage = renderContext().m_data.finalDamage.copy();
    finalDamage.add(fullMonitorDamage);
    renderContext().m_data.damage = damage;
    renderContext().m_data.finalDamage = finalDamage;
}

Vector2D renderedWindowPosition(const PHLWINDOW& window, bool goal = false) {
    if (!window)
        return {};

    // Hyprland's realPosition is already expressed in global compositor coordinates.
    // Adding workspace render offsets or floating offsets here double-counts them and
    // pushes overview open/close geometry toward off-screen workspace animation space.
    return goal ? window->position(Desktop::View::IGeometric::GEOMETRIC_GOAL) : window->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
}

Rect stateSnapshotGlobalRectForWindow(const PHLWINDOW& window, bool goal = false) {
    if (!window)
        return {};

    Vector2D position = renderedWindowPosition(window, goal);
    const Vector2D size = goal ? window->size(Desktop::View::IGeometric::GEOMETRIC_GOAL) : window->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
    return makeRect(position.x, position.y, size.x, size.y);
}

Rect layoutAnchorGlobalRectForWindow(const PHLWINDOW& window, bool goal = false) {
    if (!window)
        return {};

    const Vector2D position = renderedWindowPosition(window, goal);
    const Vector2D size = goal ? window->size(Desktop::View::IGeometric::GEOMETRIC_GOAL) : window->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
    return makeRect(position.x, position.y, size.x, size.y);
}

Rect sceneGlobalRectForWindow(const PHLWINDOW& window, bool goal = false) {
    if (!window)
        return {};

    Vector2D position = renderedWindowPosition(window, goal);
    if (window->m_workspace && !static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED))
        position += goal ? window->m_workspace->m_renderOffset->goal() : window->m_workspace->m_renderOffset->value();

    const Vector2D size = goal ? window->size(Desktop::View::IGeometric::GEOMETRIC_GOAL) : window->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
    return makeRect(position.x, position.y, size.x, size.y);
}

Rect renderGlobalRectForWindow(const PHLWINDOW& window, bool goal = false) {
    Rect rect = sceneGlobalRectForWindow(window, goal);
    if (window && window->isFloating())
        rect = translateRect(rect, window->presentation().floatingOffset().x, window->presentation().floatingOffset().y);
    return rect;
}

Rect surfaceRenderGlobalRectForWindow(const PHLWINDOW& window) {
    if (!window)
        return {};

    return renderGlobalRectForWindow(window);
}

Layout::Tiled::CScrollingAlgorithm* scrollingAlgorithmForWorkspace(const PHLWORKSPACE& workspace) {
    if (!workspace || !workspace->space())
        return nullptr;

    const auto algorithm = workspace->space()->algorithm();
    if (!algorithm || !algorithm->tiledAlgo())
        return nullptr;

    return dynamic_cast<Layout::Tiled::CScrollingAlgorithm*>(algorithm->tiledAlgo().get());
}

bool isFloatingOverviewWindow(const PHLWINDOW& window) {
    if (!window)
        return false;

    if (window->isFloating())
        return true;

    const auto target = window->layoutTarget();
    return target && target->floating();
}

Rect centeredSurfaceRectInLayoutBox(const CBox& layoutBox, const Rect& surfaceGlobal) {
    const double width = surfaceGlobal.width > 1.0 ? surfaceGlobal.width : layoutBox.width;
    const double height = surfaceGlobal.height > 1.0 ? surfaceGlobal.height : layoutBox.height;
    return makeRect(layoutBox.x + (layoutBox.width - width) * 0.5, layoutBox.y + (layoutBox.height - height) * 0.5, width, height);
}

Rect scrollingOverviewSourceGlobalRectForWindow(const PHLWINDOW& window, const Rect& fallbackGlobal) {
    if (!window)
        return fallbackGlobal;

    const auto target = window->layoutTarget();
    if (!target)
        return fallbackGlobal;

    const CBox targetBox = target->position();
    if (targetBox.width <= 1.0 || targetBox.height <= 1.0)
        return fallbackGlobal;

    if (target->floating())
        return fallbackGlobal;

    CBox layoutBox = targetBox;
    if (auto* scrolling = scrollingAlgorithmForWorkspace(window->m_workspace); scrolling) {
        if (const auto targetData = scrolling->dataFor(target); targetData && targetData->layoutBox.width > 1.0 && targetData->layoutBox.height > 1.0)
            layoutBox = targetData->layoutBox;
    }

    return centeredSurfaceRectInLayoutBox(layoutBox, fallbackGlobal);
}

struct ScrollingOverviewGeometry {
    Rect        sourceGlobal;
    Rect        baseGlobal;
    GestureAxis primaryAxis = GestureAxis::Horizontal;
};

std::optional<ScrollingOverviewGeometry> scrollingOverviewTapeRowGeometryForWindow(const PHLWINDOW& window, const Rect& fallbackGlobal, double previewGap) {
    if (!window || !window->m_workspace || !window->m_workspace->space())
        return std::nullopt;

    const auto target = window->layoutTarget();
    if (!target || target->floating())
        return std::nullopt;

    auto* const scrolling = scrollingAlgorithmForWorkspace(window->m_workspace);
    if (!scrolling || !scrolling->m_scrollingData || !scrolling->m_scrollingData->controller)
        return std::nullopt;

    const auto targetData = scrolling->dataFor(target);
    if (!targetData || targetData->layoutBox.width <= 1.0 || targetData->layoutBox.height <= 1.0)
        return std::nullopt;

    const CBox workAreaBox = window->m_workspace->space()->workArea();
    if (workAreaBox.width <= 1.0 || workAreaBox.height <= 1.0)
        return std::nullopt;

    const auto* const controller = scrolling->m_scrollingData->controller.get();
    const bool        horizontal = controller->isPrimaryHorizontal();
    const Rect        baseGlobal = makeRect(workAreaBox.x, workAreaBox.y, workAreaBox.width, workAreaBox.height);

    struct ColumnEntry {
        SP<Layout::Tiled::SColumnData> column;
        double                         primary = 0.0;
    };

    std::vector<ColumnEntry> columns;
    columns.reserve(scrolling->m_scrollingData->columns.size());
    for (const auto& column : scrolling->m_scrollingData->columns) {
        if (!column || column->targetDatas.empty())
            continue;

        const auto firstTarget = std::ranges::find_if(column->targetDatas, [](const auto& candidate) {
            return candidate && candidate->target && candidate->layoutBox.width > 1.0 && candidate->layoutBox.height > 1.0;
        });
        if (firstTarget == column->targetDatas.end())
            continue;

        const CBox& box = (*firstTarget)->layoutBox;
        columns.push_back({
            .column = column,
            .primary = horizontal ? box.x : box.y,
        });
    }

    if (columns.empty())
        return std::nullopt;

    std::stable_sort(columns.begin(), columns.end(), [](const ColumnEntry& lhs, const ColumnEntry& rhs) { return lhs.primary < rhs.primary; });

    const double       rowStartPrimary = columns.front().primary;
    double             cursorPrimary = rowStartPrimary;
    std::optional<Rect> targetSource;
    for (const auto& columnEntry : columns) {
        const auto& column = columnEntry.column;
        for (const auto& candidate : column->targetDatas) {
            if (!candidate || !candidate->target || candidate->layoutBox.width <= 1.0 || candidate->layoutBox.height <= 1.0)
                continue;

            const CBox& layoutBox = candidate->layoutBox;
            const double columnPrimaryLength = std::max(1.0, horizontal ? layoutBox.width : layoutBox.height);
            const double fallbackPrimaryLength = std::max(1.0, horizontal ? fallbackGlobal.width : fallbackGlobal.height);
            const double stepPrimary = niriScrollingPreviewCellLength(columnPrimaryLength, fallbackPrimaryLength);
            const double advancePrimary = niriScrollingPreviewAdvance(columnPrimaryLength, fallbackPrimaryLength, previewGap);

            if (candidate != targetData) {
                cursorPrimary += advancePrimary;
                continue;
            }

            Rect source = centeredSurfaceRectInLayoutBox(layoutBox, fallbackGlobal);
            if (horizontal) {
                source.x = cursorPrimary + (stepPrimary - source.width) * 0.5;
                source.y = baseGlobal.y + (baseGlobal.height - source.height) * 0.5;
            } else {
                source.x = baseGlobal.x + (baseGlobal.width - source.width) * 0.5;
                source.y = cursorPrimary + (stepPrimary - source.height) * 0.5;
            }

            targetSource = source;
            cursorPrimary += advancePrimary;
        }
    }

    if (!targetSource)
        return std::nullopt;

    return ScrollingOverviewGeometry{
        .sourceGlobal = *targetSource,
        .baseGlobal = baseGlobal,
        .primaryAxis = horizontal ? GestureAxis::Horizontal : GestureAxis::Vertical,
    };
}

Rect floatingOverviewSourceGlobalRectForWindow(const PHLWINDOW& window, const Rect& fallbackGlobal) {
    if (!window)
        return fallbackGlobal;

    if (!isFloatingOverviewWindow(window))
        return fallbackGlobal;

    // Floating layout positions are not part of the scrolling tape. Anchor the
    // overview preview from the live compositor rect so a window on the right
    // side of the workspace remains on the right after the workspace-scale map.
    return fallbackGlobal;
}

Rect niriFloatingOverviewBaseGlobalRect(const PHLMONITOR& monitor) {
    if (!monitor)
        return {};

    CBox box = monitor->logicalBoxMinusReserved();
    if (box.width <= 1.0 || box.height <= 1.0)
        box = CBox{monitor->m_position.x, monitor->m_position.y, monitor->m_size.x, monitor->m_size.y};

    return makeRect(box.x, box.y, box.width, box.height);
}

std::string vectorToString(const Vector2D& value) {
    std::ostringstream out;
    out << value.x << ',' << value.y;
    return out.str();
}

std::string boxToString(const CBox& box) {
    std::ostringstream out;
    out << box.x << ',' << box.y << ' ' << box.width << 'x' << box.height;
    return out.str();
}

std::string rectToString(const Rect& rect) {
    std::ostringstream out;
    out << rect.x << ',' << rect.y << ' ' << rect.width << 'x' << rect.height;
    return out.str();
}

std::string trimCopy(std::string value) {
    const auto isSpace = [](unsigned char ch) { return std::isspace(ch) != 0; };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), [&](unsigned char ch) { return !isSpace(ch); }));
    value.erase(std::find_if(value.rbegin(), value.rend(), [&](unsigned char ch) { return !isSpace(ch); }).base(), value.end());
    return value;
}

nlohmann::json rectJson(const Rect& rect) {
    return nlohmann::json{
        {"x", rect.x},
        {"y", rect.y},
        {"width", rect.width},
        {"height", rect.height},
    };
}

bool validRawWindowRenderToken(const std::string& token) {
    if (token.empty() || token.size() > 128)
        return false;

    return std::ranges::all_of(token, [](unsigned char ch) {
        return std::isalnum(ch) != 0 || ch == '-' || ch == '_' || ch == '.';
    });
}

std::string stripHyprctlCommandPrefix(std::string args, std::string_view command) {
    args = trimCopy(std::move(args));
    if (args == command)
        return {};
    if (args.starts_with(command) && args.size() > command.size() && std::isspace(static_cast<unsigned char>(args[command.size()])) != 0)
        return trimCopy(args.substr(command.size() + 1));
    return args;
}

std::vector<std::string> splitCommaTokens(const std::string& value) {
    std::vector<std::string> tokens;
    std::string              current;
    std::istringstream       stream(value);
    while (std::getline(stream, current, ','))
        tokens.push_back(trimCopy(current));
    return tokens;
}

std::string joinTokens(const std::vector<std::string>& tokens, std::size_t beginIndex) {
    std::ostringstream out;
    for (std::size_t i = beginIndex; i < tokens.size(); ++i) {
        if (i != beginIndex)
            out << ',';
        out << tokens[i];
    }
    return out.str();
}

double normalizedGestureDelta(const IPointer::SSwipeUpdateEvent& event, eTrackpadGestureDirection direction, float deltaScale, bool invertVertical) {
    const double baseDelta = direction == TRACKPAD_GESTURE_DIR_HORIZONTAL ? -static_cast<double>(event.delta.x) : -static_cast<double>(event.delta.y);
    const double scaled = baseDelta * static_cast<double>(deltaScale);
    return invertVertical ? -scaled : scaled;
}

class CHymissionTrackpadGesture final : public ITrackpadGesture {
  public:
    CHymissionTrackpadGesture(GestureDispatcherKind dispatcher, OverviewController::ScopeOverride scope, bool recommand, eTrackpadGestureDirection direction,
                              float deltaScale)
        : m_dispatcher(dispatcher), m_scope(scope), m_recommand(recommand), m_direction(direction), m_deltaScale(deltaScale) {
    }

    void begin(const STrackpadGestureBegin& e) override {
        if (sessionLocked())
            return;
        m_inputGeneration = inputGeneration;
        m_tracking = false;
        if (!g_controller || !e.swipe ||
            !g_controller->beginTrackpadGesture(m_dispatcher == GestureDispatcherKind::Open, m_scope, m_recommand, m_direction, *e.swipe, m_deltaScale))
            return;

        m_tracking = true;
    }

    void update(const STrackpadGestureUpdate& e) override {
        if (sessionLocked() || m_inputGeneration != inputGeneration)
            return;
        if (!m_tracking || !g_controller || !e.swipe)
            return;

        g_controller->updateTrackpadGesture(*e.swipe);
    }

    void end(const STrackpadGestureEnd& e) override {
        if (sessionLocked() || m_inputGeneration != inputGeneration)
            return;
        if (!m_tracking || !g_controller)
            return;

        m_tracking = false;
        g_controller->endTrackpadGesture(e.swipe ? e.swipe->cancelled : true);
    }

  private:
    std::size_t                       m_inputGeneration = 0;
    GestureDispatcherKind             m_dispatcher;
    OverviewController::ScopeOverride m_scope = OverviewController::ScopeOverride::Default;
    bool                              m_recommand = false;
    eTrackpadGestureDirection         m_direction = TRACKPAD_GESTURE_DIR_VERTICAL;
    float                             m_deltaScale = 1.0F;
    bool                              m_tracking = false;
};

class CHymissionStageTrackpadGesture final : public ITrackpadGesture {
  public:
    explicit CHymissionStageTrackpadGesture(float scale) : m_scale(scale) {}
    void begin(const STrackpadGestureBegin& e) override {
        if (sessionLocked())
            return;
        m_inputGeneration = inputGeneration;
        m_tracking = e.swipe && StageController::beginVisibilityGesture();
    }
    void update(const STrackpadGestureUpdate& e) override {
        if (sessionLocked() || m_inputGeneration != inputGeneration)
            return;
        if (m_tracking && e.swipe)
            StageController::updateVisibilityGesture(e.swipe->delta.x * m_scale);
    }
    void end(const STrackpadGestureEnd& e) override {
        if (sessionLocked() || m_inputGeneration != inputGeneration)
            return;
        if (m_tracking)
            StageController::endVisibilityGesture(!e.swipe || e.swipe->cancelled);
        m_tracking = false;
    }
  private:
    std::size_t m_inputGeneration = 0;
    float m_scale = 1;
    bool m_tracking = false;
};

class CHymissionWorkspaceTrackpadGesture final : public ITrackpadGesture {
  public:
    CHymissionWorkspaceTrackpadGesture(eTrackpadGestureDirection direction, float)
        : m_direction(direction) {
    }

    void begin(const STrackpadGestureBegin& e) override {
        if (sessionLocked())
            return;
        m_inputGeneration = inputGeneration;
        m_mode = Mode::Native;

        if (!g_controller || !e.swipe) {
            m_nativeGesture.begin(e);
            return;
        }

        if (g_controller->blocksWorkspaceSwitchInOverviewForGestures()) {
            m_mode = Mode::Blocked;
            return;
        }

        if (g_controller->allowsWorkspaceSwitchInOverviewForGestures()) {
            const auto configuredDirection = e.direction != TRACKPAD_GESTURE_DIR_NONE ? e.direction : m_direction;
            if (!g_controller->beginOverviewWorkspaceSwipeGesture(configuredDirection))
                return;

            ITrackpadGesture::begin(e);
            m_mode = Mode::Overview;
            g_controller->updateOverviewWorkspaceSwipeGesture(distance(e));
            return;
        }

        if (StageController::beginTrackpadWorkspaceSwipe()) {
            ITrackpadGesture::begin(e);
            m_mode = Mode::Stage;
            // Hyprland delivers this same event to update() immediately after
            // begin(). Its begin direction is UP/DOWN, whereas update uses the
            // configured VERTICAL axis. distance(UP) reverses the sign, so
            // consuming it here would double-count and lock a fast upward
            // swipe in the opposite direction before the signed update arrives.
            return;
        }
        m_nativeGesture.begin(e);
    }

    void update(const STrackpadGestureUpdate& e) override {
        if (sessionLocked() || m_inputGeneration != inputGeneration)
            return;
        if (m_mode == Mode::Blocked || !e.swipe)
            return;

        if (m_mode == Mode::Overview) {
            if (g_controller)
                g_controller->updateOverviewWorkspaceSwipeGesture(distance(e));
            return;
        }

        if (m_mode == Mode::Stage) {
            StageController::updateTrackpadWorkspaceSwipe(distance(e));
            return;
        }
        m_nativeGesture.update(e);
    }

    void end(const STrackpadGestureEnd& e) override {
        if (sessionLocked() || m_inputGeneration != inputGeneration)
            return;
        if (m_mode == Mode::Blocked)
            return;

        if (m_mode == Mode::Overview) {
            if (g_controller)
                g_controller->endOverviewWorkspaceSwipeGesture(e.swipe ? e.swipe->cancelled : true);
            return;
        }

        if (m_mode == Mode::Stage) {
            StageController::endTrackpadWorkspaceSwipe(e.swipe ? e.swipe->cancelled : true);
            return;
        }
        m_nativeGesture.end(e);
    }

    bool isDirectionSensitive() override {
        return true;
    }

  private:
    std::size_t m_inputGeneration = 0;
    enum class Mode {
        Native,
        Overview,
        Stage,
        Blocked,
    };

    CWorkspaceSwipeGesture   m_nativeGesture;
    eTrackpadGestureDirection m_direction = TRACKPAD_GESTURE_DIR_HORIZONTAL;
    Mode                      m_mode = Mode::Native;
};

class CHymissionScrollTrackpadGesture final : public ITrackpadGesture {
  public:
    CHymissionScrollTrackpadGesture(HymissionScrollMode mode, eTrackpadGestureDirection direction, float)
        : m_mode(mode), m_direction(direction) {
    }

    void begin(const STrackpadGestureBegin& e) override {
        if (sessionLocked())
            return;
        m_inputGeneration = inputGeneration;
        m_tracking = false;

        const auto gestureDirection = e.direction != TRACKPAD_GESTURE_DIR_NONE ? e.direction : m_direction;
        if (g_controller && e.swipe && g_controller->beginScrollGesture(m_mode, gestureDirection, *e.swipe, e.scale)) {
            m_tracking = true;
            return;
        }
    }

    void update(const STrackpadGestureUpdate& e) override {
        if (sessionLocked() || m_inputGeneration != inputGeneration)
            return;
        if (m_tracking) {
            if (g_controller && e.swipe)
                g_controller->updateScrollGesture(*e.swipe);
            return;
        }
    }

    void end(const STrackpadGestureEnd& e) override {
        if (sessionLocked() || m_inputGeneration != inputGeneration)
            return;
        if (m_tracking) {
            m_tracking = false;
            if (g_controller)
                g_controller->endScrollGesture(e.swipe ? e.swipe->cancelled : true);
            return;
        }
    }

    bool isDirectionSensitive() override {
        return true;
    }

  private:
    std::size_t m_inputGeneration = 0;
    HymissionScrollMode      m_mode = HymissionScrollMode::Layout;
    eTrackpadGestureDirection m_direction = TRACKPAD_GESTURE_DIR_HORIZONTAL;
    bool                     m_tracking = false;
};

template <typename T>
bool containsHandle(const std::vector<T>& values, const T& value) {
    return std::ranges::find(values, value) != values.end();
}

bool rectApproxEqual(const Rect& lhs, const Rect& rhs, double epsilon) {
    return std::abs(lhs.x - rhs.x) <= epsilon && std::abs(lhs.y - rhs.y) <= epsilon && std::abs(lhs.width - rhs.width) <= epsilon &&
        std::abs(lhs.height - rhs.height) <= epsilon;
}

bool rectContainsPoint(const Rect& rect, double x, double y) {
    return x >= rect.x && y >= rect.y && x <= rect.x + rect.width && y <= rect.y + rect.height;
}

double rectCenterDistanceSquared(const Rect& rect, double x, double y) {
    const double dx = rect.centerX() - x;
    const double dy = rect.centerY() - y;
    return dx * dx + dy * dy;
}

std::optional<Vector2D> visiblePointForRectOnMonitor(const Rect& windowRect, const PHLMONITOR& monitor) {
    if (!monitor)
        return std::nullopt;

    const Rect monitorRect = makeRect(monitor->m_position.x, monitor->m_position.y, monitor->m_size.x, monitor->m_size.y);
    const double left = std::max(windowRect.x, monitorRect.x);
    const double top = std::max(windowRect.y, monitorRect.y);
    const double right = std::min(windowRect.x + windowRect.width, monitorRect.x + monitorRect.width);
    const double bottom = std::min(windowRect.y + windowRect.height, monitorRect.y + monitorRect.height);
    if (right <= left || bottom <= top)
        return std::nullopt;

    return Vector2D((left + right) * 0.5, (top + bottom) * 0.5);
}

std::optional<Vector2D> expectedSurfaceSizeForUV(const PHLWINDOW& window, const SP<CWLSurfaceResource>& surface, const PHLMONITOR& monitor, bool main) {
    if (!surface || !monitor)
        return std::nullopt;

    const bool canUseWindow = window && main;
    const bool windowSizeMisalign = canUseWindow && window->backend().reportedSize() != window->wlSurface()->resource()->m_current.size;

    if (surface->m_current.viewport.hasDestination)
        return (surface->m_current.viewport.destination * monitor->m_scale).round();

    if (surface->m_current.viewport.hasSource)
        return (surface->m_current.viewport.source.size() * monitor->m_scale).round();

    if (!canUseWindow)
        return (surface->m_current.size * monitor->m_scale).round();

    if (windowSizeMisalign)
        return (surface->m_current.size * monitor->m_scale).round();

    if (canUseWindow)
        return (window->backend().reportedSize() * monitor->m_scale).round();

    return std::nullopt;
}

void focusWindowCompat(const PHLWINDOW& window, bool raw = false, Desktop::eFocusReason reason = Desktop::FOCUS_REASON_OTHER) {
    if (!window)
        return;

    if (raw) {
        Desktop::focusState()->rawWindowFocus(window, reason);
        return;
    }

    Desktop::focusState()->fullWindowFocus(window, reason);
}

CSurfacePassElement::SRenderData* surfaceRenderDataMutable(void* surfacePassThisptr) {
    if (!surfacePassThisptr)
        return nullptr;

    auto* passElement = reinterpret_cast<IPassElement*>(surfacePassThisptr);
    if (passElement->type() != EK_SURFACE)
        return nullptr;

    return &reinterpret_cast<CSurfacePassElement*>(surfacePassThisptr)->m_data;
}

CBox hkSurfaceTexBox(void* surfacePassThisptr) {
    if (!g_controller)
        return {};

    return g_controller->surfaceTexBoxHook(surfacePassThisptr);
}

std::optional<CBox> hkSurfaceBoundingBox(void* surfacePassThisptr, Render::CRenderContext& ctx) {
    RenderContextScope contextScope{ctx};
    if (!g_controller)
        return {};

    return g_controller->surfaceBoundingBoxHook(surfacePassThisptr);
}

CRegion hkSurfaceOpaqueRegion(void* surfacePassThisptr, Render::CRenderContext& ctx) {
    RenderContextScope contextScope{ctx};
    if (!g_controller)
        return {};

    return g_controller->surfaceOpaqueRegionHook(surfacePassThisptr);
}

CRegion hkSurfaceVisibleRegion(void* surfacePassThisptr, Render::CRenderContext& ctx, bool& cancel) {
    RenderContextScope contextScope{ctx};
    if (!g_controller)
        return {};

    return g_controller->surfaceVisibleRegionHook(surfacePassThisptr, cancel);
}

void hkBorderDraw(void* borderDecorationThisptr, Render::CRenderContext& ctx, PHLMONITOR monitor, const float& alpha, const Render::SWindowRenderPresentation& presentation) {
    RenderContextScope contextScope{ctx};
    if (!g_controller)
        return;

    g_controller->borderDrawHook(borderDecorationThisptr, monitor, alpha, presentation);
}

void hkCustomShadow(Render::GL::CHyprGLRenderer* renderer, Render::CRenderContext& ctx, const CBox& box, Math::SCornerRadii round, float power, int range,
                    const Config::CGradientValueData& color, float alpha, const Render::SWindowRenderPresentation& presentation) {
    RenderContextScope contextScope{ctx};
    if (g_controller)
        g_controller->customShadowHook(renderer, box, round, power, range, color, alpha, presentation);
}

void hkShadowDraw(void* shadowDecorationThisptr, Render::CRenderContext& ctx, PHLMONITOR monitor, const float& alpha, const Render::SWindowRenderPresentation& presentation) {
    RenderContextScope contextScope{ctx};
    if (!g_controller)
        return;

    g_controller->shadowDrawHook(shadowDecorationThisptr, monitor, alpha, presentation);
}

void hkGroupBarDraw(void* groupBarDecorationThisptr, Render::CRenderContext& ctx, PHLMONITOR monitor, const float& alpha, const Render::SWindowRenderPresentation& presentation) {
    RenderContextScope contextScope{ctx};
    if (!g_controller)
        return;

    g_controller->groupBarDrawHook(groupBarDecorationThisptr, monitor, alpha, presentation);
}

void hkCalculateUVForSurface(void* rendererThisptr, Render::CRenderContext& ctx, PHLWINDOW window, SP<CWLSurfaceResource> surface, PHLMONITOR monitor, bool main, const Vector2D& projSize,
                             const Vector2D& projSizeUnscaled, bool fixMisalignedFSV1) {
    RenderContextScope contextScope{ctx};
    if (!g_controller)
        return;

    (void)rendererThisptr;
    g_controller->calculateUVForSurfaceHook(window, std::move(surface), monitor, main, projSize, projSizeUnscaled, fixMisalignedFSV1);
}

void hkRendererDrawElement(void* rendererThisptr, Render::CRenderContext& ctx, WP<IPassElement> element, const CRegion& damage) {
    RenderContextScope contextScope{ctx};
    if (!g_controller)
        return;

    g_controller->rendererDrawElementHook(rendererThisptr, element, damage);
}

bool hkSaveOverviewMirror(Render::GL::CHyprOpenGLImpl* gl, Render::CRenderContext& ctx, const CBox& box) {
    return g_controller->saveOverviewMirrorHook(gl, ctx, box);
}

void hkCaptureOverviewMonitor(Screenshare::CScreenshareFrame* frame, Render::CRenderContext& ctx) {
    g_controller->captureOverviewMonitorHook(frame, ctx);
}

std::vector<UP<IPassElement>> hkSurfaceDraw(void* surfacePassThisptr, Render::CRenderContext& ctx) {
    RenderContextScope contextScope{ctx};
    if (!g_controller)
        return {};

    return g_controller->surfaceDrawHook(surfacePassThisptr);
}

bool hkSurfaceNeedsLiveBlur(void* surfacePassThisptr, Render::CRenderContext& ctx) {
    RenderContextScope contextScope{ctx};
    if (!g_controller)
        return false;

    return g_controller->surfaceNeedsLiveBlurHook(surfacePassThisptr);
}

bool hkSurfaceNeedsPrecomputeBlur(void* surfacePassThisptr, Render::CRenderContext& ctx) {
    RenderContextScope contextScope{ctx};
    if (!g_controller)
        return false;

    return g_controller->surfaceNeedsPrecomputeBlurHook(surfacePassThisptr);
}

bool hkShouldRenderWindow(const Desktop::View::CWindowPresentation* presentation, PHLMONITOR monitor) {
    if (!g_controller)
        return false;

    return g_controller->shouldRenderWindowHook(presentation, monitor);
}

Render::SWindowRenderPresentation hkEffectiveAlpha(const Desktop::View::CWindowPresentation* presentation, Render::eSceneMode mode) {
    return g_controller ? g_controller->effectiveAlphaHook(presentation, mode) : Render::SWindowRenderPresentation{};
}

// renderLayer is protected; a subclass re-exposes it for the thunk type check.
struct OverviewRendererMembers : Render::IHyprRenderer {
    using Render::IHyprRenderer::renderLayer;
};

void hkRenderLayer(Render::IHyprRenderer* rendererThisptr, Render::CRenderContext& ctx, PHLLS layer, PHLMONITOR monitor, const Time::steady_tp& now, bool popups, bool lockscreen,
                   bool workspaceScene) {
    RenderContextScope contextScope{ctx};
    if (!g_controller)
        return;

    g_controller->renderLayerHook(rendererThisptr, layer, monitor, now, popups, lockscreen, workspaceScene);
}

void hkWorkspaceSwipeBegin(void* gestureThisptr, const ITrackpadGesture::STrackpadGestureBegin& e) {
    if (!g_controller)
        return;

    g_controller->workspaceSwipeBeginHook(gestureThisptr, e);
}

void hkWorkspaceSwipeUpdate(void* gestureThisptr, const ITrackpadGesture::STrackpadGestureUpdate& e) {
    if (!g_controller)
        return;

    g_controller->workspaceSwipeUpdateHook(gestureThisptr, e);
}

void hkWorkspaceSwipeEnd(void* gestureThisptr, const ITrackpadGesture::STrackpadGestureEnd& e) {
    if (!g_controller)
        return;

    g_controller->workspaceSwipeEndHook(gestureThisptr, e);
}

bool hkUnifiedWorkspaceSwipeBegin(void* gestureThisptr, PHLMONITOR monitor) {
    return g_controller && g_controller->unifiedWorkspaceSwipeBeginHook(gestureThisptr, monitor);
}

void hkUnifiedWorkspaceSwipeUpdate(void* gestureThisptr, double delta) {
    if (!g_controller)
        return;

    g_controller->unifiedWorkspaceSwipeUpdateHook(gestureThisptr, delta);
}

void hkUnifiedWorkspaceSwipeEnd(void* gestureThisptr) {
    if (!g_controller)
        return;

    g_controller->unifiedWorkspaceSwipeEndHook(gestureThisptr);
}

void hkScrollMoveGestureBegin(void* gestureThisptr, const ITrackpadGesture::STrackpadGestureBegin& e) {
    if (!g_controller)
        return;

    g_controller->scrollMoveGestureBeginHook(gestureThisptr, e);
}

void hkScrollMoveGestureUpdate(void* gestureThisptr, const ITrackpadGesture::STrackpadGestureUpdate& e) {
    if (!g_controller)
        return;

    g_controller->scrollMoveGestureUpdateHook(gestureThisptr, e);
}

void hkScrollMoveGestureEnd(void* gestureThisptr, const ITrackpadGesture::STrackpadGestureEnd& e) {
    if (!g_controller)
        return;

    g_controller->scrollMoveGestureEndHook(gestureThisptr, e);
}

using ScrollFocusFn = void (*)(Layout::Tiled::CScrollingAlgorithm*, SP<Layout::ITarget>, Layout::Tiled::CScrollingAlgorithm::eInputMode);
ScrollFocusFn scrollFocusOriginal = nullptr;

void hkScrollFocus(Layout::Tiled::CScrollingAlgorithm* algorithm, SP<Layout::ITarget> target, Layout::Tiled::CScrollingAlgorithm::eInputMode input) {
    if (g_controller &&
        g_controller->suppressScrollGestureHardFitForAlgorithm(algorithm, input == Layout::Tiled::CScrollingAlgorithm::INPUT_MODE_HARD))
        return;
    if (scrollFocusOriginal)
        scrollFocusOriginal(algorithm, std::move(target), input);
}

} // namespace

OverviewController::OverviewController(HANDLE handle) : m_handle(handle) {
    g_controller = this;
}

void OverviewController::releaseCloseCursorOverride() {
    if (!m_closeCursorOverride)
        return;
    // CURSOR_OVERRIDE_UNKNOWN has no other user in Hyprland; the plugin owns it.
    if (Pointer::Cursor::overrideController())
        Pointer::Cursor::overrideController()->unsetOverride(Pointer::Cursor::CURSOR_OVERRIDE_UNKNOWN);
    m_closeCursorOverride = false;
}

OverviewController::~OverviewController() {
    releaseCloseCursorOverride();
    // Cancel deferred callbacks first: none may run once the plugin unloads.
    m_idleTasks.clear();
    m_tilesRebuild.reset();
    clearStripWindowDragState();
    cancelAndClearTimer(m_hiddenStripProxyRefreshTimer);
    cancelAndClearTimer(m_stripRefreshTimer);
    cancelAndClearTimer(m_externalRawWindowRenderTimer);
    stopSearchInput();
    setDamageTrackingOverride(false);
    destroyGaussianBlurPipeline();
    clearToggleSwitchReleasePollTimer();
    clearPickLabelPrefixState();
    clearRegisteredTrackpadGestures();
    clearPostCloseForcedFocus();
    clearPostCloseDispatcher();
    restoreWorkspaceNameOverrides();

    setFullscreenRenderOverride(false);
    restoreOverviewRenderState();
    restoreWorkspaceTransitionRenderState();
    setInputFollowMouseOverride(false);
    setScrollingFollowFocusOverride(false);
    setAnimationsEnabledOverride(false);
    restoreWrappedDispatchers();
    deactivateHooks();
    if (m_workspaceSwipeBeginFunctionHook)
        m_workspaceSwipeBeginFunctionHook->unhook();
    if (m_workspaceSwipeUpdateFunctionHook)
        m_workspaceSwipeUpdateFunctionHook->unhook();
    if (m_workspaceSwipeEndFunctionHook)
        m_workspaceSwipeEndFunctionHook->unhook();
    if (m_unifiedWorkspaceSwipeBeginFunctionHook)
        m_unifiedWorkspaceSwipeBeginFunctionHook->unhook();
    if (m_unifiedWorkspaceSwipeUpdateFunctionHook)
        m_unifiedWorkspaceSwipeUpdateFunctionHook->unhook();
    if (m_unifiedWorkspaceSwipeEndFunctionHook)
        m_unifiedWorkspaceSwipeEndFunctionHook->unhook();
    if (m_scrollMoveGestureBeginFunctionHook)
        m_scrollMoveGestureBeginFunctionHook->unhook();
    if (m_scrollMoveGestureUpdateFunctionHook)
        m_scrollMoveGestureUpdateFunctionHook->unhook();
    if (m_scrollMoveGestureEndFunctionHook)
        m_scrollMoveGestureEndFunctionHook->unhook();

    // Drop protected copies before detaching the export hook.
    if (!m_protectedOverviewMirrors.empty() && Render::GL::gl()) {
        Render::GL::gl()->makeEGLCurrent();
        for (const auto& ref : m_protectedOverviewMirrors) {
            if (const auto monitor = ref.lock()) {
                monitor->resources()->releaseMirrorFB();
                Monitor::Damage::monitor(monitor);
            }
        }
    }

    releaseAllHooks();
    decorationGradientOriginal = nullptr;
    g_controller = nullptr;
}

bool OverviewController::initialize() {
    if (!installHooks())
        return false;

    // Resolve before input/render callbacks: an executable upgrade later in
    // this session must not trigger another filesystem-based symbol lookup.
    m_stripRenderWindow = findFunction("renderWindow", "IHyprRenderer::renderWindow");
    if (!m_stripRenderWindow)
        debugLog("[hymission] failed to resolve IHyprRenderer::renderWindow for strip snapshots");

    auto& events = Event::bus()->m_events;

    m_scanoutPreChecksListener = events.render.preChecks.listen([this](PHLMONITOR monitor) {
        if ((isVisible() || m_deactivatePending) && ownsMonitor(monitor))
            monitor->m_solitaryClient.reset();
    });
    m_renderStageListener = events.render.stage.listen([this](Event::SRenderStageEvent event) {
        if (event.context) {
            RenderContextScope scope{event.context->get()};
            renderStage(event.stage);
        } else
            renderStage(event.stage);
    });
    m_mouseMoveListener = events.input.mouse.move.listen([this](const Vector2D&, Event::SCallbackInfo&) {
        if (sessionLocked())
            return;
        handleMouseMove();
    });
    m_mouseButtonListener = events.input.mouse.button.listen([this](const IPointer::SButtonEvent& event, Event::SCallbackInfo& info) {
        if (sessionLocked())
            return;
        // Copy the signal payload immediately; forwarding the raw listener arg
        // has produced corrupted button/state values on current Hyprland builds.
        const auto copiedEvent = event;
        if (copiedEvent.button >= BTN_LEFT && copiedEvent.button <= BTN_TASK && copiedEvent.state == WL_POINTER_BUTTON_STATE_RELEASED) {
            const bool owned = m_consumedMouseButtons.erase(copiedEvent.button) != 0;
            if (!owned) {
                // Keep the existing fallback for a press whose button code was
                // unusable, provided Hyprland has no native press to release.
                if (!isVisible() || (copiedEvent.button == BTN_LEFT && m_primaryButtonPressed && !Input::mgr()->hasHeldButtons()))
                    info.cancelled |= handleMouseButton(copiedEvent);
                return;
            }

            handleMouseButton(copiedEvent);
            // The bus event does not identify the pointer. A native press on
            // another pointer may share this button code, so let Hyprland
            // match the release whenever it is tracking any held button.
            if (!Input::mgr()->hasHeldButtons())
                info.cancelled = true;
            return;
        }
        if (handleMouseButton(copiedEvent)) {
            if (copiedEvent.state == WL_POINTER_BUTTON_STATE_PRESSED)
                m_consumedMouseButtons.insert(copiedEvent.button);
            info.cancelled = true;
        }
    });
    m_mouseAxisListener = events.input.mouse.axis.listen([this](const IPointer::SAxisEvent& event, Event::SCallbackInfo& info) {
        if (sessionLocked())
            return;
        if (handleMouseAxis(event))
            info.cancelled = true;
    });
    m_touchDownListener = events.input.touch.down.listen([this](const ITouch::SDownEvent& event, Event::SCallbackInfo& info) {
        if (sessionLocked())
            return;
        if (handleTouchDown(event))
            info.cancelled = true;
    });
    m_touchMotionListener = events.input.touch.motion.listen([this](const ITouch::SMotionEvent& event, Event::SCallbackInfo& info) {
        if (sessionLocked())
            return;
        if (handleTouchMotion(event))
            info.cancelled = true;
    });
    m_touchUpListener = events.input.touch.up.listen([this](const ITouch::SUpEvent& event, Event::SCallbackInfo& info) {
        if (sessionLocked())
            return;
        if (handleTouchUp(event))
            info.cancelled = true;
    });
    m_touchCancelListener = events.input.touch.cancel.listen([this](const ITouch::SCancelEvent& event, Event::SCallbackInfo& info) {
        if (sessionLocked())
            return;
        if (handleTouchUp(ITouch::SUpEvent{.timeMs = event.timeMs, .touchID = event.touchID}, true))
            info.cancelled = true;
    });
    if (SessionLock::mgr()) {
        m_sessionLockListener = SessionLock::mgr()->m_events.lock.listen([this] { handleSessionLock(); });
        m_sessionUnlockListener = SessionLock::mgr()->m_events.unlock.listen([this] {
            if (isVisible())
                scheduleVisibleStateRebuild();
        });
    }
    m_keyboardListener = events.input.keyboard.key.listen([this](const IKeyboard::SKeyEvent& event, Event::SCallbackInfo& info) {
        if (sessionLocked())
            return;
        handleKeyboard(event, info);
    });
    m_windowOpenListener = events.window.open.listen([this](PHLWINDOW window) {
        clearWindowClosePending(window);
        handleWindowSetChange(window, WindowSetChangeKind::Open);
    });
    m_windowDestroyListener = events.window.destroy.listen([this](const PHLWINDOWREF& windowRef) {
        const auto window = windowRef.lock();
        clearWindowClosePending(window);
        if (!window)
            return;
        pruneWindowActivationHistory(window);
        handleWindowSetChange(window, WindowSetChangeKind::General, true);
    });
    m_windowCloseListener = events.window.close.listen([this](PHLWINDOW window) {
        if (m_draggedWindowIndex && *m_draggedWindowIndex<m_state.windows.size() && m_state.windows[*m_draggedWindowIndex].window==window)
            clearStripWindowDragState();
        if (isVisible() && window) {
            markWindowClosePending(window);
            // Check coverage before unmap clears the workspace and teardown falls back to the snapshot.
            std::erase_if(m_fullscreenAlphaBackups, [&](const FullscreenAlphaBackup& backup) {
                if (backup.window != window)
                    return false;
                const bool hasMappedWorkspace = window->mapped() && window->m_workspace;
                return shouldDropFullscreenAlphaBackupOnClose(backup.wasCovered, hasMappedWorkspace, hasMappedWorkspace && coveredByFullscreen(window));
            });
        }
        pruneWindowActivationHistory(window);
        handleWindowSetChange(window, WindowSetChangeKind::General, true);
    });
    m_windowActiveListener = events.window.active.listen([this](PHLWINDOW window, Desktop::eFocusReason) {
        recordWindowActivation(window);
        // Main overview slots remain frozen on focus (FB7). The strip is a
        // desktop mirror: focus may resize a scrolling column or move its camera.
        if (isVisible() && workspaceStripEnabled(m_state)) {
            m_stripSnapshotsDirty = true;
            scheduleWorkspaceStripSnapshotRefresh();
        }
    });
    m_windowMoveWorkspaceListener =
        events.window.moveToWorkspace.listen([this](PHLWINDOW window, PHLWORKSPACE) { handleWindowSetChange(window, WindowSetChangeKind::MoveToWorkspace); });
    m_workspaceActiveListener = events.workspace.active.listen([this](PHLWORKSPACE workspace) { handleWorkspaceChange(workspace); });
    m_specialWorkspaceActiveListener = events.workspace.specialActive.listen([this](PHLWORKSPACE, PHLMONITOR monitor) {
        if (isVisible() && m_state.collectionPolicy.includeSpecial && ownsMonitor(monitor))
            scheduleVisibleStateRebuild();
    });
    m_monitorRemovedListener = events.monitor.removed.listen([this](PHLMONITOR monitor) { handleMonitorChange(monitor); });
    m_monitorFocusedListener = events.monitor.focused.listen([this](PHLMONITOR) {
        if (isVisible() && shouldHandleInput())
            updateHoveredFromPointer(false, false, false, false, "monitor-focused");
    });
    m_configReloadedListener = events.config.reloaded.listen([this] {
        configCommands.reset();
        warnAboutDeprecatedExpansionConfig();
        warnAboutVimLabels();
        replaceNativeWorkspaceGestures("config-reloaded");
        if (isVisible())
            scheduleVisibleStateRebuild();
    });

    warnAboutVimLabels();
    replaceNativeWorkspaceGestures("initialize");

    return true;
}

void OverviewController::pruneWindowActivationHistory(const PHLWINDOW& removedWindow) {
    if (removedWindow)
        m_windowMruSerials.erase(removedWindow);

    std::erase_if(m_windowMruSerials, [](const auto& entry) { return !entry.first || !entry.first->mapped(); });
}

void OverviewController::recordWindowActivation(const PHLWINDOW& window, bool allowWhileVisible) {
    if (!window || !window->mapped() || window->isHidden())
        return;

    if (!allowWhileVisible && isVisible())
        return;

    pruneWindowActivationHistory();
    m_windowMruSerials[window] = m_nextWindowMruSerial++;
}

bool OverviewController::shouldUseRecentWindowOrdering(const State& state) const {
    // A switch session cycles this order, so the previous window must come next
    // even when the plain overview keeps windows in stable workspace order.
    return !state.collectionPolicy.onlyActiveWorkspace &&
        (multiWorkspaceSortRecentFirstEnabled() || m_toggleOpeningSwitchSession || m_toggleSwitchSessionActive);
}

SP<IKeyboard> OverviewController::inputKeyboardWithState() const {
    for (const auto& candidate : Input::mgr()->m_keyboards) {
        if (candidate && candidate->m_active && candidate->m_xkbState)
            return candidate;
    }

    for (const auto& candidate : Input::mgr()->m_keyboards) {
        if (candidate && candidate->m_xkbState)
            return candidate;
    }

    return {};
}

bool OverviewController::switchReleaseKeyHeld() const {
    if (sessionLocked())
        return false;

    if (!toggleSwitchModeEnabled())
        return false;

    const auto releaseKey = switchReleaseKeyConfig();
    if (releaseKey.empty())
        return false;

    if (const auto modifierMask = switchReleaseModifierMask(releaseKey))
        return anyKeyboardWithState([modifierMask](const auto& keyboard) { return (static_cast<uint32_t>(keyboard->getModifiers()) & *modifierMask) != 0; });

    if (const auto configuredKeycode = parseSwitchReleaseKeycode(releaseKey))
        return anyKeyboardWithState([configuredKeycode](const auto& keyboard) { return keyboard->getPressed(*configuredKeycode); });

    const xkb_keysym_t configuredKeysym = keysymFromConfiguredSwitchReleaseKey(releaseKey);
    return anyKeyboardWithState([configuredKeysym](const auto& keyboard) { return keyboardHasPressedKeysym(keyboard, configuredKeysym); });
}

bool OverviewController::isSwitchReleaseEvent(const IKeyboard::SKeyEvent& event, const SP<IKeyboard>& keyboard) const {
    const auto releaseKey = switchReleaseKeyConfig();
    if (!keyboard || !keyboard->m_xkbState || releaseKey.empty())
        return false;

    if (const auto modifierMask = switchReleaseModifierMask(releaseKey)) {
        return !switchReleaseKeyHeld();
    }

    if (const auto configuredKeycode = parseSwitchReleaseKeycode(releaseKey))
        return event.keycode + 8 == *configuredKeycode;

    const xkb_keysym_t configuredKeysym = keysymFromConfiguredSwitchReleaseKey(releaseKey);
    if (configuredKeysym == XKB_KEY_NoSymbol)
        return false;

    const xkb_keysym_t eventKeysym = xkb_state_key_get_one_sym(keyboard->m_xkbState, event.keycode + 8);
    if (eventKeysym == configuredKeysym)
        return true;

    xkb_keymap* const keymap = xkb_state_get_keymap(keyboard->m_xkbState);
    if (!keymap)
        return false;

    const xkb_keycode_t eventKeycode = event.keycode + 8;
    for (int level = 0; level < 8; ++level) {
        const int count = xkb_keymap_key_get_syms_by_level(keymap, eventKeycode, 0, level, nullptr);
        if (count <= 0)
            break;

        const xkb_keysym_t* levelSyms = nullptr;
        const int            resolvedCount = xkb_keymap_key_get_syms_by_level(keymap, eventKeycode, 0, level, &levelSyms);
        for (int index = 0; index < resolvedCount; ++index) {
            if (levelSyms[index] == configuredKeysym)
                return true;
        }
    }

    return false;
}

void OverviewController::updateToggleSwitchSessionReleaseTracking(const char* source) {
    if (sessionLocked())
        return;

    if (!m_toggleSwitchSessionActive || m_beginCloseInProgress || m_state.phase == Phase::Inactive || m_state.phase == Phase::Closing ||
        m_state.phase == Phase::ClosingSettle)
        return;

    const bool releaseKeyHeld = switchReleaseKeyHeld();
    if (!m_toggleSwitchReleaseArmed) {
        if (!releaseKeyHeld)
            return;

        m_toggleSwitchReleaseArmed = true;
        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] toggle switch release armed source=" << (source ? source : "?") << " key=" << switchReleaseKeyConfig();
            debugLog(out.str());
        }
        return;
    }

    if (releaseKeyHeld)
        return;

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] toggle switch release poll close source=" << (source ? source : "?") << " key=" << switchReleaseKeyConfig();
        debugLog(out.str());
    }
    beginClose(CloseMode::ActivateSelection);
}

void OverviewController::scheduleToggleSwitchReleasePoll() {
    if (sessionLocked())
        return;

    if (!EventLoop::mgr())
        return;

    if (!m_toggleSwitchReleasePollTimer) {
        m_toggleSwitchReleasePollTimer = makeShared<EventLoop::CEventLoopTimer>(
            TOGGLE_SWITCH_RELEASE_POLL_INTERVAL,
            [this](SP<EventLoop::CEventLoopTimer> self, void*) {
                if (sessionLocked()) {
                    self->updateTimeout(std::nullopt);
                    return;
                }
                updateToggleSwitchSessionReleaseTracking("poll");

                if (!m_toggleSwitchSessionActive || m_beginCloseInProgress || m_state.phase == Phase::Inactive || m_state.phase == Phase::Closing ||
                    m_state.phase == Phase::ClosingSettle) {
                    self->updateTimeout(std::nullopt);
                    return;
                }

                self->updateTimeout(TOGGLE_SWITCH_RELEASE_POLL_INTERVAL);
            },
            nullptr);
        EventLoop::mgr()->addTimer(m_toggleSwitchReleasePollTimer);
        return;
    }

    m_toggleSwitchReleasePollTimer->updateTimeout(TOGGLE_SWITCH_RELEASE_POLL_INTERVAL);
}

void OverviewController::clearToggleSwitchReleasePollTimer() {
    if (!m_toggleSwitchReleasePollTimer)
        return;

    m_toggleSwitchReleasePollTimer->cancel();
    if (EventLoop::mgr())
        EventLoop::mgr()->removeTimer(m_toggleSwitchReleasePollTimer);
    m_toggleSwitchReleasePollTimer.reset();
}

void OverviewController::clearToggleSwitchSession() {
    m_toggleSwitchSessionActive = false;
    m_toggleSwitchReleaseArmed = false;
    clearToggleSwitchReleasePollTimer();
}

SDispatchResult OverviewController::open(const std::string& args) {
    if (!m_initError.empty())
        return {.success = false, .error = m_initError};
    if (sessionLocked())
        return {};

    std::string error;
    const auto requestedScope = parseScopeOverride(args, error);
    if (!requestedScope)
        return {.success = false, .error = error};

    const auto monitor = ::State::monitorState()->query().vec(Pointer::mgr()->position()).run();
    if (!monitor) {
        return {.success = false, .error = "no monitor under cursor"};
    }

    if ((m_state.phase == Phase::Opening || m_state.phase == Phase::Active) && *requestedScope == m_state.collectionPolicy.requestedScope)
        return {};

    beginOpen(monitor, *requestedScope);
    return {};
}

bool OverviewController::allowsWorkspaceSwitchInOverviewForGestures() const {
    return allowsWorkspaceSwitchInOverview();
}

bool OverviewController::blocksWorkspaceSwitchInOverviewForGestures() const {
    return shouldBlockWorkspaceSwitchInOverview();
}

SDispatchResult OverviewController::close() {
    clearStripWindowDragState();
    if (sessionLocked())
        return {};

    if (m_state.phase == Phase::Inactive || m_state.phase == Phase::Closing || m_state.phase == Phase::ClosingSettle)
        return {};

    if (m_workspaceTransition.active)
        clearOverviewWorkspaceTransition();

    beginClose();
    return {};
}

SDispatchResult OverviewController::toggle(const std::string& args) {
    if (!m_initError.empty())
        return {.success = false, .error = m_initError};
    if (sessionLocked())
        return {};

    const auto toggleArguments = parseToggleArguments(args);
    if (!toggleArguments)
        return {.success = false, .error = "invalid toggle argument: " + args};

    const int cycleStep = toggleArguments->direction == ToggleDirection::Reverse ? -1 : 1;

    if (m_state.phase == Phase::Inactive || m_state.phase == Phase::Closing || m_state.phase == Phase::ClosingSettle) {
        const bool activateSwitchSession = toggleSwitchModeEnabled();
        m_toggleOpeningSwitchSession = activateSwitchSession;
        const auto result = open(toggleArguments->scope);
        m_toggleOpeningSwitchSession = false;
        if (!result.success)
            return result;

        if (activateSwitchSession && isVisible()) {
            m_toggleSwitchSessionActive = true;
            m_toggleSwitchReleaseArmed = switchReleaseKeyHeld();
            scheduleToggleSwitchReleasePoll();
            if (debugLogsEnabled()) {
                std::ostringstream out;
                out << "[hymission] toggle switch arm autoNext=" << (switchToggleAutoNextEnabled() ? 1 : 0) << " releaseKey=" << switchReleaseKeyConfig()
                    << " releaseArmed=" << (m_toggleSwitchReleaseArmed ? 1 : 0);
                debugLog(out.str());
            }
            if (switchToggleAutoNextEnabled())
                (void)moveSelectionCircular(cycleStep, cycleStep < 0 ? "toggle-switch-open-reverse" : "toggle-switch-open");
        }

        return result;
    }

    if (m_toggleSwitchSessionActive) {
        scheduleToggleSwitchReleasePoll();
        if (debugLogsEnabled())
            debugLog(cycleStep < 0 ? "[hymission] toggle switch reverse cycle" : "[hymission] toggle switch cycle");
        (void)moveSelectionCircular(cycleStep, cycleStep < 0 ? "toggle-switch-cycle-reverse" : "toggle-switch-cycle");
        return {};
    }

    return close();
}

SDispatchResult OverviewController::fullscreen(const std::string& args) {
    return runHookedDispatcher(PostCloseDispatcher::Fullscreen, args);
}

SDispatchResult OverviewController::debugCurrentLayout() const {
    const auto monitor = ::State::monitorState()->query().vec(Pointer::mgr()->position()).run();
    if (!monitor) {
        return {.success = false, .error = "no monitor under cursor"};
    }

    const State preview = buildState(monitor, ScopeOverride::Default);
    if (preview.windows.empty()) {
        notify(collectionSummary(monitor), CHyprColor(1.0, 0.7, 0.2, 1.0), 5000);
        return {};
    }

    std::ostringstream summary;
    summary << "[hymission] " << preview.windows.size() << " previews";

    const auto limit = std::min<std::size_t>(preview.windows.size(), 3);
    for (std::size_t index = 0; index < limit; ++index) {
        const auto& rect = preview.windows[index].slot.target;
        summary << " | #" << index << ' ' << static_cast<int>(rect.x) << ',' << static_cast<int>(rect.y) << ' ' << static_cast<int>(rect.width) << 'x'
                << static_cast<int>(rect.height);
    }

    notify(summary.str(), CHyprColor(0.3, 0.9, 1.0, 1.0), 4000);
    return {};
}

std::string OverviewController::overviewStateJson() const {
    const auto phaseName = [this]() {
        switch (m_state.phase) {
            case Phase::Inactive:
                return "inactive";
            case Phase::Opening:
                return "opening";
            case Phase::Active:
                return "active";
            case Phase::ClosingSettle:
                return "closing_settle";
            case Phase::Closing:
                return "closing";
        }
        return "unknown";
    };

    nlohmann::json root{
        {"version", 1},
        {"active", isVisible()},
        {"phase", phaseName()},
        {"relayout_active", m_state.relayoutActive},
        {"relayout_progress", m_state.relayoutProgress},
        {"transient_window_count", m_state.transientClosingWindows.size()},
        {"gesture", {{"active", m_gestureSession.active}, {"opening", m_gestureSession.opening},
                     {"signed_progress", m_gestureSession.signedProgress}, {"hidden_gap", m_gestureSession.hiddenGapProgress}}},
        {"visualProgress", visualProgress()},
        {"initError", m_initError},
        {"groupedWindowsPolicy", groupedWindowsPolicy() == GroupedWindowsPolicy::Collapsed ? "collapsed" : "expanded"},
        {"windows", nlohmann::json::array()},
    };

    if (!isVisible())
        return dumpStateJson(root) + "\n";

    root["window_layout_scope"]=m_state.collectionPolicy.onlyActiveWorkspace?"workspace":"all";
    root["tile_groups"]=nlohmann::json::array();
    root["strip"]=nlohmann::json::array();
    if (auto* tiles=TilesController::get();tiles && workspaceScoped()) for (const auto& mon:m_state.participatingMonitors) for (const auto& view:tiles->views(mon)) {
        root["tile_groups"].push_back({{"monitor",mon->m_name},{"tile_id",view.id},{"focused",view.focused && Desktop::focusState()->monitor()==mon},{"geometry",rectJson({view.allocation.x,view.allocation.y,view.allocation.w,view.allocation.h})}});
    }
    for (const auto& entry:m_state.stripEntries) root["strip"].push_back({{"monitor",entry.monitor?entry.monitor->m_name:""},{"tile_id",entry.tileId},{"workspace",entry.workspaceId},{"active",entry.active},{"focused_tile",entry.groupFocused},{"geometry",rectJson(entry.rect)}});
    std::size_t zIndex = 0;
    for (const auto& managed : m_state.windows) {
        if (!managed.window)
            continue;

        const Rect content = currentPreviewRect(managed);
        if (content.width <= 0.0 || content.height <= 0.0)
            continue;

        const Rect selection = overviewBorderOuterRectForWindow(managed.window, content);
        nlohmann::json item{
            {"address", overviewWindowAddress(managed.window)},
            {"title", managed.window->metadata().title()},
            {"class", managed.window->metadata().appID()},
            {"contentGeometry", rectJson(content)},
            {"animationFromGeometry",rectJson(managed.stageOpeningGlobal.value_or(managed.naturalGlobal))},
            {"animationToGeometry",rectJson(managed.targetGlobal)},
            {"exitGeometry",rectJson(managed.exitGlobal)},
            {"workspaceAlpha",managed.window->m_workspace?managed.window->m_workspace->m_alpha->value():1.F},
            {"selectionGeometry", rectJson(selection)},
            {"zIndex", zIndex++},
        };

        if (managed.targetMonitor)
            item["monitor"] = managed.targetMonitor->m_name;
        if (auto* tiles=TilesController::get()) item["tile_id"]=tiles->preferredTile(managed.window->m_workspace,managed.targetMonitor);
        item["stageOpeningReveal"] = managed.stageOpeningEndpoint.has_value();
        item["stageClosingReveal"] = managed.stageClosingEndpoint.has_value();
        if (const auto frame = stageTransitionFrame(managed.window, managed.targetMonitor)) {
            item["stageTransitionClip"] = rectJson(frame->clip);
            item["stageTransitionViewport"] = rectJson(frame->viewport.box);
            item["stageTransitionEdges"] = {frame->viewport.left, frame->viewport.right, frame->viewport.top, frame->viewport.bottom};
            item["stageTransitionSharedDecorations"] = frame->viewport.revealDecorations;
        }
        if (managed.group) {
            item["groupSize"] = managed.group->size();
            item["groupCurrentIndex"] = managed.group->getCurrentIdx();
            item["groupCollapsed"] = managed.collapsedGroup;
        }
        if (managed.dragOnly)
            item["dragOnly"] = true;

        root["windows"].push_back(std::move(item));
    }

    return dumpStateJson(root) + "\n";
}

std::string OverviewController::handleRawWindowRenderCommand(const std::string& args) {
    std::istringstream stream(stripHyprctlCommandPrefix(args, "hymission-raw-window-render"));
    std::string        action;
    std::string        token;
    stream >> action >> token;

    action = trimCopy(action);
    token = trimCopy(token);

    if ((action != "begin" && action != "end") || !validRawWindowRenderToken(token))
        return "error: usage: begin|end <token>\n";

    if (action == "begin") {
        if (m_externalRawWindowRenderDepth > 0 && m_externalRawWindowRenderToken != token)
            return "error: raw window render already active\n";

        m_externalRawWindowRenderToken = token;
        ++m_externalRawWindowRenderDepth;
        armOrRescheduleTimer(m_externalRawWindowRenderTimer, RAW_WINDOW_RENDER_TIMEOUT, [this](SP<EventLoop::CEventLoopTimer>, void*) {
            clearRawWindowRender();
        });
        return "ok\n";
    }

    if (m_externalRawWindowRenderDepth == 0 || m_externalRawWindowRenderToken != token)
        return "error: raw window render token mismatch\n";

    --m_externalRawWindowRenderDepth;
    if (m_externalRawWindowRenderDepth == 0)
        clearRawWindowRender();

    return "ok\n";
}

void OverviewController::clearRawWindowRender() {
    m_externalRawWindowRenderDepth = 0;
    m_externalRawWindowRenderToken.clear();
    cancelAndClearTimer(m_externalRawWindowRenderTimer);
    if (isVisible())
        damageOwnedMonitors();
}

bool OverviewController::rawWindowRenderActive() const {
    return m_externalRawWindowRenderDepth > 0;
}

bool OverviewController::nativeWindowRenderActive() const {
    // Hooks remain installed until the render pass has finished. Once closing
    // reaches desktop geometry, every hook must agree to use native rendering.
    return rawWindowRenderActive() || m_deactivatePending || StageController::renderingPreview();
}

std::string OverviewController::handleCaptureInputCommand(const std::string& args) {
    std::istringstream stream(stripHyprctlCommandPrefix(args, "hymission-capture-input"));
    std::string        action;
    std::string        token;
    stream >> action >> token;

    action = trimCopy(action);
    token = trimCopy(token);

    if ((action != "begin" && action != "end") || !validRawWindowRenderToken(token))
        return "error: usage: begin|end <token>\n";

    if (action == "begin") {
        if (captureInputSuppressed() && m_externalCaptureInputToken != token)
            return "error: capture input suppression already active\n";

        m_externalCaptureInputToken = token;
        m_externalCaptureInputSuppressUntil = std::chrono::steady_clock::now() + CAPTURE_INPUT_SUPPRESS_TIMEOUT;
        clearStripWindowDragState();
        m_primaryButtonPressed = false;
        m_closeButtonPressLatched = false;
        return "ok\n";
    }

    if (m_externalCaptureInputToken == token || !captureInputSuppressed()) {
        m_externalCaptureInputToken.clear();
        m_externalCaptureInputSuppressUntil = {};
        clearStripWindowDragState();
        m_primaryButtonPressed = false;
        m_closeButtonPressLatched = false;
        return "ok\n";
    }

    return "error: capture input suppression token mismatch\n";
}

bool OverviewController::captureInputSuppressed() const {
    return !m_externalCaptureInputToken.empty() && std::chrono::steady_clock::now() < m_externalCaptureInputSuppressUntil;
}

void OverviewController::renderStage(eRenderStage stage) {
    if (stage == RENDER_BEGIN) {
        const auto monitor = renderContext().m_data.pMonitor.lock();
        m_protectedOverviewRenderMonitor = overviewHasProtectedContent(monitor) ? monitor : PHLMONITOR{};
    }

    if (sessionLocked())
        return;

    // Workspace export filters native surfaces itself. Keep our cached
    // thumbnails and drag composites out of that scene.
    if (renderContext().m_renderingCapture || m_stripSnapshotRenderDepth > 0)
        return;

    if (nativeWindowRenderActive())
        return;

    if (!isVisible())
        return;

    const auto monitor = renderContext().m_data.pMonitor.lock();
    if (!monitor || !ownsMonitor(monitor))
        return;

    if (!m_workspaceTransition.active && (m_state.phase == Phase::Opening || m_state.phase == Phase::Active) &&
        std::any_of(m_state.windows.begin(), m_state.windows.end(), [](const ManagedWindow& managed) { return managed.window && isWindowFadingOut(managed.window); })) {
        scheduleVisibleStateRebuild();
    }

    setFullscreenRenderOverride(true);
    expandRenderDamageToFullMonitor(monitor);

    if (stage == RENDER_POST_WALLPAPER) {
        updateDropAnimation();
        updateGroupDragSettlement();
        updateOverviewWorkspaceTransition();
        updateAnimation();
        if (m_deactivatePending) {
            // POST_WALLPAPER precedes window collection. Restore visibility and
            // fullscreen occlusion before the first native window pass, while
            // leaving hook removal and input cleanup to deferred deactivate().
            restoreOverviewRenderState();
            setFullscreenRenderOverride(false);
            return;
        }
        latchDraggedPreviewRenderFrame();
        flushQueuedSelectionRetargetDuringOverview();
        flushQueuedRealFocusDuringOverview();
        renderBackdrop();
    } else if (stage == RENDER_POST_WINDOWS) {
        scheduleHiddenStripLayerProxyRefresh();
        if (m_deactivatePending) {
            if (debugLogsEnabled())
                debugLog("[hymission] post-windows queue deferred deactivate");
            scheduleDeactivate();
            return;
        }

        renderContext().m_pass.add(makeUnique<OverviewOverlayPassElement>(this, monitor));
        if (shouldContinuouslyRefreshWorkspaceStripSnapshots()) {
            if (getConfigInt(m_handle, "plugin:hymission:workspace_strip_refresh_ms", 500) <= 0) {
                cancelAndClearTimer(m_stripRefreshTimer);
                m_stripSnapshotsDirty = true;
                scheduleWorkspaceStripSnapshotRefresh();
            } else if (!m_stripRefreshTimer) {
                armWorkspaceStripRefreshTimer();
            }
        } else {
            cancelAndClearTimer(m_stripRefreshTimer);
        }
        if ((isAnimating() || m_state.phase == Phase::ClosingSettle || m_state.relayoutActive || m_postOpenRefreshFrames > 0 || m_dropAnimation ||
             (m_draggedWindowIndex && (std::abs(draggedPreviewScale() - m_draggedWindowTargetScale) > 0.001 ||
                                       (m_groupDragSession && m_groupDragSession->settling)))) &&
            !m_deactivatePending) {
            damageOwnedMonitors();
            if (m_postOpenRefreshFrames > 0)
                --m_postOpenRefreshFrames;
        }
    }
}

void OverviewController::handleMouseMove() {
    if (sessionLocked())
        return;

    if (m_restoreScrollingFollowFocusAfterScrollMouseMove && !m_scrollGestureSession.active) {
        if (debugLogsEnabled())
            debugLog("[hymission] restore scrolling:follow_focus after scroll mouse move");
        m_restoreScrollingFollowFocusAfterScrollMouseMove = false;
        setScrollingFollowFocusOverride(false);
    }

    if (m_postCloseForcedFocusLatched && !isVisible()) {
        if (m_ignorePostCloseMouseMoveCount > 0) {
            --m_ignorePostCloseMouseMoveCount;
            return;
        }

        clearPostCloseForcedFocus();
        if (m_restoreInputFollowMouseAfterPostClose) {
            setInputFollowMouseOverride(false);
            m_restoreInputFollowMouseAfterPostClose = false;
        }
    }

    if (!shouldHandleInput())
        return;

    if (m_pressedWindowIndex || m_draggedWindowIndex) {
        updateHoveredFromPointer(false, false, false, false, "mouse-move-drag");

        const Vector2D pointer = Input::mgr()->getMouseCoordsInternal();
        if (!m_draggedWindowIndex && m_pressedWindowIndex && *m_pressedWindowIndex < m_state.windows.size()) {
            const double distance = std::hypot(pointer.x - m_pressedWindowPointer.x, pointer.y - m_pressedWindowPointer.y);
            if (distance >= 14.0) {
                if (auto* tiles=TilesController::get();tiles && !tiles->acquire(TilesController::Owner::OverviewDrag)) return;
                const auto& managed = m_state.windows[*m_pressedWindowIndex];
                const Rect  rect = currentPreviewRect(managed);
                m_dropAnimation.reset();
                if (managed.group && managed.group->size() > 1) {
                    beginGroupDrag(*m_pressedWindowIndex, pointer);
                } else {
                    m_draggedWindowIndex = m_pressedWindowIndex;
                    m_draggedWindowPointerOffset = Vector2D{pointer.x - rect.x, pointer.y - rect.y};
                    m_draggedWindowScaleFrom = 1.0;
                    m_draggedWindowTargetScale = DRAG_PREVIEW_SCALE;
                    m_draggedWindowStart = std::chrono::steady_clock::now();
                    m_dragDimStripIndex = m_state.hoveredStripIndex;
                    m_dragDimStart = m_dragDimStripIndex ? m_draggedWindowStart : std::chrono::steady_clock::time_point{};
                    captureDraggedWindowTexture();
                }
            }
        }

        damageOwnedMonitors();
        return;
    }

    updateHoveredFromPointer(true, true, true, true, "mouse-move");
}

void OverviewController::beginGroupDrag(std::size_t windowIndex, const Vector2D& pointer) {
    if (windowIndex >= m_state.windows.size())
        return;

    const ManagedWindow base = m_state.windows[windowIndex];
    if (!base.window || !base.group || base.group->size() < 2)
        return;

    GroupDragSession session;
    session.group = base.group;
    session.members = base.group->windows();
    session.sourceRects.reserve(session.members.size());
    const Rect baseRect = currentPreviewRect(base);
    session.grabRatioX = baseRect.width > 0.0 ? std::clamp((pointer.x - baseRect.x) / baseRect.width, 0.0, 1.0) : 0.5;
    session.grabRatioY = baseRect.height > 0.0 ? std::clamp((pointer.y - baseRect.y) / baseRect.height, 0.0, 1.0) : 0.5;

    for (std::size_t memberIndex = 0; memberIndex < session.members.size(); ++memberIndex) {
        const auto member = session.members[memberIndex].lock();
        if (!member)
            continue;
        if (member == base.window)
            session.frontMember = memberIndex;

        auto it = std::find_if(m_state.windows.begin(), m_state.windows.end(), [&](const ManagedWindow& managed) { return managed.window == member; });
        if (it != m_state.windows.end()) {
            session.sourceRects.push_back(currentPreviewRect(*it));
            continue;
        }

        ManagedWindow injected = base;
        injected.window = member;
        injected.title = member->metadata().title();
        injected.naturalGlobal = baseRect;
        injected.exitGlobal = baseRect;
        injected.relayoutFromGlobal = baseRect;
        injected.targetGlobal = baseRect;
        injected.previewAlphaWithoutActive = overviewPreviewAlphaForWindow(member, true, true);
        injected.isFloating = member->isFloating();
        injected.isPinned = static_cast<bool>(member->m_state & Desktop::View::WINDOW_STATE_PINNED);
        injected.collapsedGroup = false;
        injected.dragOnly = true;
        m_state.windows.push_back(std::move(injected));
        session.sourceRects.push_back(baseRect);
        session.injectedCollapsedMembers = true;
    }

    if (session.sourceRects.size() != session.members.size()) {
        rebuildVisibleState(base.window, true);
        return;
    }

    m_groupDragSession = std::move(session);
    m_draggedWindowIndex = windowIndex;
    m_draggedWindowPointerOffset = Vector2D{pointer.x - baseRect.x, pointer.y - baseRect.y};
    m_draggedWindowScaleFrom = 1.0;
    m_draggedWindowTargetScale = DRAG_PREVIEW_SCALE;
    m_draggedWindowStart = std::chrono::steady_clock::now();
    m_dragDimStripIndex = m_state.hoveredStripIndex;
    m_dragDimStart = m_dragDimStripIndex ? m_draggedWindowStart : std::chrono::steady_clock::time_point{};
    m_draggedWindowFramebuffer.reset();
    m_draggedWindowTexture.reset();
    m_draggedWindowCompositeCapture = false;
}

bool OverviewController::handleMouseButton(const IPointer::SButtonEvent& event) {
    if (sessionLocked())
        return false;

    if (m_postCloseForcedFocusLatched && !isVisible()) {
        clearPostCloseForcedFocus();
        if (m_restoreInputFollowMouseAfterPostClose) {
            setInputFollowMouseOverride(false);
            m_restoreInputFollowMouseAfterPostClose = false;
        }
    }

    if (!shouldHandleInput())
        return false;

    if (m_groupDragSession && m_groupDragSession->settling)
        return true;

    if (m_state.phase == Phase::Closing)
        return true;

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] mouse button event state=" << static_cast<int>(event.state) << " button=" << event.button;
        debugLog(out.str());
    }

    const auto buttonLooksValid = [&](uint32_t button) {
        return button >= BTN_LEFT && button <= BTN_TASK;
    };

    uint32_t effectiveButton = event.button;
    bool     synthesizedButton = false;
    if (!buttonLooksValid(effectiveButton)) {
        effectiveButton = BTN_LEFT;
        synthesizedButton = true;
    }

    wl_pointer_button_state effectiveState = event.state;
    bool                    synthesizedState = false;
    if (effectiveState != WL_POINTER_BUTTON_STATE_PRESSED && effectiveState != WL_POINTER_BUTTON_STATE_RELEASED) {
        effectiveState = m_primaryButtonPressed ? WL_POINTER_BUTTON_STATE_RELEASED : WL_POINTER_BUTTON_STATE_PRESSED;
        synthesizedState = true;
    } else if (synthesizedButton) {
        // Some Hyprland/plugin ABI combinations are delivering a valid callback
        // but a corrupted button code and an unusable edge indicator. Fall back
        // to a minimal local left-button state machine so strip clicks still
        // produce a press edge followed by a release edge.
        effectiveState = m_primaryButtonPressed ? WL_POINTER_BUTTON_STATE_RELEASED : WL_POINTER_BUTTON_STATE_PRESSED;
        synthesizedState = true;
    }

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] mouse button resolved rawState=" << static_cast<int>(event.state) << " rawButton=" << event.button
            << " effectiveState=" << static_cast<int>(effectiveState) << " effectiveButton=" << effectiveButton
            << " synthesizedButton=" << (synthesizedButton ? 1 : 0) << " synthesizedState=" << (synthesizedState ? 1 : 0)
            << " primaryDownBefore=" << (m_primaryButtonPressed ? 1 : 0);
        debugLog(out.str());
    }

    if (effectiveButton != BTN_LEFT)
        return true;

    if (effectiveState == WL_POINTER_BUTTON_STATE_PRESSED)
        m_primaryButtonPressed = true;
    else if (effectiveState == WL_POINTER_BUTTON_STATE_RELEASED)
        m_primaryButtonPressed = false;

    const auto cachedHoveredStripIndex = m_state.hoveredStripIndex;
    const Vector2D pointerBeforeUpdate = Input::mgr()->getMouseCoordsInternal();
    updateHoveredFromPointer(false, false, false, false, "mouse-button-refresh");
    const auto effectiveHoveredStripIndex = m_state.hoveredStripIndex ? m_state.hoveredStripIndex : cachedHoveredStripIndex;
    const auto effectiveHoveredIndex = m_state.hoveredIndex;

    // Close-button click takes priority over tile selection. Fire on the
    // press edge so quick clicks feel snappy, then swallow the matching
    // release to keep the rest of handleMouseButton from acting on it.
    if (m_state.hoveredCloseIndex && effectiveState == WL_POINTER_BUTTON_STATE_PRESSED) {
        requestCloseHoveredWindow();
        m_closeButtonPressLatched = true;
        return true;
    }
    if (m_closeButtonPressLatched && effectiveState == WL_POINTER_BUTTON_STATE_RELEASED) {
        m_closeButtonPressLatched = false;
        return true;
    }

    if (effectiveState == WL_POINTER_BUTTON_STATE_PRESSED) {
        const auto label = hitTestCollapsedGroupLabel(pointerBeforeUpdate.x, pointerBeforeUpdate.y);
        if (label && switchCollapsedGroupMember(label->first, label->second, "mouse-group-label")) {
            m_groupLabelPressLatched = true;
            return true;
        }
    }
    if (m_groupLabelPressLatched && effectiveState == WL_POINTER_BUTTON_STATE_RELEASED) {
        m_groupLabelPressLatched = false;
        return true;
    }

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] mouse button state=" << static_cast<int>(effectiveState) << " button=" << effectiveButton
            << " ptr=" << vectorToString(pointerBeforeUpdate)
            << " cachedStrip=" << (cachedHoveredStripIndex ? std::to_string(*cachedHoveredStripIndex) : "<null>")
            << " liveStrip=" << (m_state.hoveredStripIndex ? std::to_string(*m_state.hoveredStripIndex) : "<null>")
            << " effectiveStrip=" << (effectiveHoveredStripIndex ? std::to_string(*effectiveHoveredStripIndex) : "<null>")
            << " liveWindow=" << (m_state.hoveredIndex ? std::to_string(*m_state.hoveredIndex) : "<null>")
            << " pressedStrip=" << (m_pressedStripIndex ? std::to_string(*m_pressedStripIndex) : "<null>");
        debugLog(out.str());
    }

    if (effectiveState == WL_POINTER_BUTTON_STATE_RELEASED) {
        if (m_draggedWindowIndex && *m_draggedWindowIndex < m_state.windows.size()) {
            const auto  draggedIndex = *m_draggedWindowIndex;
            const auto  window = m_state.windows[draggedIndex].window;
            const auto  hoveredStripIndex = m_state.hoveredStripIndex;
            const auto  thumbnailDropIndex = hitTestThumbnailDropTarget(pointerBeforeUpdate.x, pointerBeforeUpdate.y, draggedIndex);
            const auto  draggedPreview = window ? draggedPreviewRectFor(window) : std::optional<Rect>{};
            const Rect  dragReturnTarget = currentPreviewRect(m_state.windows[draggedIndex]);
            const double dropDecorationScale = draggedPreviewScale();
            const auto  dropTarget = window ? draggedPreviewTargetFor(window) : std::optional<DragPreviewTarget>{};
            const auto  dropFramebuffer = m_draggedWindowFramebuffer;
            const auto  dropTexture = m_draggedWindowTexture;
            const auto  dropMonitor = m_state.windows[draggedIndex].targetMonitor;
            const bool  groupDrag = m_groupDragSession.has_value();
            double      dropInitialDim = 1.0;
            if (m_dragDimStart != std::chrono::steady_clock::time_point{}) {
                const auto elapsed = std::chrono::steady_clock::now() - m_dragDimStart;
                const double raw = clampUnit(static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()) /
                                             static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(STRIP_DRAG_DIM_DURATION).count()));
                dropInitialDim = raw * raw * (3.0 - 2.0 * raw);
            }
            PHLWORKSPACE targetWorkspace;
            uint64_t targetTile=0;

            if (window && hoveredStripIndex && *hoveredStripIndex < m_state.stripEntries.size()) {
                const auto& entry = m_state.stripEntries[*hoveredStripIndex];
                targetTile=entry.tileId;
                targetWorkspace = entry.workspace ? entry.workspace : workspaceForKey(entry.workspaceId);
                if (!targetWorkspace && entry.monitor && entry.workspaceId != WORKSPACE_INVALID) {
                    const std::string targetName = entry.workspaceName.empty() ? std::to_string(entry.workspaceId) : entry.workspaceName;
                    targetWorkspace = createWorkspaceForKey(entry.workspaceId, entry.monitor->m_id, targetName);
                }
            } else if (window && thumbnailDropIndex && *thumbnailDropIndex < m_state.windows.size()) {
                const auto targetGroup = m_state.windows[*thumbnailDropIndex].slot.rowGroup;
                if (targetGroup < m_state.managedWorkspaces.size())
                    targetWorkspace = m_state.managedWorkspaces[targetGroup];
            } else if (window && workspaceScoped() && !hoveredStripIndex) {
                if (const auto target=tileDesktopDropTarget(window,dropMonitor,pointerBeforeUpdate)) {
                    targetTile=target->id;
                    targetWorkspace=target->workspace;
                }
            }

            if (groupDrag && m_groupDragSession && window) {
                auto& session = *m_groupDragSession;
                session.settleFrom.clear();
                for (const auto& memberRef : session.members) {
                    const auto member = memberRef.lock();
                    session.settleFrom.push_back(member ? draggedPreviewRectFor(member).value_or(Rect{}) : Rect{});
                }
                session.commitDrop = targetWorkspace && window->m_workspace != targetWorkspace && dropTarget.has_value();
                session.targetWorkspace = session.commitDrop ? targetWorkspace : PHLWORKSPACE{};
                session.targetTile=targetTile;
                if (session.commitDrop) {
                    const Rect leadSource = session.sourceRects[session.frontMember];
                    const double targetScale = leadSource.width > 1.0 ? std::clamp(dropTarget->preview.width / leadSource.width, 0.05, DRAG_PREVIEW_SCALE) : 0.2;
                    session.settleTo = stackedGroupPreviewRects(session.sourceRects, session.frontMember, dropTarget->preview.centerX(), dropTarget->preview.centerY(),
                                                                0.5, 0.5, targetScale, 3.0, 12.0);
                } else {
                    session.settleTo = session.sourceRects;
                }
                session.settling = true;
                session.settleStart = std::chrono::steady_clock::now();
                m_pressedWindowIndex.reset();
                m_pressedStripIndex.reset();
                damageOwnedMonitors();
                return true;
            }

            clearStripWindowDragState();

            if (targetWorkspace && window && window->m_workspace != targetWorkspace) {
                const auto sourceWorkspace = window->m_workspace;
                if (draggedPreview)
                    m_dragSettlement = DragSettlement{.window = window, .preview = *draggedPreview};
                if (draggedPreview && dropTarget && dropTexture && dropMonitor) {
                    m_dropAnimation = DropAnimation{
                        .window = window,
                        .monitor = dropMonitor,
                        .framebuffer = dropFramebuffer,
                        .texture = dropTexture,
                        .workspaceId = workspaceKey(targetWorkspace),
                        .from = *draggedPreview,
                        .to = dropTarget->preview,
                        .initialDim = dropInitialDim,
                        .decorationScale = dropDecorationScale,
                        .start = std::chrono::steady_clock::now(),
                    };
                }
                moveWindowToWorkspaceForThumbnailDrop(window, targetWorkspace,targetTile);
                refreshWorkspaceLayoutSnapshot(sourceWorkspace, true);
                refreshWorkspaceLayoutSnapshot(targetWorkspace, true);
                if (Animation::mgr())
                    Animation::mgr()->frameTick();
                rebuildVisibleState(window, true);
            } else if (window && draggedPreview && dropMonitor && dragReturnTarget.width > 0.0 && dragReturnTarget.height > 0.0) {
                m_dropAnimation = DropAnimation{
                    .window = window,
                    .monitor = dropMonitor,
                    .framebuffer = dropFramebuffer,
                    .texture = dropTexture,
                    .workspaceId = window->m_workspace ? workspaceKey(window->m_workspace) : WORKSPACE_INVALID,
                    .from = *draggedPreview,
                    .to = dragReturnTarget,
                    .initialDim = 0.0,
                    .decorationScale = dropDecorationScale,
                    .returning = true,
                    .start = std::chrono::steady_clock::now(),
                };
            }

            damageOwnedMonitors();
            return true;
        }

        if (m_pressedStripIndex && *m_pressedStripIndex < m_state.stripEntries.size()) {
            const auto pressedStripIndex = *m_pressedStripIndex;
            if (debugLogsEnabled()) {
                std::ostringstream out;
                out << "[hymission] mouse release on strip index=" << pressedStripIndex;
                debugLog(out.str());
            }
            clearStripWindowDragState();
            activateStripTarget(pressedStripIndex);
            return true;
        }

        if (m_pressedWindowIndex && *m_pressedWindowIndex < m_state.windows.size()) {
            m_state.selectedIndex = m_pressedWindowIndex;
            clearStripWindowDragState();
            activateSelection();
            return true;
        }

        clearStripWindowDragState();
        return true;
    }

    if (effectiveState != WL_POINTER_BUTTON_STATE_PRESSED)
        return true;

    if (effectiveHoveredStripIndex && *effectiveHoveredStripIndex < m_state.stripEntries.size()) {
        clearStripWindowDragState();
        m_pressedStripIndex = *effectiveHoveredStripIndex;
        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] mouse press captured strip index=" << *m_pressedStripIndex;
            debugLog(out.str());
        }
        damageOwnedMonitors();
        return true;
    }

    if (effectiveHoveredIndex) {
        const auto pressedWindowIndex = m_state.engine == LayoutEngine::Thumbnail ? hitTestPreviewTarget(pointerBeforeUpdate.x, pointerBeforeUpdate.y).value_or(*effectiveHoveredIndex) :
                                                                                     *effectiveHoveredIndex;
        const auto previousSelectedWindow = selectedWindow();
        m_state.selectedIndex = pressedWindowIndex;
        m_state.focusDuringOverview = m_state.windows[pressedWindowIndex].window;
        m_queuedOverviewSelectionTarget.reset();
        m_queuedOverviewSelectionSyncScrollingSpot = false;
        m_queuedOverviewLiveFocusTarget.reset();
        m_queuedOverviewLiveFocusSyncScrollingSpot = false;
        m_pressedWindowIndex = pressedWindowIndex;
        m_pressedWindowPointer = Input::mgr()->getMouseCoordsInternal();
        latchHoverSelectionAnchor(m_pressedWindowPointer);
        updateSelectedWindowLayout(previousSelectedWindow);
        damageOwnedMonitors();
        return true;
    }

    clearStripWindowDragState();
    if (debugLogsEnabled())
        debugLog("[hymission] mouse press fell through to background close");
    beginClose();
    return true;
}

bool OverviewController::handleMouseAxis(const IPointer::SAxisEvent& event) {
    if (sessionLocked())
        return false;

    if (!shouldHandleInput() || event.axis != WL_POINTER_AXIS_VERTICAL_SCROLL || m_draggedWindowIndex)
        return false;

    const auto now = std::chrono::steady_clock::now();
    if (m_lastOverviewScroll != std::chrono::steady_clock::time_point{} && now - m_lastOverviewScroll < std::chrono::milliseconds(90))
        return true;

    const double delta = event.deltaDiscrete != 0 ? static_cast<double>(event.deltaDiscrete) : event.delta;
    if (std::abs(delta) < 0.001)
        return true;

    if (collapsedGroupScrollEnabled()) {
        const Vector2D pointer = Input::mgr()->getMouseCoordsInternal();
        const auto index = hitTestTarget(pointer.x, pointer.y);
        if (index && *index < m_state.windows.size()) {
            const auto& managed = m_state.windows[*index];
            if (managed.collapsedGroup && managed.group && managed.group->size() >= 2) {
                const std::size_t count = managed.group->size();
                const std::size_t current = std::min(managed.group->getCurrentIdx(), count - 1);
                const auto next = chooseCyclicIndex(count, current, delta > 0.0 ? 1 : -1);
                if (next && switchCollapsedGroupMember(*index, *next, "mouse-group-scroll"))
                    m_lastOverviewScroll = now;
                return true;
            }
        }
    }

    if (moveSelectionCircular(delta > 0.0 ? 1 : -1, "mouse-wheel-selection"))
        m_lastOverviewScroll = now;
    return true;
}

void OverviewController::handleKeyboard(const IKeyboard::SKeyEvent& event, Event::SCallbackInfo& info) {
    if (sessionLocked())
        return;

    if (m_draggedWindowIndex && event.keycode==KEY_ESC && event.state==WL_KEYBOARD_KEY_STATE_PRESSED) {
        clearStripWindowDragState();
        m_primaryButtonPressed=false;
        damageOwnedMonitors();
        if (auto* tiles=TilesController::get();tiles && tiles->available()) {
            info.cancelled=true;
            return;
        }
        // With tiles off, continue native Escape handling after cancelling the
        // drag (close overview, or let an active search consume Escape).
    }

    const auto keyboard = inputKeyboardWithState();
    if (!keyboard || !keyboard->m_xkbState)
        return;

    if (m_toggleSwitchSessionActive)
        updateToggleSwitchSessionReleaseTracking("keyboard");

    if (!shouldHandleInput())
        return;

    if (m_groupDragSession && m_groupDragSession->settling) {
        info.cancelled = true;
        return;
    }

    if (m_state.phase == Phase::Closing)
        return;

    if (m_toggleSwitchSessionActive && event.state == WL_KEYBOARD_KEY_STATE_RELEASED && isSwitchReleaseEvent(event, keyboard)) {
        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] toggle switch release close key=" << switchReleaseKeyConfig() << " keycode=" << event.keycode << " modifiers=" << static_cast<uint32_t>(keyboard->getModifiers());
            debugLog(out.str());
        }
        beginClose(CloseMode::ActivateSelection);
        info.cancelled = true;
        return;
    }

    const xkb_keysym_t keysym = xkb_state_key_get_one_sym(keyboard->m_xkbState, event.keycode + 8);
    if (m_searchActive && m_searchInputFd >= 0) {
        const bool focused = ensureSearchInputFocus();
        // ensureSearchInputFocus may stop an expired search. Let this event
        // continue through normal overview handling in that case.
        if (m_searchActive) {
            // Core press records must see releases whose presses were not buffered.
            const bool unpairedRelease = event.state == WL_KEYBOARD_KEY_STATE_RELEASED && !hasBufferedSearchPress(
                m_searchPendingKeys, [&](const auto& key) { return key.event.keycode == event.keycode; },
                [](const auto& key) { return key.event.state == WL_KEYBOARD_KEY_STATE_PRESSED; });
            // Compositor shortcuts are never search text.
            const bool shortcutPress = searchShortcutPress(event.state == WL_KEYBOARD_KEY_STATE_PRESSED, keysym,
                !overviewTextInputAllowed(static_cast<uint32_t>(keyboard->getModifiers()),
                                          static_cast<uint32_t>(Input::HL_MODIFIER_CTRL | Input::HL_MODIFIER_ALT | Input::HL_MODIFIER_META)));
            const auto route = routeSearchKey(
                searchKeyAction(focused, event.state == WL_KEYBOARD_KEY_STATE_PRESSED && keysym == XKB_KEY_Escape, unpairedRelease || shortcutPress),
                [this] {
                    stopSearchInput();
                    rebuildVisibleState({}, true);
                },
                [&] {
                    if (m_searchPendingKeys.size() < 256) {
                        auto* state = keyboard->m_xkbState;
                        m_searchPendingKeys.push_back({event,
                            xkb_state_serialize_mods(state, XKB_STATE_MODS_DEPRESSED),
                            xkb_state_serialize_mods(state, XKB_STATE_MODS_LATCHED),
                            xkb_state_serialize_mods(state, XKB_STATE_MODS_LOCKED),
                            xkb_state_serialize_layout(state, XKB_STATE_LAYOUT_EFFECTIVE)});
                    }
                    info.cancelled = true;
                    if (m_searchFocusTimer)
                        wl_event_source_timer_update(m_searchFocusTimer, SearchFocusWait::RETRY_MS);
                });
            if (route == SearchKeyRoute::Helper)
                return;
            // Resume normal overview handling, including its cancellation of Escape.
        }
    }

    if (event.state != WL_KEYBOARD_KEY_STATE_PRESSED)
        return;

    if (!overviewTextInputAllowed(static_cast<uint32_t>(keyboard->getModifiers()), static_cast<uint32_t>(Input::HL_MODIFIER_CTRL | Input::HL_MODIFIER_ALT | Input::HL_MODIFIER_META))) {
        clearPickLabelPrefixState();
        return;
    }

    if ((pickLabelsEnabled() || vimKeysEnabled()) && (keysym == XKB_KEY_slash || keysym == XKB_KEY_KP_Divide)) {
        if (startSearchInput())
            info.cancelled = true;
        return;
    }

    if (vimKeysEnabled()) {
        std::optional<Direction> direction;
        switch (keysym) {
            case XKB_KEY_h: direction = Direction::Left; break;
            case XKB_KEY_j: direction = Direction::Down; break;
            case XKB_KEY_k: direction = Direction::Up; break;
            case XKB_KEY_l: direction = Direction::Right; break;
            default: break;
        }
        if (direction) {
            clearPickLabelPrefixState();
            moveSelection(*direction);
            info.cancelled = true;
            return;
        }
    }

    if (keysym == XKB_KEY_Tab || keysym == XKB_KEY_ISO_Left_Tab) {
        clearPickLabelPrefixState();
        const bool reverse = keysym == XKB_KEY_ISO_Left_Tab || (keyboard->getModifiers() & Input::HL_MODIFIER_SHIFT);
        (void)moveSelectionCircular(reverse ? -1 : 1, "keyboard-tab");
        info.cancelled = true;
        return;
    }

    if (handlePickLabelKey(keysym, event.keycode)) {
        info.cancelled = true;
        return;
    }

    bool handled = true;
    switch (keysym) {
        case XKB_KEY_Escape:
            beginClose();
            break;
        case XKB_KEY_Return:
        case XKB_KEY_KP_Enter:
            activateSelection();
            break;
        case XKB_KEY_Left:
            moveSelection(Direction::Left);
            break;
        case XKB_KEY_Right:
            moveSelection(Direction::Right);
            break;
        case XKB_KEY_Up:
            moveSelection(Direction::Up);
            break;
        case XKB_KEY_Down:
            moveSelection(Direction::Down);
            break;
        default:
            handled = false;
            break;
    }

    if (handled)
        info.cancelled = true;
}

bool OverviewController::ensureSearchInputFocus() {
    if (sessionLocked()) {
        stopSearchInput();
        return false;
    }

    if (!m_searchActive || m_searchInputPid <= 0)
        return false;

    const auto now = SearchFocusWait::Clock::now();
    m_searchFocusWait.begin(now);
    if (m_searchFocusWait.expired(now)) {
        stopSearchInput();
        if (isVisible() && m_state.phase != Phase::Closing && m_state.phase != Phase::ClosingSettle)
            rebuildVisibleState({}, true);
        notifySearchFailureOnce("[hymission] search input helper timed out waiting for keyboard focus");
        return false;
    }
    if (!Seat::mgr())
        return false;

    for (const auto& layer : Desktop::viewState()->layers()) {
        if (!layer || !layer->mapped() || layer->m_namespace != "hymission-search" || layer->getPID() != m_searchInputPid)
            continue;
        const auto resource = layer->m_layerSurface.lock();
        const auto surface = resource ? resource->m_surface.lock() : nullptr;
        if (!surface)
            continue;
        if (Seat::mgr()->state().keyboardFocus.lock() != surface)
            Desktop::focusState()->rawSurfaceFocus(surface);
        if (Seat::mgr()->state().keyboardFocus.lock() != surface)
            return false;
        for (const auto& key : m_searchPendingKeys) {
            Seat::mgr()->sendKeyboardMods(key.depressed, key.latched, key.locked, key.group);
            Seat::mgr()->sendKeyboardKey(key.event.timeMs, key.event.keycode, key.event.state);
        }
        if (!m_searchPendingKeys.empty()) {
            if (const auto keyboard = inputKeyboardWithState(); keyboard && keyboard->m_xkbState) {
                auto* state = keyboard->m_xkbState;
                Seat::mgr()->sendKeyboardMods(
                    xkb_state_serialize_mods(state, XKB_STATE_MODS_DEPRESSED),
                    xkb_state_serialize_mods(state, XKB_STATE_MODS_LATCHED),
                    xkb_state_serialize_mods(state, XKB_STATE_MODS_LOCKED),
                    xkb_state_serialize_layout(state, XKB_STATE_LAYOUT_EFFECTIVE));
            }
        }
        m_searchPendingKeys.clear();
        m_searchFocusWait.reset();
        return true;
    }
    return false;
}

bool OverviewController::startSearchInput() {
    if (sessionLocked()) {
        stopSearchInput();
        return false;
    }

    if (m_searchActive)
        return true;

    const std::string helper = searchHelperPath();
    if (helper.empty()) {
        notifySearchFailureOnce("[hymission] search input helper not found");
        return false;
    }

    int sockets[2] = {-1, -1};
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sockets) != 0) {
        notifySearchFailureOnce("[hymission] failed to create search input channel");
        return false;
    }

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, sockets[1], 3);
    if (sockets[0] != 3)
        posix_spawn_file_actions_addclose(&actions, sockets[0]);
    if (sockets[1] != 3)
        posix_spawn_file_actions_addclose(&actions, sockets[1]);
    const std::string placement = searchInputPlacement();
    char* argv[] = {const_cast<char*>(helper.c_str()), const_cast<char*>(placement.c_str()), nullptr};
    pid_t pid = -1;
    posix_spawnattr_t attributes;
    const int attrError = posix_spawnattr_init(&attributes);
    int spawnError = attrError;
    if (!spawnError)
        spawnError = configureSearchChildSignals(attributes);
    if (!spawnError)
        spawnError = posix_spawn(&pid, helper.c_str(), &actions, &attributes, argv, environ);
    if (!attrError)
        posix_spawnattr_destroy(&attributes);
    posix_spawn_file_actions_destroy(&actions);
    ::close(sockets[1]);
    if (spawnError != 0) {
        ::close(sockets[0]);
        notifySearchFailureOnce("[hymission] failed to start search input helper");
        return false;
    }

    m_searchInputFd = sockets[0];
    m_searchInputPid = pid;
    m_searchActive = true;
    m_searchFocusWait.reset();
    m_searchFocusWait.begin(SearchFocusWait::Clock::now());
    m_searchPreeditActive = false;
    m_searchQuery.clear();
    m_searchNormalizedQuery.clear();
    clearPickLabelPrefixState();

    auto* loop = Core::compositor() && Core::compositor()->m_wlDisplay ? wl_display_get_event_loop(Core::compositor()->m_wlDisplay) : nullptr;
    if (!loop) {
        stopSearchInput();
        return false;
    }
    m_searchInputSource = wl_event_loop_add_fd(loop, m_searchInputFd, WL_EVENT_READABLE | WL_EVENT_HANGUP | WL_EVENT_ERROR,
        [](int, uint32_t mask, void* data) { return static_cast<OverviewController*>(data)->handleSearchInputFd(mask); }, this);
    if (!m_searchInputSource) {
        stopSearchInput();
        return false;
    }
    m_searchFocusTimer = wl_event_loop_add_timer(loop, [](void* data) {
        auto* controller = static_cast<OverviewController*>(data);
        if (controller->m_searchActive && !controller->ensureSearchInputFocus() && controller->m_searchFocusTimer)
            wl_event_source_timer_update(controller->m_searchFocusTimer, SearchFocusWait::RETRY_MS);
        return 0;
    }, this);
    if (!m_searchFocusTimer) {
        stopSearchInput();
        return false;
    }
    wl_event_source_timer_update(m_searchFocusTimer, SearchFocusWait::RETRY_MS);
    return true;
}

void OverviewController::stopSearchInput(bool clearSearchState) {
    m_searchFocusWait.reset();
    if (m_searchFocusTimer) {
        wl_event_source_remove(m_searchFocusTimer);
        m_searchFocusTimer = nullptr;
    }
    m_searchPendingKeys.clear();
    m_searchPreeditActive = false;
    if (clearSearchState) {
        m_searchActive = false;
        m_searchQuery.clear();
        m_searchNormalizedQuery.clear();
    }
    if (m_searchInputSource) {
        wl_event_source_remove(m_searchInputSource);
        m_searchInputSource = nullptr;
    }
    if (m_searchInputFd >= 0) {
        ::close(m_searchInputFd);
        m_searchInputFd = -1;
    }
    if (m_searchInputPid > 0) {
        auto* loop = Core::compositor() && Core::compositor()->m_wlDisplay ? wl_display_get_event_loop(Core::compositor()->m_wlDisplay) : nullptr;
        m_searchChildReaper.retire(m_searchInputPid, loop);
        m_searchInputPid = -1;
    }
}

int OverviewController::handleSearchInputFd(uint32_t mask) {
    if (sessionLocked()) {
        stopSearchInput();
        return 0;
    }

    if (mask & (WL_EVENT_HANGUP | WL_EVENT_ERROR)) {
        stopSearchInput();
        if (isVisible() && m_state.phase != Phase::Closing && m_state.phase != Phase::ClosingSettle)
            rebuildVisibleState({}, true);
        return 0;
    }

    std::array<char, 65536> packet{};
    const ssize_t size = recv(m_searchInputFd, packet.data(), packet.size(), MSG_DONTWAIT);
    if (size <= 0)
        return 0;

    const std::string_view payload(packet.data() + 1, static_cast<std::size_t>(size - 1));
    switch (packet[0]) {
        case 'R':
            sendSearchResultCount();
            break;
        case 'Q':
            applySearchQuery(std::string(payload));
            break;
        case 'P':
            m_searchPreeditActive = payload == "1";
            break;
        case 'N':
            (void)moveSelectionCircular(payload == "-1" ? -1 : 1, "search-input");
            break;
        case 'A':
            activateSelection();
            break;
        case 'E':
            beginClose();
            break;
        default:
            break;
    }
    return 0;
}

void OverviewController::applySearchQuery(std::string query) {
    if (!m_searchActive || query == m_searchQuery)
        return;
    const auto preferred = selectedWindow();
    m_searchQuery = std::move(query);
    m_searchNormalizedQuery = normalizedSearchText(m_searchQuery);
    if (!m_searchNormalizedQuery.empty()) {
        for (std::size_t windowIndex = 0; windowIndex < m_state.windows.size(); ++windowIndex) {
            const auto& managed = m_state.windows[windowIndex];
            if (!managed.collapsedGroup || !managed.group)
                continue;
            for (std::size_t memberIndex = 0; memberIndex < managed.groupMembers.size(); ++memberIndex) {
                if (windowMatchesActiveSearch(managed.groupMembers[memberIndex].lock())) {
                    switchCollapsedGroupMember(windowIndex, memberIndex, "search-match");
                    break;
                }
            }
        }
    }
    clearSpatialPickCache();
    rebuildVisibleState(preferred, false);
}

void OverviewController::sendSearchResultCount() const {
    if (!m_searchActive || m_searchInputFd < 0)
        return;
    const std::string packet = "C" + std::to_string(m_state.windows.size());
    send(m_searchInputFd, packet.data(), packet.size(), MSG_DONTWAIT | MSG_NOSIGNAL);
    const std::string geometry = "G" + searchInputPlacement();
    send(m_searchInputFd, geometry.data(), geometry.size(), MSG_DONTWAIT | MSG_NOSIGNAL);
}

bool OverviewController::windowMatchesActiveSearch(const PHLWINDOW& window) const {
    return !m_searchActive || m_searchNormalizedQuery.empty() ||
        (window && windowMatchesSearch(window->metadata().title(), window->metadata().appID(), m_searchNormalizedQuery));
}

void OverviewController::notifySearchFailureOnce(const std::string& message) {
    if (m_searchFailureNotified)
        return;
    m_searchFailureNotified = true;
    notify(message, CHyprColor(1.0, 0.2, 0.2, 1.0), 4000);
}

void OverviewController::handleWindowSetChange(PHLWINDOW window, WindowSetChangeKind kind, bool preferDeferredRebuild) {
    if (window && m_postCloseForcedFocusLatched && m_postCloseForcedFocus.lock() == window)
        clearPostCloseForcedFocus();
    if (window && m_pendingLiveFocusWorkspaceChangeTarget.lock() == window)
        m_pendingLiveFocusWorkspaceChangeTarget.reset();
    if (!window) {
        clearPendingWindowGeometryRetry();
        return;
    }

    if (m_groupDragSession && m_groupDragSession->group && m_groupDragSession->group->has(window))
        clearStripWindowDragState();

    if (!isVisible())
        return;

    clearSpatialPickCache();

    if (m_applyingThumbnailNewWindowPlacement && kind == WindowSetChangeKind::MoveToWorkspace)
        return;

    if (kind == WindowSetChangeKind::Open)
        (void)placeNewWindowInHoveredThumbnailWorkspace(window);

    if (kind == WindowSetChangeKind::MoveToWorkspace && static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED)) {
        const auto* managed = managedWindowFor(m_state, window);
        const auto nextMonitor = preferredMonitorForWindow(window, m_state);
        if (managed && windowMatchesOverviewScope(window, m_state, false) && managed->targetMonitor && nextMonitor == managed->targetMonitor) {
            if (debugLogsEnabled()) {
                std::ostringstream out;
                out << "[hymission] ignore pinned workspace-move rebuild target=" << debugWindowLabel(window)
                    << " monitor=" << managed->targetMonitor->m_name;
                if (window->m_workspace)
                    out << " workspace=" << debugWorkspaceLabel(window->m_workspace);
                debugLog(out.str());
            }
            return;
        }
    }

    if (m_applyingWorkspaceTransitionCommit) {
        // The transition target state is precomputed before changeWorkspace().
        // Synchronous window-set events from the commit path, especially pinned
        // windows being reassigned, should not replace that state with a fresh
        // post-commit layout and visibly relayout the overview after the pan.
        if (m_workspaceTransition.active) {
            const auto* targetManaged = managedWindowFor(m_workspaceTransition.targetState, window, true);
            const auto  nextMonitor = preferredMonitorForWindow(window, m_workspaceTransition.targetState);
            if (targetManaged && targetManaged->targetMonitor && (!nextMonitor || nextMonitor == targetManaged->targetMonitor) &&
                windowMatchesOverviewScope(window, m_workspaceTransition.targetState, false)) {
                if (debugLogsEnabled()) {
                    std::ostringstream out;
                    out << "[hymission] ignore transition-commit window-set target=" << debugWindowLabel(window);
                    if (window->m_workspace)
                        out << " workspace=" << debugWorkspaceLabel(window->m_workspace);
                    debugLog(out.str());
                }
                return;
            }
        }

        // Unknown window-set changes still need a rebuild, but defer it until
        // after the commit so we don't clear transition state out from under the
        // caller.
        m_rebuildVisibleStateAfterWorkspaceTransitionCommit = true;
        return;
    }

    const bool shouldDeferRebuild = preferDeferredRebuild || insideRenderLifecycle();

    if (m_workspaceTransition.active) {
        if (shouldDeferRebuild) {
            scheduleVisibleStateRebuild();
        } else {
            clearOverviewWorkspaceTransition();
            rebuildVisibleState();
            updatePendingWindowGeometryRetry(window);
        }
        return;
    }

    if (!shouldAutoCloseFor(window)) {
        if (m_pendingWindowGeometryRetryTarget.lock() == window)
            clearPendingWindowGeometryRetry();
        return;
    }

    if (m_state.phase == Phase::Opening || m_state.phase == Phase::Active) {
        if (shouldDeferRebuild) {
            scheduleVisibleStateRebuild();
        } else {
            rebuildVisibleState();
            updatePendingWindowGeometryRetry(window);
        }
        return;
    }

    if (m_state.phase == Phase::Closing || m_state.phase == Phase::ClosingSettle) {
        clearPendingWindowGeometryRetry();
        beginClose(CloseMode::Abort);
    }
}

bool OverviewController::refreshWorkspaceStripActivity() {
    bool changed = false;
    for (auto& entry : m_state.stripEntries) {
        const bool active = isCurrentActiveWorkspaceStripEntry(entry);
        if (entry.active == active)
            continue;

        entry.active = active;
        changed = true;
    }
    return changed;
}

void OverviewController::handleWorkspaceChange(PHLWORKSPACE workspace) {
    const bool liveFocusWorkspaceChange = matchesPendingLiveFocusWorkspaceChange(workspace);
    const bool stripWorkspaceChange = matchesPendingStripWorkspaceChange(workspace);
    const auto action = resolveOverviewWorkspaceChangeAction(isVisible(), m_applyingWorkspaceTransitionCommit, m_workspaceTransition.active,
                                                             m_beginCloseInProgress || m_state.phase == Phase::Closing || m_state.phase == Phase::ClosingSettle,
                                                             liveFocusWorkspaceChange || stripWorkspaceChange, allowsWorkspaceSwitchInOverview());
    if (action == OverviewWorkspaceChangeAction::Ignore)
        return;

    if (liveFocusWorkspaceChange) {
        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] keep overview open for live focus workspace change";
            if (const auto target = m_pendingLiveFocusWorkspaceChangeTarget.lock())
                out << " target=" << debugWindowLabel(target);
            debugLog(out.str());
        }
        m_pendingLiveFocusWorkspaceChangeTarget.reset();

        if (!m_state.collectionPolicy.onlyActiveWorkspace) {
            const bool stripActivityChanged = refreshWorkspaceStripActivity();
            if (debugLogsEnabled()) {
                std::ostringstream out;
                out << "[hymission] skip overview rebuild for live focus workspace change outside active-workspace scope";
                if (workspace)
                    out << " workspace=" << debugWorkspaceLabel(workspace);
                out << " stripChanged=" << (stripActivityChanged ? 1 : 0);
                debugLog(out.str());
            }

            damageOwnedMonitors();
            return;
        }
    }

    if (stripWorkspaceChange) {
        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] keep overview open for strip workspace change";
            if (const auto target = m_pendingStripWorkspaceChangeTarget.lock())
                out << " target=" << debugWorkspaceLabel(target);
            debugLog(out.str());
        }
        clearPendingStripWorkspaceChange();
    }

    const bool allowExternalTransition =
        action == OverviewWorkspaceChangeAction::Rebuild && !liveFocusWorkspaceChange && !stripWorkspaceChange && !m_workspaceTransition.active;

    if (insideRenderLifecycle()) {
        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] defer workspace change handling until after render action="
                << (action == OverviewWorkspaceChangeAction::Rebuild ? "rebuild" : "abort");
            if (workspace)
                out << " workspace=" << debugWorkspaceLabel(workspace);
            debugLog(out.str());
        }

        scheduleWorkspaceChangeHandling(workspace, action, allowExternalTransition);
        return;
    }

    if (action == OverviewWorkspaceChangeAction::Rebuild) {
        if (allowExternalTransition && beginExternalOverviewWorkspaceTransition(workspace))
            return;

        if (m_workspaceTransition.active)
            clearOverviewWorkspaceTransition();
        rebuildVisibleState();
        return;
    }

    beginClose(CloseMode::Abort);
}

void OverviewController::handleMonitorChange(PHLMONITOR monitor) {
    clearStripWindowDragState();
    if (!isVisible() || !monitor || !m_state.ownerMonitor)
        return;

    clearSpatialPickCache();

    const bool hasRemainingOutput = std::ranges::any_of(m_state.participatingMonitors, [&](const auto& candidate) {
        return candidate && candidate != monitor && candidate->enabled();
    });
    if (!hasRemainingOutput && ownsMonitor(monitor)) {
        // The removed output no longer schedules frames. Finish the abort
        // from idle even when we were already closing.
        m_gestureSession = {};
        m_scrollGestureSession = {};
        m_workspaceSwipeGesture = {};
        clearRelayoutProgressAnimation();
        m_state.closeMode = CloseMode::Abort;
        m_state.pendingExitFocus.reset();
        m_state.phase = Phase::Closing;
        m_deactivatePending = true;
        scheduleDeactivate();
        return;
    }

    if (m_workspaceTransition.active) {
        clearOverviewWorkspaceTransition();
        rebuildVisibleState();
    }

    if (monitor == m_state.ownerMonitor) {
        beginClose(CloseMode::Abort);
        return;
    }

    if (ownsMonitor(monitor))
        rebuildVisibleState();
}

bool OverviewController::shouldRenderWindowHook(const Desktop::View::CWindowPresentation* presentation, const PHLMONITOR& monitor) {
    if (!m_shouldRenderWindowOriginal)
        return false;

    const auto window = presentation->m_window.m_self.lock();

    // Native visibility also admits workspaces whose animations are still
    // settling. They were forced visible for all-workspace previews, but must
    // not reappear at desktop coordinates during the teardown handoff.
    const auto workspace = window ? window->m_workspace : PHLWORKSPACE{};
    const auto workspaceMonitor = workspace ? workspace->m_monitor.lock() : PHLMONITOR{};
    const bool activeWorkspace = workspaceMonitor &&
        (workspaceMonitor->m_activeWorkspace == workspace || workspaceMonitor->m_activeSpecialWorkspace == workspace ||
         (TilesController::get() && TilesController::get()->presented(workspace)));
    if (shouldSuppressOverviewExitWindow(m_deactivatePending, rawWindowRenderActive(), window && static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED),
                                        static_cast<bool>(workspace), activeWorkspace))
        return false;

    if (nativeWindowRenderActive())
        return m_shouldRenderWindowOriginal(presentation, monitor);

    // Leave visibleOn() decisions to Hyprland after window.close marks the window.
    // Native close snapshots check visible() directly and may be captured on
    // preUnmap before window.close.
    if (isWindowClosePending(window))
        return m_shouldRenderWindowOriginal(presentation, monitor);

    // A collapsed group has one overview item even while Hyprland is changing
    // its real current member. Keep every sibling except the item binding out
    // of the normal pass so the old member cannot flash at desktop geometry.
    if (isVisible() && window && monitor && ownsMonitor(monitor)) {
        const auto* collapsed = collapsedOverviewItemFor(window);
        if (collapsed && collapsed->targetMonitor == monitor &&
            shouldSuppressCollapsedGroupMember(reinterpret_cast<std::uintptr_t>(collapsed->group.get()),
                                                reinterpret_cast<std::uintptr_t>(window->grouping().group().get()),
                                                reinterpret_cast<std::uintptr_t>(collapsed->window.get()),
                                                reinterpret_cast<std::uintptr_t>(window.get())))
            return false;
    }

    // Filtered windows are no longer managed overview items, so without this
    // guard Hyprland's normal pass would draw them at desktop geometry.
    if (isVisible() && m_searchActive && !m_searchNormalizedQuery.empty() && window && monitor && ownsMonitor(monitor) &&
        !windowMatchesActiveSearch(window))
        return false;

    // Single-surface windows use an independent texture and must be omitted
    // from the regular pass. Multi-surface windows stay visible long enough to
    // capture their fully composited pixels before the strip covers them.
    if (m_draggedWindowTexture && !m_stripPreviewContext.active && m_draggedWindowIndex &&
        *m_draggedWindowIndex < m_state.windows.size() &&
        m_state.windows[*m_draggedWindowIndex].window == window)
        return false;

    // Keep the real overview window hidden until its retained drag texture has
    // finished shrinking into the destination card. Strip snapshot captures
    // still render it so the two images can cross-fade without a duplicate.
    if (m_dropAnimation && m_dropAnimation->texture && !m_stripPreviewContext.active && m_dropAnimation->window == window)
        return false;

    if (isVisible() && window && monitor && ownsMonitor(monitor) && shouldApplyOverviewTransform(window) && previewMonitorForWindow(window) == monitor) {
        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] shouldRenderWindow override " << debugWindowLabel(window) << " monitor=" << monitor->m_name;
            debugLog(out.str());
        }
        return true;
    }

    if (isVisible() && niriModeEnabled() && window && monitor && ownsMonitor(monitor) && !hasManagedWindow(window) && window->onSpecialWorkspace() &&
        isFloatingOverviewWindow(window)) {
        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] hide niri special floating live window " << debugWindowLabel(window) << " monitor=" << monitor->m_name;
            debugLog(out.str());
        }
        return false;
    }

    return m_shouldRenderWindowOriginal(presentation, monitor);
}

Render::SWindowRenderPresentation OverviewController::effectiveAlphaHook(const Desktop::View::CWindowPresentation* presentation, Render::eSceneMode mode) {
    if (!m_effectiveAlphaOriginal)
        return {};

    auto result = m_effectiveAlphaOriginal(presentation, mode);

    const auto findInState = [&](const State& state) -> const ManagedWindow* {
        const auto it = std::find_if(state.windows.begin(), state.windows.end(),
                                     [&](const ManagedWindow& managed) { return managed.window && &managed.window->presentation() == presentation; });
        return it == state.windows.end() ? nullptr : &*it;
    };

    const ManagedWindow* managed = nullptr;
    if (m_stripPreviewContext.active) {
        managed = findInState(m_stripPreviewContext.state);
    } else if (m_workspaceTransition.active) {
        managed = findInState(m_workspaceTransition.targetState);
        if (!managed)
            managed = findInState(m_workspaceTransition.sourceState);
    }
    if (!managed)
        managed = findInState(m_state);

    if (!managed || !managed->window || isWindowClosePending(managed->window))
        return result;

    const float visibleAlpha = resolveExpandedGroupEffectiveAlpha(result.alphaVisible ? 1.F : 0.F,
        managed->previewAlphaWithoutActive * presentation->alphaValue(Desktop::View::WINDOW_ALPHA_ACTIVE),
        isVisible(), nativeWindowRenderActive(), static_cast<bool>(managed->group), managed->collapsedGroup);
    result.alphaVisible = visibleAlpha > 0.F;
    return result;
}

bool OverviewController::shouldHideLayerSurface(const PHLLS& layer, const PHLMONITOR& monitor) const {
    if (!layer || !monitor || !isVisible() || !workspaceStripEnabled(m_state) || !hideBarsWhenStripShownEnabled() || !ownsMonitor(monitor))
        return false;

    const auto layerMonitor = layer->m_monitor.lock();
    const auto layerResource = layer->m_layerSurface.lock();
    if (!layerMonitor || layerMonitor != monitor || !layerResource || !layer->mapped() || static_cast<bool>(layer->m_flags & Desktop::View::LAYER_FLAG_DEAD))
        return false;

    return layerResource->m_current.exclusive > 0;
}

void OverviewController::renderLayerHook(Render::IHyprRenderer* rendererThisptr, PHLLS layer, PHLMONITOR monitor, const Time::steady_tp& now, bool popups, bool lockscreen,
                                         bool workspaceScene) {
    if (!m_renderLayerOriginal)
        return;

    if (renderContext().m_renderingCapture || nativeWindowRenderActive()) {
        m_renderLayerOriginal(rendererThisptr, renderContext(), layer, monitor, now, popups, lockscreen, workspaceScene);
        return;
    }

    if (!lockscreen && shouldHideLayerSurface(layer, monitor)) {
        if (!hideBarAnimationEffectsEnabled())
            return;
        if (shouldRenderHiddenStripLayerProxy(layer, monitor))
            return;
    }

    m_renderLayerOriginal(rendererThisptr, renderContext(), layer, monitor, now, popups, lockscreen, workspaceScene);
}

double OverviewController::previewDecorationRoundingScale(const PHLMONITOR& monitor) const {
    if (!m_stripPreviewContext.active)
        return 1.0;

    const auto   fbSize = m_stripPreviewContext.framebufferSize;
    const double monitorPixelWidth = std::max(1.0, static_cast<double>(monitor->m_transformedSize.x));
    const double monitorPixelHeight = std::max(1.0, static_cast<double>(monitor->m_transformedSize.y));
    return std::clamp(std::min(fbSize.x / monitorPixelWidth, fbSize.y / monitorPixelHeight), 0.0, 1.0);
}

void OverviewController::renderOverviewBorderForWindow(const PHLWINDOW& window, const PHLMONITOR& monitor, float alpha) const {
    if (!window || !monitor || !Render::renderer())
        return;

    const auto transform = windowTransformFor(window, monitor);
    if (!transform)
        return;

    renderOverviewBorderForRect(window, monitor, transform->targetGlobal, alpha, 1.0, false);
}

void OverviewController::renderOverviewBorderForRect(const PHLWINDOW& window, const PHLMONITOR& monitor, const Rect& previewRect, float alpha,
                                                     double decorationScale, bool immediate) const {
    if (!window || !monitor || !Render::renderer() || (immediate && !Render::GL::gl()))
        return;

    decorationScale = std::max(0.0, decorationScale);
    const double borderSizeLogical = overviewBorderOutsetForWindow(window) * decorationScale;
    const int borderSize = static_cast<int>(std::lround(borderSizeLogical));
    if (borderSize <= 0)
        return;

    if (previewRect.width < 1.0 || previewRect.height < 1.0)
        return;

    CBox borderBox = toBox(rectToMonitorRenderLocal(previewRect, monitor)).round();
    if (borderBox.width < 1 || borderBox.height < 1)
        return;

    const double renderScale = renderScaleForMonitor(monitor);
    const double roundingScale = previewDecorationRoundingScale(monitor);
    const double roundingPower = window->presentation().roundingPower();
    const double correctionOffset = borderSizeLogical * (M_SQRT2 - 1.0) * std::max(2.0 - roundingPower, 0.0);
    const auto radii = window->presentation().rounding();
    const auto innerRounding = clampPreviewRadii(roundPreviewRadii(radii, roundingScale * decorationScale * renderScale), borderBox.size());
    const auto outerRound = outerPreviewRadii(radii, roundingScale * decorationScale, borderSizeLogical - correctionOffset, renderScale);

    std::optional<CAnimatedDecorationGradient::SRenderState> gradient;
    const auto decoration = window->presentation().decoration(DECORATION_BORDER);
    if (!decoration)
        return;
    {
        DecorationGradientScope sample{gradient};
        Render::CRenderPass discarded;
        const auto redirect = Render::renderer()->redirectPass(renderContext(), &discarded);
        const auto presentation = window->presentation().renderPresentation();
        if (m_borderDrawOriginal)
            m_borderDrawOriginal(decoration.get(), renderContext(), monitor, alpha, presentation);
        else
            decoration->draw(renderContext(), monitor, alpha, presentation);
    }
    if (!gradient)
        return;
    CBorderPassElement::SBorderData data;
    data.box = borderBox;
    data.grad1 = gradient->transitioning ? gradient->previous : gradient->current;
    data.grad2 = gradient->current;
    data.hasGrad2 = gradient->transitioning;
    data.lerp = gradient->transitioning ? gradient->progress : 0.F;
    data.a = managedPreviewAlphaFor(window, alpha);
    data.round = innerRounding;
    data.borderSize = borderSize;
    data.outerRound = outerRound;
    data.roundingPower = static_cast<float>(roundingPower);
    data.window = window;

    if (!immediate) {
        renderContext().m_pass.add(makeUnique<CBorderPassElement>(data));
        return;
    }

    const Render::GL::CHyprOpenGLImpl::SBorderRenderData renderData{
        .round = data.round,
        .roundingPower = data.roundingPower,
        .borderSize = data.borderSize,
        .a = data.a,
        .outerRound = data.outerRound,
    };
    if (data.hasGrad2)
        Render::GL::gl()->renderBorder(renderContext(), data.box, data.grad1, data.grad2, data.lerp, renderData);
    else
        Render::GL::gl()->renderBorder(renderContext(), data.box, data.grad1, renderData);
}

void OverviewController::renderOverviewShadowForWindow(const PHLWINDOW& window, const PHLMONITOR& monitor, float alpha) const {
    if (!window || !monitor || !Render::renderer())
        return;

    const auto transform = windowTransformFor(window, monitor);
    if (!transform)
        return;

    renderOverviewShadowForRect(window, monitor, transform->targetGlobal, alpha, 1.0, false);
}

void OverviewController::renderOverviewShadowForRect(const PHLWINDOW& window, const PHLMONITOR& monitor, const Rect& previewRect, float alpha,
                                                     double decorationScale, bool immediate) const {
    if (!window || !monitor || !Render::renderer() || (immediate && !Render::GL::gl()))
        return;

    decorationScale = std::max(0.0, decorationScale);
    if (!windowDecorationsEnabled())
        return;

    static auto PSHADOWS = CConfigValue<Config::INTEGER>("decoration:shadow:enabled");
    if (*PSHADOWS != 1)
        return;

    if (!window->mapped() || isWindowFadingOut(window))
        return;
    if (window->m_ruleApplicator && (!window->m_ruleApplicator->decorate().valueOrDefault() || window->m_ruleApplicator->noShadow().valueOrDefault()))
        return;

    std::optional<CAnimatedDecorationGradient::SRenderState> gradient;
    const auto decoration = dynamicPointerCast<CHyprDropShadowDecoration>(window->presentation().decoration(DECORATION_SHADOW));
    if (!decoration)
        return;
    {
        DecorationGradientScope sample{gradient};
        (void)decoration->canRender(monitor);
    }
    if (!gradient)
        return;
    const auto& realShadowColors = gradient->current.m_colors;
    if (realShadowColors.empty())
        return;
    const CHyprColor shadowColor = realShadowColors.front();
    if (shadowColor == CHyprColor(0, 0, 0, 0))
        return;

    static auto PSHADOWSIZE = CConfigValue<Config::INTEGER>("decoration:shadow:range");
    static auto PSHADOWSCALE = CConfigValue<Config::FLOAT>("decoration:shadow:scale");
    static auto PSHADOWOFFSET = CConfigValue<Config::VEC2>("decoration:shadow:offset");

    const double shadowRange = std::max(0.0, static_cast<double>(*PSHADOWSIZE) * decorationScale);
    if (shadowRange <= 0.0)
        return;

    const double borderSize = std::max(0.0, static_cast<double>(window->presentation().borderSize()) * decorationScale);
    const Rect   shadowRect = inflateRect(previewRect, borderSize + shadowRange, borderSize + shadowRange);
    CBox         shadowBox = toBox(rectToMonitorRenderLocal(shadowRect, monitor)).round();
    const double renderScale = renderScaleForMonitor(monitor);
    const float  shadowScale = static_cast<float>(finiteConfig(*PSHADOWSCALE, 1.0, 0.0, 1.0));
    shadowBox.scaleFromCenter(shadowScale);
    const auto shadowOffset = *PSHADOWOFFSET;
    shadowBox.translate(Vector2D{shadowOffset.x * decorationScale * renderScale, shadowOffset.y * decorationScale * renderScale});

    if (shadowBox.width < 1 || shadowBox.height < 1)
        return;

    const double roundingScale = previewDecorationRoundingScale(monitor);
    const double roundingPower = window->presentation().roundingPower();
    const double correctionOffset = borderSize * (M_SQRT2 - 1.0) * std::max(2.0 - roundingPower, 0.0);
    const auto radii = window->presentation().rounding();
    const auto shadowRound = outerPreviewRadii(radii, roundingScale * decorationScale, borderSize - correctionOffset, renderScale);
    const int renderRange = std::max(1, static_cast<int>(std::lround(shadowRange * renderScale)));

    // Desktop decorations do not disappear as the overview reaches its native
    // endpoint. Use the window's real alpha, exactly as the border/body do.
    const float previewAlpha = managedPreviewAlphaFor(window, alpha);
    if (immediate)
        Render::GL::gl()->renderRoundedShadow(renderContext(), shadowBox, shadowRound, static_cast<float>(roundingPower), renderRange, Config::CGradientValueData{shadowColor}, previewAlpha, window->presentation().renderPresentation());
    else {
        PHLWINDOW cutoutWindow;
        CBox cutoutSource, cutoutTarget;
        Math::SCornerRadii cutoutRadius;
        // Preserve the owner and map native shadow exclusion into the preview.
        // Stage submits this shadow outside its cropped window-content layer.
        // Other overview paths retain their existing rendering.
        if (stageTransitionFrame(window, monitor) || (TilesController::get() && TilesController::get()->enabled(monitor))) {
            cutoutWindow = window;
            cutoutSource = CBox{window->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT),
                               window->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT)};
            if (window->m_workspace && !static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED))
                cutoutSource.translate(window->m_workspace->m_renderOffset->value());
            cutoutSource.translate(window->presentation().floatingOffset() - monitor->m_position).scale(monitor->m_scale);
            cutoutTarget = toBox(rectToMonitorRenderLocal(previewRect, monitor));
            // Match transformSurfaceRenderDataForWindow, including its size cap.
            cutoutRadius = previewSurfaceRadii(radii * monitor->m_scale, roundingScale, {previewRect.width, previewRect.height});
        }
        std::optional<CBox> shadowClip;
        if (auto* tiles=TilesController::get();workspaceScoped() && !m_stripPreviewContext.active && tiles && tiles->enabled(monitor)) {
            const auto transition=stageTransitionFrame(window,monitor);
            if (transition && transition->viewport.revealDecorations)
                shadowClip=toBox(rectToMonitorRenderLocal(transition->clip,monitor));
            else {
                const auto tile=tiles->preferredTile(window->m_workspace,monitor);
                for (const auto& view:tiles->views(monitor)) if (view.id==tile)
                    shadowClip=toBox(rectToMonitorRenderLocal({view.allocation.x,view.allocation.y,view.allocation.w,view.allocation.h},monitor));
            }
        }
        renderContext().m_pass.add(makeUnique<OverviewShadowPassElement>(
            shadowBox, shadowRound, static_cast<float>(roundingPower), renderRange, shadowColor, previewAlpha,
            cutoutWindow, cutoutSource, cutoutTarget, cutoutRadius, shadowClip));
    }
}

void OverviewController::borderDrawHook(void* borderDecorationThisptr, const PHLMONITOR& monitor, const float& alpha, const Render::SWindowRenderPresentation& presentation) {
    if (!m_borderDrawOriginal) {
        return;
    }

    const auto window = renderContext().m_data.currentWindow.lock();
    if (nativeWindowRenderActive() || !window || !monitor || !isVisible() || !ownsMonitor(monitor) || !shouldApplyOverviewTransform(window) ||
        previewMonitorForWindow(window) != monitor) {
        m_borderDrawOriginal(borderDecorationThisptr, renderContext(), monitor, alpha, presentation);
        return;
    }

    renderOverviewBorderForWindow(window, monitor, alpha);
}

// Viewflow restores currentWindow inside its deferred custom pass. Transform
// the shader call here, where that identity is available, rather than relying
// on the native CHyprDropShadowDecoration hook which custom decorations bypass.
void OverviewController::customShadowHook(Render::GL::CHyprGLRenderer* renderer, const CBox& box, Math::SCornerRadii round, float power, int range,
                                         const Config::CGradientValueData& color, float alpha, const Render::SWindowRenderPresentation& presentation) {
    if (!m_customShadowOriginal)
        return;
    const auto window = renderContext().m_data.currentWindow.lock();
    const auto monitor = renderContext().m_data.pMonitor.lock();
    const auto transform = m_drawingViewflowShadow ? windowTransformFor(window, monitor) : std::nullopt;
    if (!transform) {
        m_customShadowOriginal(renderer, renderContext(), box, round, power, range, color, alpha, presentation);
        return;
    }
    // Match Viewflow's monitor-local pixel origin, including workspace motion.
    CBox source{window->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT),
                window->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT)};
    if (window->m_workspace && !static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED))
        source.translate(window->m_workspace->m_renderOffset->value());
    source.translate(window->presentation().floatingOffset() - monitor->m_position).scale(monitor->m_scale);
    const auto target = toBox(rectToMonitorRenderLocal(transform->targetGlobal, monitor));
    if (source.w <= 0 || source.h <= 0 || target.w < 1 || target.h < 1)
        return;
    const double scale = std::min(target.w / source.w, target.h / source.h);
    CBox mapped = box;
    mapped.translate(-source.pos()).scale(scale).translate(target.pos());
    m_customShadowOriginal(renderer, renderContext(), mapped, roundPreviewRadii(round, scale), power,
                           std::max(1, static_cast<int>(std::lround(range * scale))), color, managedPreviewAlphaFor(window, alpha), presentation);
}

void OverviewController::shadowDrawHook(void* shadowDecorationThisptr, const PHLMONITOR& monitor, const float& alpha, const Render::SWindowRenderPresentation& presentation) {
    if (!m_shadowDrawOriginal) {
        return;
    }

    const auto window = renderContext().m_data.currentWindow.lock();
    if (nativeWindowRenderActive() || !window || !monitor || !isVisible() || !ownsMonitor(monitor) || !shouldApplyOverviewTransform(window) ||
        previewMonitorForWindow(window) != monitor) {
        m_shadowDrawOriginal(shadowDecorationThisptr, renderContext(), monitor, alpha, presentation);
        return;
    }

    renderOverviewShadowForWindow(window, monitor, alpha);
}

void OverviewController::groupBarDrawHook(void* groupBarDecorationThisptr, const PHLMONITOR& monitor, const float& alpha, const Render::SWindowRenderPresentation& presentation) {
    if (!m_groupBarDrawOriginal)
        return;

    const auto window = renderContext().m_data.currentWindow.lock();
    if (nativeWindowRenderActive() || !window || !monitor || !isVisible() || !ownsMonitor(monitor) || !hasManagedWindow(window))
        m_groupBarDrawOriginal(groupBarDecorationThisptr, renderContext(), monitor, alpha, presentation);
}

void OverviewController::calculateUVForSurfaceHook(const PHLWINDOW& window, SP<CWLSurfaceResource> surface, const PHLMONITOR& monitor, bool main, const Vector2D& projSize,
                                                   const Vector2D& projSizeUnscaled, bool fixMisalignedFSV1) {
    if (!m_calculateUVForSurfaceOriginal)
        return;

    if (StageController::renderingPreview() && surface && monitor) {
        const auto logical = surface->m_current.viewport.hasDestination ? surface->m_current.viewport.destination :
            surface->m_current.viewport.hasSource ? surface->m_current.viewport.source.size() : surface->m_current.size;
        m_calculateUVForSurfaceOriginal(Render::renderer()->elementRenderer().get(), renderContext(), window, std::move(surface), monitor, main,
                                       (logical * monitor->m_scale).round(), logical, false);
        return;
    }

    if (nativeWindowRenderActive()) {
        m_calculateUVForSurfaceOriginal(Render::renderer()->elementRenderer().get(), renderContext(), window, std::move(surface), monitor, main, projSize, projSizeUnscaled, fixMisalignedFSV1);
        return;
    }

    Vector2D adjustedProjSize = projSize;
    Vector2D adjustedProjSizeUnscaled = projSizeUnscaled;
    bool     adjusted = false;

    if (isVisible() && window && surface && monitor && ownsMonitor(monitor) && shouldApplyOverviewTransform(window) && previewMonitorForWindow(window) == monitor &&
        !window->backend().isX11()) {
        const auto expected = expectedSurfaceSizeForUV(window, surface, monitor, main);
        if (expected && (projSize.x + 1.0 < expected->x || projSize.y + 1.0 < expected->y)) {
            adjustedProjSize = *expected;
            if (monitor->m_scale > 0.0)
                adjustedProjSizeUnscaled = *expected / monitor->m_scale;
            adjusted = true;
        }

        if (debugSurfaceLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] uv " << debugWindowLabel(window) << " main=" << main << " proj=" << vectorToString(projSize)
                << " projUnscaled=" << vectorToString(projSizeUnscaled);
            if (expected)
                out << " expected=" << vectorToString(*expected);
            else
                out << " expected=<none>";
            if (adjusted)
                out << " adjustedProj=" << vectorToString(adjustedProjSize) << " adjustedProjUnscaled=" << vectorToString(adjustedProjSizeUnscaled);
            out << " fixMisaligned=" << fixMisalignedFSV1;
            debugSurfaceLog(out.str());
        }
    }

    m_calculateUVForSurfaceOriginal(Render::renderer()->elementRenderer().get(), renderContext(), window, std::move(surface), monitor, main, adjustedProjSize, adjustedProjSizeUnscaled, fixMisalignedFSV1);
}

void OverviewController::rendererDrawElementHook(void* rendererThisptr, WP<IPassElement> element, const CRegion& damage) {
    if (!m_rendererDrawElementOriginal)
        return;

    if (shouldSuppressHyprbarsPassElement(element.get()))
        return;

    if (shouldSuppressHyprglassPassElement(element.get()))
        return;

    const ScopedFlag viewflowShadow(m_drawingViewflowShadow, element && element->passName() &&
        std::string_view(element->passName()) == "Viewflow Mac simulated shadow");
    auto* renderData = surfaceRenderDataMutable(element.get());
    auto  monitor = renderData ? renderData->pMonitor.lock() : PHLMONITOR{};
    if (!nativeWindowRenderActive() && renderData && renderData->pWindow && monitor && isVisible() && ownsMonitor(monitor) &&
        shouldApplyOverviewTransform(renderData->pWindow) && previewMonitorForWindow(renderData->pWindow) == monitor) {
        const float savedAlpha = renderData->alpha;
        const float savedFadeAlpha = renderData->fadeAlpha;
        renderData->alpha = managedPreviewAlphaFor(renderData->pWindow, savedAlpha);
        if (!isWindowFadingOut(renderData->pWindow))
            renderData->fadeAlpha = 1.0F;

        m_rendererDrawElementOriginal(rendererThisptr, renderContext(), element, damage);
        renderData->alpha = savedAlpha;
        renderData->fadeAlpha = savedFadeAlpha;
        return;
    }

    m_rendererDrawElementOriginal(rendererThisptr, renderContext(), element, damage);
}

bool OverviewController::overviewHasProtectedContent(const PHLMONITOR& monitor) {
    if (!isVisible() || !ownsMonitor(monitor))
        return false;

    // A strip card can show another workspace, and a composite drag texture
    // can sample more than the dragged window. Latch protection for this
    // overview because cached pixels can outlive their source windows.
    if (!m_overviewHasProtectedContent) {
        m_overviewHasProtectedContent =
            std::ranges::any_of(Desktop::windowState()->windows(), [](const auto& window) {
                return window && window->m_ruleApplicator->noScreenShare().valueOrDefault();
            }) ||
            std::ranges::any_of(Desktop::fadingOutState()->fadeouts(), [](const auto& fadeout) {
                const auto source = fadeout->source();
                return source.type == Desktop::eFadeoutSource::WINDOW && source.noScreenShare;
            });
    }
    return m_overviewHasProtectedContent;
}

bool OverviewController::mirrorHasProtectedOverview(const PHLMONITOR& monitor) const {
    return monitor && std::ranges::any_of(m_protectedOverviewMirrors, [&](const auto& ref) { return ref == monitor; });
}

bool OverviewController::saveOverviewMirrorHook(Render::GL::CHyprOpenGLImpl* gl, Render::CRenderContext& ctx, const CBox& box) {
    const auto monitor = ctx.m_data.pMonitor.lock();
    const bool saved = m_saveOverviewMirrorOriginal(gl, ctx, box);
    if (!saved || !monitor || ctx.m_data.finalDamage.empty())
        return saved;

    // Follow the pixels into mirrors of this output. Keep the marker across
    // partial copies so stale overview pixels cannot escape after deactivation.
    const auto mirrorSource = monitor->m_mirrorOf.lock();
    const bool copiedProtectedContent = mirrorSource ? mirrorHasProtectedOverview(mirrorSource) :
        m_protectedOverviewRenderMonitor == monitor || overviewHasProtectedContent(monitor);
    const bool wasProtected = mirrorHasProtectedOverview(monitor);
    if (!wasProtected && !copiedProtectedContent)
        return saved;

    CRegion remaining{0, 0, monitor->m_transformedSize.x, monitor->m_transformedSize.y};
    remaining.subtract(ctx.m_data.finalDamage);
    const bool needsRedaction = overviewMirrorNeedsRedaction(wasProtected, copiedProtectedContent, remaining.empty());
    if (wasProtected != needsRedaction) {
        std::erase_if(m_protectedOverviewMirrors, [&](const auto& ref) { return ref.expired() || ref == monitor; });
        if (needsRedaction)
            m_protectedOverviewMirrors.emplace_back(monitor);
    }
    if (wasProtected && !copiedProtectedContent && needsRedaction) {
        // Source damage can leave letterbox pixels untouched. Damage this
        // output directly: addDamage schedules a frame, and the damage ring
        // keeps this new damage for the next transaction.
        monitor->addDamage(CBox{{}, monitor->m_transformedSize});
    }
    return saved;
}

void OverviewController::captureOverviewMonitorHook(Screenshare::CScreenshareFrame* frame, Render::CRenderContext& ctx) {
    const auto monitor = ctx.m_data.pMonitor.lock();
    const auto source = monitor && monitor->m_mirrorOf ? monitor->m_mirrorOf.lock() : monitor;
    if (!overviewHasProtectedContent(source) && (!mirrorHasProtectedOverview(monitor) || frame->scanoutSource())) {
        m_captureOverviewMonitorOriginal(frame, ctx);
        return;
    }

    // The mirror texture already contains all of the composited pixels,
    // including blur, popups and cached previews. Black out the export before
    // it can sample that texture, including permission snapshots and crops.
    const auto state = ctx.saveDrawState();
    const auto size = ctx.m_data.currentFB->m_size;
    ctx.m_data.damage = CRegion{0, 0, size.x, size.y};
    ctx.m_data.transformDamage = false;
    Render::renderer()->startRenderPass(ctx);
    Render::renderer()->draw(ctx, CClearPassElement::SClearData{.color = Colors::BLACK}, ctx.m_data.damage);
}

SDispatchResult OverviewController::fullscreenDispatcherHook(std::string args) {
    return runHookedDispatcher(PostCloseDispatcher::Fullscreen, std::move(args));
}

SDispatchResult OverviewController::fullscreenStateDispatcherHook(std::string args) {
    return runHookedDispatcher(PostCloseDispatcher::FullscreenState, std::move(args));
}

SDispatchResult OverviewController::changeWorkspaceDispatcherHook(std::string args) {
    if (sessionLocked())
        return m_changeWorkspaceOriginal ? m_changeWorkspaceOriginal(std::move(args)) : SDispatchResult{};

    if (!m_changeWorkspaceOriginal)
        return {};

    if (shouldBlockWorkspaceSwitchInOverview()) {
        if (debugLogsEnabled())
            debugLog("[hymission] block changeworkspace during multi-workspace overview");
        return {};
    }

    if (allowsWorkspaceSwitchInOverview()) {
        const auto result = startOverviewWorkspaceTransitionForDispatcher(args, false);
        if (!result.success &&
            (result.error == "overview workspace transition does not support special workspaces" ||
             result.error == "overview workspace transition requires workspace on current monitor"))
            return m_changeWorkspaceOriginal(std::move(args));
        return result;
    }

    return m_changeWorkspaceOriginal(std::move(args));
}

SDispatchResult OverviewController::focusWorkspaceOnCurrentMonitorDispatcherHook(std::string args) {
    if (sessionLocked())
        return m_focusWorkspaceOnCurrentMonitorOriginal ? m_focusWorkspaceOnCurrentMonitorOriginal(std::move(args)) : SDispatchResult{};

    if (!m_focusWorkspaceOnCurrentMonitorOriginal)
        return {};

    if (shouldBlockWorkspaceSwitchInOverview()) {
        if (debugLogsEnabled())
            debugLog("[hymission] block focusWorkspaceOnCurrentMonitor during multi-workspace overview");
        return {};
    }

    if (allowsWorkspaceSwitchInOverview()) {
        const auto result = startOverviewWorkspaceTransitionForDispatcher(args, true);
        if (!result.success && result.error == "focusWorkspaceOnCurrentMonitor workspace is on another monitor")
            return m_focusWorkspaceOnCurrentMonitorOriginal(std::move(args));
        return result;
    }

    return m_focusWorkspaceOnCurrentMonitorOriginal(std::move(args));
}

void OverviewController::workspaceSwipeBeginHook(void* gestureThisptr, const ITrackpadGesture::STrackpadGestureBegin& e) {
    if (sessionLocked()) {
        if (m_workspaceSwipeBeginOriginal)
            m_workspaceSwipeBeginOriginal(gestureThisptr, e);
        return;
    }

    if (!m_workspaceSwipeBeginOriginal)
        return;

    if (shouldBlockWorkspaceSwitchInOverview()) {
        if (debugLogsEnabled())
            debugLog("[hymission] block workspace swipe begin during multi-workspace overview");
        return;
    }

    if (allowsWorkspaceSwitchInOverview()) {
        const auto direction = e.direction != TRACKPAD_GESTURE_DIR_NONE ?
            e.direction :
            (workspaceSwipeUsesVerticalAxis(activeLayoutWorkspace()) ? TRACKPAD_GESTURE_DIR_VERTICAL : TRACKPAD_GESTURE_DIR_HORIZONTAL);
        if (beginOverviewWorkspaceSwipeGesture(direction))
            updateOverviewWorkspaceSwipeGesture(swipeDistanceForDirection(e));
        else if (debugLogsEnabled())
            debugLog("[hymission] consume native workspace swipe begin during active-workspace overview");
        return;
    }

    m_workspaceSwipeBeginOriginal(gestureThisptr, e);
}

void OverviewController::workspaceSwipeUpdateHook(void* gestureThisptr, const ITrackpadGesture::STrackpadGestureUpdate& e) {
    if (sessionLocked()) {
        if (m_workspaceSwipeUpdateOriginal)
            m_workspaceSwipeUpdateOriginal(gestureThisptr, e);
        return;
    }

    if (!m_workspaceSwipeUpdateOriginal)
        return;

    if (m_workspaceSwipeGesture.active) {
        updateOverviewWorkspaceSwipeGesture(swipeDistanceForDirection(e));
        return;
    }

    if (shouldBlockWorkspaceSwitchInOverview())
        return;

    if (allowsWorkspaceSwitchInOverview())
        return;

    m_workspaceSwipeUpdateOriginal(gestureThisptr, e);
}

void OverviewController::workspaceSwipeEndHook(void* gestureThisptr, const ITrackpadGesture::STrackpadGestureEnd& e) {
    if (sessionLocked()) {
        if (m_workspaceSwipeEndOriginal)
            m_workspaceSwipeEndOriginal(gestureThisptr, e);
        return;
    }

    if (!m_workspaceSwipeEndOriginal)
        return;

    if (m_workspaceSwipeGesture.active) {
        endOverviewWorkspaceSwipeGesture(e.swipe ? e.swipe->cancelled : true);
        return;
    }

    if (shouldBlockWorkspaceSwitchInOverview())
        return;

    if (allowsWorkspaceSwitchInOverview())
        return;

    m_workspaceSwipeEndOriginal(gestureThisptr, e);
}

bool OverviewController::unifiedWorkspaceSwipeBeginHook(void* gestureThisptr, PHLMONITOR monitor) {
    if (!m_unifiedWorkspaceSwipeBeginOriginal)
        return false;

    if (sessionLocked())
        return m_unifiedWorkspaceSwipeBeginOriginal(gestureThisptr, monitor);

    if (shouldBlockWorkspaceSwitchInOverview()) {
        if (debugLogsEnabled())
            debugLog("[hymission] block unified workspace swipe begin during multi-workspace overview");
        return false;
    }

    if (allowsWorkspaceSwitchInOverview()) {
        const auto direction = workspaceSwipeUsesVerticalAxis(activeLayoutWorkspace()) ? TRACKPAD_GESTURE_DIR_VERTICAL : TRACKPAD_GESTURE_DIR_HORIZONTAL;
        if (!beginOverviewWorkspaceSwipeGesture(direction) && debugLogsEnabled())
            debugLog("[hymission] consume unified workspace swipe begin during active-workspace overview");
        // Overview owns its touch/trackpad session and consumes their events.
        // Do not let native callers record a unified session that never began.
        return false;
    }

    if (const auto began = StageController::beginWorkspaceSwipe(gestureThisptr, monitor, m_unifiedWorkspaceSwipeBeginOriginal))
        return *began;
    return m_unifiedWorkspaceSwipeBeginOriginal(gestureThisptr, monitor);
}

void OverviewController::unifiedWorkspaceSwipeUpdateHook(void* gestureThisptr, double delta) {
    if (sessionLocked()) {
        if (m_unifiedWorkspaceSwipeUpdateOriginal)
            m_unifiedWorkspaceSwipeUpdateOriginal(gestureThisptr, delta);
        return;
    }

    if (!m_unifiedWorkspaceSwipeUpdateOriginal)
        return;

    if (m_workspaceSwipeGesture.active) {
        setOverviewWorkspaceSwipeGestureDelta(delta);
        return;
    }

    if (shouldBlockWorkspaceSwitchInOverview() || allowsWorkspaceSwitchInOverview())
        return;

    if (!StageController::updateWorkspaceSwipe(gestureThisptr, delta))
        m_unifiedWorkspaceSwipeUpdateOriginal(gestureThisptr, delta);
}

void OverviewController::unifiedWorkspaceSwipeEndHook(void* gestureThisptr) {
    if (sessionLocked()) {
        if (m_unifiedWorkspaceSwipeEndOriginal)
            m_unifiedWorkspaceSwipeEndOriginal(gestureThisptr);
        return;
    }

    if (!m_unifiedWorkspaceSwipeEndOriginal)
        return;

    if (m_workspaceSwipeGesture.active) {
        endOverviewWorkspaceSwipeGesture(false);
        return;
    }

    if (shouldBlockWorkspaceSwitchInOverview() || allowsWorkspaceSwitchInOverview())
        return;

    if (!StageController::endWorkspaceSwipe(gestureThisptr))
        m_unifiedWorkspaceSwipeEndOriginal(gestureThisptr);
}

bool OverviewController::handleTouchDown(const ITouch::SDownEvent& event) {
    if (sessionLocked())
        return false;

    if (!isVisible() || m_state.phase != Phase::Active || getConfigInt(m_handle, "gestures:workspace_swipe_touch", 0) == 0)
        return false;

    PHLMONITOR monitor;
    if (event.device && !event.device->m_boundOutput.empty())
        monitor = ::State::monitorState()->query().name(event.device->m_boundOutput).run();
    if (!monitor)
        monitor = Desktop::focusState()->monitor();
    if (!monitor || !containsHandle(m_state.participatingMonitors, monitor))
        monitor = m_state.ownerMonitor;
    if (!monitor)
        return false;

    const auto workspace = monitor->m_activeWorkspace ? monitor->m_activeWorkspace : activeLayoutWorkspace();
    const bool vertical = workspaceSwipeUsesVerticalAxis(workspace);
    const double primary = vertical ? event.pos.y : event.pos.x;
    constexpr double TOUCH_EDGE_THRESHOLD = 0.08;
    if (primary > TOUCH_EDGE_THRESHOLD && primary < 1.0 - TOUCH_EDGE_THRESHOLD)
        return false;

    if (shouldBlockWorkspaceSwitchInOverview())
        return true;

    if (!allowsWorkspaceSwitchInOverview())
        return false;

    if (m_gestureSession.active || m_workspaceSwipeGesture.active || m_workspaceTransition.active)
        return true;

    if (!beginOverviewWorkspaceSwipeGesture(vertical ? TRACKPAD_GESTURE_DIR_VERTICAL : TRACKPAD_GESTURE_DIR_HORIZONTAL))
        return true;

    m_workspaceSwipeGesture.monitor = monitor;
    m_workspaceSwipeGesture.touchActive = true;
    m_workspaceSwipeGesture.touchId = event.touchID;
    m_workspaceSwipeGesture.touchVertical = vertical;
    m_workspaceSwipeGesture.touchFromHighEdge = primary > 0.5;
    m_workspaceSwipeGesture.progress.delta = 0.0;

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] overview touch workspace swipe begin monitor=" << monitor->m_name << " edge="
            << (m_workspaceSwipeGesture.touchFromHighEdge ? "high" : "low") << " axis=" << (vertical ? "vertical" : "horizontal");
        debugLog(out.str());
    }

    return true;
}

bool OverviewController::handleTouchMotion(const ITouch::SMotionEvent& event) {
    if (sessionLocked())
        return false;

    if (!m_workspaceSwipeGesture.active || !m_workspaceSwipeGesture.touchActive || event.touchID != m_workspaceSwipeGesture.touchId)
        return false;

    const double primary = m_workspaceSwipeGesture.touchVertical ? event.pos.y : event.pos.x;
    const double gestureDistance = gestureSwipeDistance();
    const bool touchInvert = getConfigInt(m_handle, "gestures:workspace_swipe_touch_invert", 0) != 0;

    double adjustedDelta = 0.0;
    if (m_workspaceSwipeGesture.touchFromHighEdge)
        adjustedDelta = gestureDistance * (touchInvert ? primary - 1.0 : 1.0 - primary);
    else
        adjustedDelta = gestureDistance * (touchInvert ? primary : -primary);

    setOverviewWorkspaceSwipeGestureDelta(adjustedDelta);
    return true;
}

bool OverviewController::handleTouchUp(const ITouch::SUpEvent& event, bool cancelled) {
    if (sessionLocked())
        return false;

    if (!m_workspaceSwipeGesture.active || !m_workspaceSwipeGesture.touchActive || event.touchID != m_workspaceSwipeGesture.touchId)
        return false;

    m_workspaceSwipeGesture.touchActive = false;
    endOverviewWorkspaceSwipeGesture(cancelled);
    return true;
}

void OverviewController::scrollMoveGestureBeginHook(void* gestureThisptr, const ITrackpadGesture::STrackpadGestureBegin& e) {
    if (sessionLocked()) {
        if (m_scrollMoveGestureBeginOriginal)
            m_scrollMoveGestureBeginOriginal(gestureThisptr, e);
        return;
    }

    if (m_scrollMoveGestureBeginOriginal)
        m_scrollMoveGestureBeginOriginal(gestureThisptr, e);

    refreshAfterOfficialScrollMove("scrollMove-begin");
}

void OverviewController::scrollMoveGestureUpdateHook(void* gestureThisptr, const ITrackpadGesture::STrackpadGestureUpdate& e) {
    if (sessionLocked()) {
        if (m_scrollMoveGestureUpdateOriginal)
            m_scrollMoveGestureUpdateOriginal(gestureThisptr, e);
        return;
    }

    if (m_scrollMoveGestureUpdateOriginal)
        m_scrollMoveGestureUpdateOriginal(gestureThisptr, e);

    refreshAfterOfficialScrollMove("scrollMove-update");
}

void OverviewController::scrollMoveGestureEndHook(void* gestureThisptr, const ITrackpadGesture::STrackpadGestureEnd& e) {
    if (sessionLocked()) {
        if (m_scrollMoveGestureEndOriginal)
            m_scrollMoveGestureEndOriginal(gestureThisptr, e);
        return;
    }

    if (m_scrollMoveGestureEndOriginal)
        m_scrollMoveGestureEndOriginal(gestureThisptr, e);

    refreshAfterOfficialScrollMove("scrollMove-end");
}

std::vector<UP<IPassElement>> OverviewController::surfaceDrawHook(void* surfacePassThisptr) {
    if (!m_surfaceDrawOriginal) {
        return {};
    }

    if (nativeWindowRenderActive() || m_surfaceRenderDataTransformDepth > 0) {
        return m_surfaceDrawOriginal(surfacePassThisptr, renderContext());
    }

    CSurfacePassElement::SRenderData* renderData = nullptr;
    PHLMONITOR                        monitor;
    SurfaceRenderDataSnapshot        snapshot;
    if (!prepareSurfaceRenderData(surfacePassThisptr, "draw", renderData, monitor, snapshot)) {
        return m_surfaceDrawOriginal(surfacePassThisptr, renderContext());
    }

    ++m_surfaceRenderDataTransformDepth;
    auto result = m_surfaceDrawOriginal(surfacePassThisptr, renderContext());
    --m_surfaceRenderDataTransformDepth;
    restoreSurfaceRenderData(renderData, snapshot);
    return result;
}

bool OverviewController::surfaceNeedsLiveBlurHook(void* surfacePassThisptr) {
    if (!m_surfaceNeedsLiveBlurOriginal)
        return false;

    if (nativeWindowRenderActive())
        return m_surfaceNeedsLiveBlurOriginal(surfacePassThisptr, renderContext());

    if (shouldSuppressSurfaceBlur(surfacePassThisptr))
        return false;

    auto* renderData = surfaceRenderDataMutable(surfacePassThisptr);
    auto  monitor = renderData ? renderData->pMonitor.lock() : PHLMONITOR{};
    if (!renderData || !renderData->pWindow || !monitor || !isVisible() || !ownsMonitor(monitor) || !shouldApplyOverviewTransform(renderData->pWindow) ||
        previewMonitorForWindow(renderData->pWindow) != monitor)
        return m_surfaceNeedsLiveBlurOriginal(surfacePassThisptr, renderContext());

    SurfaceRenderDataSnapshot snapshot;
    if (!prepareSurfaceRenderData(surfacePassThisptr, "needsLiveBlur", renderData, monitor, snapshot))
        return m_surfaceNeedsLiveBlurOriginal(surfacePassThisptr, renderContext());
    const bool needsBlur = m_surfaceNeedsLiveBlurOriginal(surfacePassThisptr, renderContext());
    restoreSurfaceRenderData(renderData, snapshot);
    return needsBlur;
}

bool OverviewController::surfaceNeedsPrecomputeBlurHook(void* surfacePassThisptr) {
    if (!m_surfaceNeedsPrecomputeBlurOriginal)
        return false;

    if (nativeWindowRenderActive())
        return m_surfaceNeedsPrecomputeBlurOriginal(surfacePassThisptr, renderContext());

    if (shouldSuppressSurfaceBlur(surfacePassThisptr))
        return false;

    auto* renderData = surfaceRenderDataMutable(surfacePassThisptr);
    auto  monitor = renderData ? renderData->pMonitor.lock() : PHLMONITOR{};
    if (!renderData || !renderData->pWindow || !monitor || !isVisible() || !ownsMonitor(monitor) || !shouldApplyOverviewTransform(renderData->pWindow) ||
        previewMonitorForWindow(renderData->pWindow) != monitor)
        return m_surfaceNeedsPrecomputeBlurOriginal(surfacePassThisptr, renderContext());

    SurfaceRenderDataSnapshot snapshot;
    if (!prepareSurfaceRenderData(surfacePassThisptr, "needsPrecomputeBlur", renderData, monitor, snapshot))
        return m_surfaceNeedsPrecomputeBlurOriginal(surfacePassThisptr, renderContext());
    const bool needsBlur = m_surfaceNeedsPrecomputeBlurOriginal(surfacePassThisptr, renderContext());
    restoreSurfaceRenderData(renderData, snapshot);
    return needsBlur;
}

CBox OverviewController::surfaceTexBoxHook(void* surfacePassThisptr) {
    if (!m_surfaceTexBoxOriginal)
        return {};

    if (StageController::renderingPreview())
        return StageController::transformPreviewBox(m_surfaceTexBoxOriginal(surfacePassThisptr));

    if (nativeWindowRenderActive())
        return m_surfaceTexBoxOriginal(surfacePassThisptr);

    if (m_surfaceRenderDataTransformDepth > 0) {
        CBox box = m_surfaceTexBoxOriginal(surfacePassThisptr);
        auto* renderData = surfaceRenderDataMutable(surfacePassThisptr);
        auto  monitor = renderData ? renderData->pMonitor.lock() : PHLMONITOR{};
        if (renderData && monitor)
            adjustTransformedSurfaceBoxSize(*renderData, monitor, box);
        return box;
    }

    CSurfacePassElement::SRenderData* renderData = nullptr;
    PHLMONITOR                        monitor;
    SurfaceRenderDataSnapshot        snapshot;
    if (!prepareSurfaceRenderData(surfacePassThisptr, "texbox", renderData, monitor, snapshot))
        return m_surfaceTexBoxOriginal(surfacePassThisptr);

    ++m_surfaceRenderDataTransformDepth;
    CBox box = m_surfaceTexBoxOriginal(surfacePassThisptr);
    adjustTransformedSurfaceBoxSize(*renderData, monitor, box);
    --m_surfaceRenderDataTransformDepth;
    restoreSurfaceRenderData(renderData, snapshot);
    return box;
}

std::optional<CBox> OverviewController::surfaceBoundingBoxHook(void* surfacePassThisptr) {
    if (!m_surfaceBoundingBoxOriginal)
        return {};

    if (nativeWindowRenderActive() || m_surfaceRenderDataTransformDepth > 0)
        return m_surfaceBoundingBoxOriginal(surfacePassThisptr, renderContext());

    CSurfacePassElement::SRenderData* renderData = nullptr;
    PHLMONITOR                        monitor;
    SurfaceRenderDataSnapshot        snapshot;
    if (!prepareSurfaceRenderData(surfacePassThisptr, "boundingBox", renderData, monitor, snapshot))
        return m_surfaceBoundingBoxOriginal(surfacePassThisptr, renderContext());

    ++m_surfaceRenderDataTransformDepth;
    const auto box = m_surfaceBoundingBoxOriginal(surfacePassThisptr, renderContext());
    --m_surfaceRenderDataTransformDepth;
    restoreSurfaceRenderData(renderData, snapshot);
    return box;
}

CRegion OverviewController::surfaceOpaqueRegionHook(void* surfacePassThisptr) {
    if (!m_surfaceOpaqueRegionOriginal)
        return {};

    if (nativeWindowRenderActive() || m_surfaceRenderDataTransformDepth > 0)
        return m_surfaceOpaqueRegionOriginal(surfacePassThisptr, renderContext());

    CSurfacePassElement::SRenderData* renderData = nullptr;
    PHLMONITOR                        monitor;
    SurfaceRenderDataSnapshot        snapshot;
    if (!prepareSurfaceRenderData(surfacePassThisptr, "opaqueRegion", renderData, monitor, snapshot))
        return m_surfaceOpaqueRegionOriginal(surfacePassThisptr, renderContext());

    // Overview already damages the full monitor while animating, and the transformed preview
    // geometry is temporary. Returning an empty opaque region avoids pass simplification
    // incorrectly occluding lower previews and causing one-frame flashes.
    if (isVisible() && monitor && ownsMonitor(monitor) && shouldApplyOverviewTransform(renderData->pWindow)) {
        restoreSurfaceRenderData(renderData, snapshot);
        return {};
    }

    ++m_surfaceRenderDataTransformDepth;
    const CRegion region = m_surfaceOpaqueRegionOriginal(surfacePassThisptr, renderContext());
    --m_surfaceRenderDataTransformDepth;
    restoreSurfaceRenderData(renderData, snapshot);
    return region;
}

CRegion OverviewController::surfaceVisibleRegionHook(void* surfacePassThisptr, bool& cancel) {
    if (!m_surfaceVisibleRegionOriginal)
        return {};

    if (StageController::renderingPreview()) {
        auto* data = surfaceRenderDataMutable(surfacePassThisptr);
        const auto monitor = data ? data->pMonitor.lock() : PHLMONITOR{};
        if (monitor) {
            cancel = false;
            return CRegion{surfaceTexBoxHook(surfacePassThisptr).scale(monitor->m_scale).round()};
        }
    }

    if (nativeWindowRenderActive() || m_surfaceRenderDataTransformDepth > 0)
        return m_surfaceVisibleRegionOriginal(surfacePassThisptr, renderContext(), cancel);

    CSurfacePassElement::SRenderData* renderData = nullptr;
    PHLMONITOR                        monitor;
    SurfaceRenderDataSnapshot        snapshot;
    if (!prepareSurfaceRenderData(surfacePassThisptr, "visibleRegion", renderData, monitor, snapshot))
        return m_surfaceVisibleRegionOriginal(surfacePassThisptr, renderContext(), cancel);

    ++m_surfaceRenderDataTransformDepth;
    CBox fullBox = m_surfaceTexBoxOriginal(surfacePassThisptr);
    adjustTransformedSurfaceBoxSize(*renderData, monitor, fullBox);
    --m_surfaceRenderDataTransformDepth;
    fullBox.scale(monitor->m_scale);
    fullBox.round();
    cancel = fullBox.width <= 0.0 || fullBox.height <= 0.0;
    restoreSurfaceRenderData(renderData, snapshot);
    return cancel ? CRegion{} : CRegion(fullBox);
}

LayoutConfig OverviewController::loadLayoutConfig() const {
    const double outerPadding = std::clamp(getConfigInt(m_handle, "plugin:hymission:outer_padding", 32), 0L, 4096L);
    return normalizeLayoutConfig({
        .engine = parseLayoutEngine(getConfigString(m_handle, "plugin:hymission:layout_engine", "natural")),
        .outerPaddingTop = static_cast<double>(getConfigInt(m_handle, "plugin:hymission:outer_padding_top", static_cast<long>(outerPadding))),
        .outerPaddingRight = static_cast<double>(getConfigInt(m_handle, "plugin:hymission:outer_padding_right", static_cast<long>(outerPadding))),
        .outerPaddingBottom = static_cast<double>(getConfigInt(m_handle, "plugin:hymission:outer_padding_bottom", static_cast<long>(outerPadding))),
        .outerPaddingLeft = static_cast<double>(getConfigInt(m_handle, "plugin:hymission:outer_padding_left", static_cast<long>(outerPadding))),
        .rowSpacing = static_cast<double>(getConfigInt(m_handle, "plugin:hymission:row_spacing", 32)),
        .columnSpacing = static_cast<double>(getConfigInt(m_handle, "plugin:hymission:column_spacing", 32)),
        .smallWindowBoost = getConfigFloat(m_handle, "plugin:hymission:small_window_boost", 1.35, 0.1, 4),
        .maxPreviewScale = getConfigFloat(m_handle, "plugin:hymission:max_preview_scale", 0.95, 0, 4),
        .minWindowLength = static_cast<double>(getConfigInt(m_handle, "plugin:hymission:min_window_length", 120)),
        .minPreviewShortEdge = static_cast<double>(getConfigInt(m_handle, "plugin:hymission:min_preview_short_edge", 32)),
        .layoutSpaceWeight = getConfigFloat(m_handle, "plugin:hymission:layout_space_weight", 0.10, 0, 100),
        .layoutScaleWeight = getConfigFloat(m_handle, "plugin:hymission:layout_scale_weight", 1.0, 0, 100),
        .minSlotScale = getConfigFloat(m_handle, "plugin:hymission:min_slot_scale", 0.10, 0, 4),
    });
}

LayoutConfig OverviewController::layoutConfigForState(const State& state) const {
    LayoutConfig config = loadLayoutConfig();
    const auto applyEngineOverride = [&](const char* primaryName, const char* fallbackName = nullptr) {
        std::string value = trimCopy(getConfigString(m_handle, primaryName, ""));
        if (value.empty() && fallbackName)
            value = trimCopy(getConfigString(m_handle, fallbackName, ""));
        if (!value.empty())
            config.engine = parseLayoutEngine(std::move(value));
    };

    switch (state.collectionPolicy.requestedScope) {
        case ScopeOverride::ForceAll:
            applyEngineOverride("plugin:hymission:layout_engine_forceall", "plugin:hymission:layout_engine_all");
            break;
        case ScopeOverride::OnlyCurrentWorkspace:
            applyEngineOverride("plugin:hymission:layout_engine_onlycurrentworkspace");
            break;
        case ScopeOverride::Default:
            if (state.collectionPolicy.onlyActiveWorkspace)
                applyEngineOverride("plugin:hymission:layout_engine_onlycurrentworkspace");
            else
                applyEngineOverride("plugin:hymission:layout_engine_all");
            break;
    }

    if (state.collectionPolicy.onlyActiveWorkspace)
        config.maxPreviewScale = getConfigFloat(m_handle, "plugin:hymission:workspace_overview_max_preview_scale", config.maxPreviewScale, 0, 4);
    return config;
}

OverviewController::CollectionPolicy OverviewController::loadCollectionPolicy(ScopeOverride requestedScope) const {
    if (requestedScope == ScopeOverride::OnlyCurrentWorkspace) {
        return {
            .requestedScope = requestedScope,
            .onlyActiveWorkspace = true,
            .onlyActiveMonitor = true,
            .includeSpecial = false,
        };
    }

    if (requestedScope == ScopeOverride::ForceAll) {
        return {
            .requestedScope = requestedScope,
            .onlyActiveWorkspace = false,
            .onlyActiveMonitor = false,
            .includeSpecial = true,
        };
    }

    return {
        .requestedScope = requestedScope,
        .onlyActiveWorkspace = getConfigInt(m_handle, "plugin:hymission:only_active_workspace", 0) != 0,
        .onlyActiveMonitor = getConfigInt(m_handle, "plugin:hymission:only_active_monitor", 0) != 0,
        .includeSpecial = getConfigInt(m_handle, "plugin:hymission:show_special", 0) != 0,
    };
}

std::optional<OverviewController::ScopeOverride> OverviewController::parseScopeOverride(const std::string& args, std::string& error) const {
    const std::string trimmed = trimCopy(args);
    if (trimmed.empty())
        return ScopeOverride::Default;

    if (trimmed == "onlycurrentworkspace")
        return ScopeOverride::OnlyCurrentWorkspace;
    if (trimmed == "forceall" || trimmed == "all")
        return ScopeOverride::ForceAll;

    error = "invalid overview scope: " + trimmed;
    return std::nullopt;
}

bool OverviewController::expandSelectedWindowEnabled() const {
    if (m_state.engine == LayoutEngine::Thumbnail)
        return false;
    return selectedExpandScale() > 1.001 || (!focusFollowsMouseEnabled() && hoverExpandScale() > 1.001);
}

std::string OverviewController::hoverRelayoutAnimationConfig() const {
    return trimCopy(getConfigString(m_handle, "plugin:hymission:hover_relayout_animation", ""));
}

double OverviewController::hoverRelayoutDurationMs() const {
    return std::clamp(getConfigFloat(m_handle, "plugin:hymission:hover_relayout_duration", RELAYOUT_DURATION_MS, 0, 2000), 0.0, 2000.0);
}

HoverRelayoutCurve OverviewController::hoverRelayoutCurve() const {
    return parseHoverRelayoutCurve(getConfigString(m_handle, "plugin:hymission:hover_relayout_curve", "ease_out_cubic"));
}

double OverviewController::selectedExpandScale() const {
    return std::clamp(getConfigFloat(m_handle, "plugin:hymission:selected_expand_scale", SELECTED_WINDOW_LAYOUT_EMPHASIS, 1, 2), 1.0, 2.0);
}

double OverviewController::hoverExpandScale() const {
    return std::clamp(getConfigFloat(m_handle, "plugin:hymission:hover_expand_scale", SELECTED_WINDOW_LAYOUT_EMPHASIS, 1, 2), 1.0, 2.0);
}

bool OverviewController::focusFollowsMouseEnabled() const {
    return getConfigInt(m_handle, "plugin:hymission:overview_focus_follows_mouse", 1) != 0;
}

bool OverviewController::multiWorkspaceSortRecentFirstEnabled() const {
    return getConfigInt(m_handle, "plugin:hymission:multi_workspace_sort_recent_first", 1) != 0;
}

bool OverviewController::toggleSwitchModeEnabled() const {
    return getConfigInt(m_handle, "plugin:hymission:toggle_switch_mode", 0) != 0;
}

bool OverviewController::switchToggleAutoNextEnabled() const {
    return getConfigInt(m_handle, "plugin:hymission:switch_toggle_auto_next", 1) != 0;
}

std::string OverviewController::switchReleaseKeyConfig() const {
    return getConfigString(m_handle, "plugin:hymission:switch_release_key", "Super_L");
}

bool OverviewController::gestureInvertVerticalEnabled() const {
    return getConfigInt(m_handle, "plugin:hymission:gesture_invert_vertical", 0) != 0;
}

bool OverviewController::workspaceSwipeInvertEnabled() const {
    return getConfigInt(m_handle, "gestures:workspace_swipe_invert", 0) != 0;
}

bool OverviewController::workspaceChangeKeepsOverviewEnabled() const {
    return getConfigInt(m_handle, "plugin:hymission:workspace_change_keeps_overview", 1) != 0;
}

bool OverviewController::hideBarsWhenStripShownEnabled() const {
    return getConfigInt(m_handle, "plugin:hymission:hide_bar_when_strip", 1) != 0;
}

bool OverviewController::hideHyprbarsDuringOverviewEnabled() const {
    return getConfigInt(m_handle, "plugin:hymission:hide_hyprbars_during_overview", 0) != 0;
}

bool OverviewController::shouldSuppressHyprbarsPassElement(IPassElement* element) const {
    if (!element || !isVisible() || nativeWindowRenderActive() || !hideHyprbarsDuringOverviewEnabled())
        return false;

    const auto* const passName = element->passName();
    if (!passName || std::ranges::find(HYPRBARS_PASS_ELEMENT_NAMES, std::string_view(passName)) == std::ranges::end(HYPRBARS_PASS_ELEMENT_NAMES))
        return false;

    const auto monitor = renderContext().m_data.pMonitor.lock();
    return monitor && ownsMonitor(monitor);
}

bool OverviewController::hideHyprglassDuringOverviewEnabled() const {
    return getConfigInt(m_handle, "plugin:hymission:hide_hyprglass_during_overview", 1) != 0;
}

// hyprglass draws its glass slab from the window's own geometry, which the
// overview transform never reaches, so previews end up buried under full-size
// panes. Suppressing the pass element is enough: it only skips the draw, the
// decoration itself is untouched and comes back when the overview closes.
bool OverviewController::shouldSuppressHyprglassPassElement(IPassElement* element) const {
    if (!element || !isVisible() || nativeWindowRenderActive() || !hideHyprglassDuringOverviewEnabled())
        return false;

    const auto* const passName = element->passName();
    if (!passName || std::string_view(passName) != HYPRGLASS_PASS_ELEMENT_NAME)
        return false;

    const auto monitor = renderContext().m_data.pMonitor.lock();
    return monitor && ownsMonitor(monitor);
}

bool OverviewController::hideBarAnimationEffectsEnabled() const {
    return getConfigInt(m_handle, "plugin:hymission:hide_bar_animation", 1) != 0;
}

bool OverviewController::hideBarAnimationBlurEnabled() const {
    return getConfigInt(m_handle, "plugin:hymission:hide_bar_animation_blur", 1) != 0;
}

double OverviewController::hideBarAnimationMoveMultiplier() const {
    return std::clamp(getConfigFloat(m_handle, "plugin:hymission:hide_bar_animation_move_multiplier", 0.8, 0, 2), 0.0, 2.0);
}

double OverviewController::hideBarAnimationScaleDivisor() const {
    return std::max(1.0, getConfigFloat(m_handle, "plugin:hymission:hide_bar_animation_scale_divisor", 1.1, 1, 100));
}

double OverviewController::hideBarAnimationAlphaEnd() const {
    return std::clamp(getConfigFloat(m_handle, "plugin:hymission:hide_bar_animation_alpha_end", 0.0, 0, 1), 0.0, 1.0);
}

bool OverviewController::barSingleMissionControlEnabled() const {
    return getConfigInt(m_handle, "plugin:hymission:bar_single_mission_control", 0) != 0;
}

bool OverviewController::showFocusIndicatorEnabled() const {
    return getConfigInt(m_handle, "plugin:hymission:show_focus_indicator", 0) != 0;
}

bool OverviewController::vimKeysEnabled() const {
    return getConfigInt(m_handle, "plugin:hymission:vim_keys", 0) != 0;
}

bool OverviewController::pickLabelsEnabled() const {
    return !vimKeysEnabled() && getConfigInt(m_handle, "plugin:hymission:pick_labels_enabled", 0) != 0;
}

bool OverviewController::pickLabelsShown() const {
    return getConfigInt(m_handle, "plugin:hymission:pick_labels_show", 1) != 0;
}

PickLabelsMode OverviewController::pickLabelsMode() const {
    return parsePickLabelsMode(getConfigString(m_handle, "plugin:hymission:pick_labels_mode", "sequential"));
}

GroupedWindowsPolicy OverviewController::groupedWindowsPolicy() const {
    return parseGroupedWindowsPolicy(getConfigString(m_handle, "plugin:hymission:grouped_windows_policy", "expanded"));
}

bool OverviewController::collapsedGroupLabelsEnabled() const {
    return getConfigInt(m_handle, "plugin:hymission:grouped_windows_collapsed_labels", 1) != 0;
}

bool OverviewController::collapsedGroupScrollEnabled() const {
    return getConfigInt(m_handle, "plugin:hymission:grouped_windows_collapsed_scroll", 1) != 0;
}

bool OverviewController::pickLabelsDirectActivateEnabled() const {
    return getConfigInt(m_handle, "plugin:hymission:pick_labels_direct_activate", 0) != 0;
}

double OverviewController::focusHoverThickness() const {
    return std::max(0.0, getConfigFloat(m_handle, "plugin:hymission:focus_hover_thickness", HOVER_THICKNESS, 0, 128));
}

double OverviewController::focusSelectedThickness() const {
    return std::max(0.0, getConfigFloat(m_handle, "plugin:hymission:focus_selected_thickness", OUTLINE_THICKNESS, 0, 128));
}

bool OverviewController::backdropBlurEnabled() const {
    return getConfigInt(m_handle, "plugin:hymission:backdrop_blur", 0) != 0;
}

CHyprColor OverviewController::backdropColor() const {
    return getConfigColor(m_handle, "plugin:hymission:backdrop_color", 0x26000000);
}

CHyprColor OverviewController::workspaceStripBackgroundColor() const {
    return getConfigColor(m_handle, "plugin:hymission:workspace_strip_background_color", 0x3d081224);
}

CHyprColor OverviewController::workspaceStripInactiveColor() const {
    return getConfigColor(m_handle, "plugin:hymission:workspace_strip_inactive_color", 0x2e0d1726);
}

CHyprColor OverviewController::workspaceStripActiveColor() const {
    return getConfigColor(m_handle, "plugin:hymission:workspace_strip_active_color", 0x3d1a2e52);
}

CHyprColor OverviewController::workspaceStripEmptyColor() const {
    return getConfigColor(m_handle, "plugin:hymission:workspace_strip_empty_color", 0x2e0f1a29);
}

CHyprColor OverviewController::workspaceStripNewColor() const {
    return getConfigColor(m_handle, "plugin:hymission:workspace_strip_new_color", 0x421c293b);
}

CHyprColor OverviewController::workspaceStripHoverTintColor() const {
    return getConfigColor(m_handle, "plugin:hymission:workspace_strip_hover_tint_color", 0x0fffffff);
}

CHyprColor OverviewController::workspaceStripActiveTintColor() const {
    return getConfigColor(m_handle, "plugin:hymission:workspace_strip_active_tint_color", 0x1a5794f2);
}

CHyprColor OverviewController::workspaceStripInactiveTintColor() const {
    return getConfigColor(m_handle, "plugin:hymission:workspace_strip_inactive_tint_color", 0x00000000);
}

CHyprColor OverviewController::workspaceStripPlusColor() const {
    return getConfigColor(m_handle, "plugin:hymission:workspace_strip_plus_color", 0xe0f7fbff);
}

CHyprColor OverviewController::focusHoverColor() const {
    return getConfigColor(m_handle, "plugin:hymission:focus_hover_color", 0x8cf2f7ff);
}

CHyprColor OverviewController::focusSelectedColor() const {
    return getConfigColor(m_handle, "plugin:hymission:focus_selected_color", 0xf23dc7ff);
}

CHyprColor OverviewController::focusTitleColor() const {
    return getConfigColor(m_handle, "plugin:hymission:focus_title_color", 0xffffffff);
}

CHyprColor OverviewController::closeButtonColor() const {
    return getConfigColor(m_handle, "plugin:hymission:close_button_color", 0xeb29292e);
}

CHyprColor OverviewController::closeButtonHoverColor() const {
    return getConfigColor(m_handle, "plugin:hymission:close_button_hover_color", 0xf2f24d47);
}

CHyprColor OverviewController::closeButtonGlyphColor() const {
    return getConfigColor(m_handle, "plugin:hymission:close_button_glyph_color", 0xfaffffff);
}

bool OverviewController::windowDecorationsEnabled() const {
    return getConfigInt(m_handle, "plugin:hymission:window_decoration_enabled", 1) != 0;
}

bool OverviewController::closeButtonsEnabled() const {
    return getConfigInt(m_handle, "plugin:hymission:close_button_enabled", 0) != 0;
}

double OverviewController::closeButtonSize() const {
    return std::max(8.0, static_cast<double>(getConfigInt(m_handle, "plugin:hymission:close_button_size", 18)));
}

double OverviewController::closeButtonInset() const {
    return static_cast<double>(getConfigInt(m_handle, "plugin:hymission:close_button_inset", 0));
}

bool OverviewController::niriModeEnabled() const {
    return getConfigInt(m_handle, "plugin:hymission:niri_mode", 0) != 0;
}

double OverviewController::niriScrollPixelsPerDelta() const {
    return std::clamp(getConfigFloat(m_handle, "plugin:hymission:niri_scroll_pixels_per_delta", 1.0, 0, 20), 0.0, 20.0);
}

double OverviewController::niriWorkspaceScale() const {
    return std::clamp(getConfigFloat(m_handle, "plugin:hymission:niri_workspace_scale", 1.0, 0.05, 1), 0.05, 1.0);
}

double OverviewController::niriScrollingPreviewGap() const {
    return std::max(0.0, static_cast<double>(getConfigInt(m_handle, "plugin:hymission:niri_scrolling_preview_gap", 24)));
}

bool OverviewController::debugLogsEnabled() const {
    return getConfigInt(m_handle, "plugin:hymission:debug_logs", 0) != 0;
}

bool OverviewController::gestureCloseRestoresFocus() const {
    return getConfigInt(m_handle, "plugin:hymission:gesture_close_restores_focus", 1) != 0;
}

bool OverviewController::debugSurfaceLogsEnabled() const {
    return getConfigInt(m_handle, "plugin:hymission:debug_surface_logs", 0) != 0;
}

PHLWORKSPACE OverviewController::activeLayoutWorkspace() const {
    PHLMONITOR monitor = Desktop::focusState()->monitor();
    if (!monitor)
        monitor = ::State::monitorState()->query().vec(Pointer::mgr()->position()).run();
    if (!monitor)
        return {};

    if (monitor->m_activeSpecialWorkspace)
        return monitor->m_activeSpecialWorkspace;

    return monitor->m_activeWorkspace;
}

bool workspaceRowsEnabled(HANDLE handle) {
    return getConfigInt(handle, "plugin:hymission:one_workspace_per_row", 0) != 0;
}

bool OverviewController::isScrollingWorkspace(const PHLWORKSPACE& workspace) const {
    if (!workspace || !workspace->space())
        return false;

    const auto algorithm = workspace->space()->algorithm();
    if (!algorithm || !algorithm->tiledAlgo())
        return false;

    return Layout::Supplementary::algoMatcher()->getNameForTiledAlgo(&typeid(*algorithm->tiledAlgo())) == "scrolling";
}

bool OverviewController::hasScrollingWorkspace() const {
    return std::ranges::any_of(m_state.managedWorkspaces, [this](const PHLWORKSPACE& workspace) { return isScrollingWorkspace(workspace); });
}

GestureAxis OverviewController::gestureAxisForDirection(eTrackpadGestureDirection direction) const {
    switch (direction) {
        case TRACKPAD_GESTURE_DIR_UP:
        case TRACKPAD_GESTURE_DIR_DOWN:
        case TRACKPAD_GESTURE_DIR_VERTICAL:
            return GestureAxis::Vertical;
        case TRACKPAD_GESTURE_DIR_LEFT:
        case TRACKPAD_GESTURE_DIR_RIGHT:
        case TRACKPAD_GESTURE_DIR_HORIZONTAL:
        case TRACKPAD_GESTURE_DIR_SWIPE:
        default:
            return GestureAxis::Horizontal;
    }
}

PHLWORKSPACE OverviewController::scrollGestureWorkspace() const {
    // Keep the Stage target pinned for the entire gesture. If it disappears,
    // do not accidentally redirect the remaining deltas to the active desktop.
    if (m_scrollGestureSession.active)
        return m_scrollGestureSession.workspace.lock();
    return m_scrollGestureSession.stageTarget ? m_scrollGestureSession.stageWorkspace.lock() : activeLayoutWorkspace();
}

ScrollingLayoutDirection OverviewController::scrollingLayoutDirection() const {
    std::string direction = getConfigString(m_handle, "scrolling:direction", "right");

    if (const auto workspace = scrollGestureWorkspace(); workspace) {
        const auto workspaceRule = Config::workspaceRuleMgr()->getWorkspaceRuleFor(workspace).value_or(Config::CWorkspaceRule{});
        if (workspaceRule.m_layoutopts.contains("direction") && !workspaceRule.m_layoutopts.at("direction").empty())
            direction = workspaceRule.m_layoutopts.at("direction");
    }

    return parseScrollingLayoutDirection(direction);
}

bool OverviewController::canScrollActiveLayoutWithGesture(eTrackpadGestureDirection direction) const {
    const auto workspace = scrollGestureWorkspace();
    if (!workspace || Fullscreen::controller()->hasFullscreen(workspace))
        return false;

    return scrollingLayoutGestureAxisMatches(scrollingLayoutDirection(), gestureAxisForDirection(direction));
}

double OverviewController::scrollLayoutPixelsPerGestureDelta(ScrollingLayoutDirection direction) const {
    const double swipeDistance = gestureSwipeDistance();
    if (swipeDistance <= 0.0)
        return std::max(0.0, niriScrollPixelsPerDelta());

    double viewportLength = swipeDistance;
    const auto workspace = scrollGestureWorkspace();
    const auto monitor = workspace ? workspace->m_monitor.lock() : Desktop::focusState()->monitor();
    if (monitor)
        viewportLength = axisForScrollingLayoutDirection(direction) == GestureAxis::Vertical ? static_cast<double>(monitor->m_size.y) :
                                                                                               static_cast<double>(monitor->m_size.x);

    return std::max(0.0, niriScrollPixelsPerDelta()) * std::max(1.0, viewportLength) / swipeDistance;
}

double OverviewController::scrollLayoutPrimaryDelta(const IPointer::SSwipeUpdateEvent& event, eTrackpadGestureDirection direction, float deltaScale) const {
    bool vertical = false;
    switch (direction) {
        case TRACKPAD_GESTURE_DIR_UP:
        case TRACKPAD_GESTURE_DIR_DOWN:
        case TRACKPAD_GESTURE_DIR_VERTICAL:
            vertical = true;
            break;
        case TRACKPAD_GESTURE_DIR_SWIPE:
            vertical = std::abs(event.delta.y) > std::abs(event.delta.x);
            break;
        case TRACKPAD_GESTURE_DIR_LEFT:
        case TRACKPAD_GESTURE_DIR_RIGHT:
        case TRACKPAD_GESTURE_DIR_HORIZONTAL:
        default:
            vertical = false;
            break;
    }

    return static_cast<double>(vertical ? event.delta.y : event.delta.x) * static_cast<double>(deltaScale);
}

bool OverviewController::scrollActiveLayoutByGestureDelta(const IPointer::SSwipeUpdateEvent& event, eTrackpadGestureDirection direction, float deltaScale) {
    if (!canScrollActiveLayoutWithGesture(direction)) {
        if (debugLogsEnabled()) {
            const auto layoutDirection = scrollingLayoutDirection();
            std::ostringstream out;
            out << "[hymission] niri layout scroll skipped: axis mismatch gestureDir=" << trackpadDirectionName(direction)
                << " gestureAxis=" << gestureAxisName(gestureAxisForDirection(direction)) << " layoutDir=" << scrollingDirectionName(layoutDirection)
                << " layoutAxis=" << gestureAxisName(axisForScrollingLayoutDirection(layoutDirection));
            debugLog(out.str());
        }
        return false;
    }

    const auto workspace = scrollGestureWorkspace();
    auto* const scrolling = scrollingAlgorithmForWorkspace(workspace);
    if (!scrolling || !scrolling->m_scrollingData || !scrolling->m_scrollingData->controller) {
        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] niri layout scroll skipped: scrolling algorithm unavailable workspace="
                << (workspace ? workspace->displayName() : std::string{"<none>"});
            debugLog(out.str());
        }
        return false;
    }

    const auto scrollingDirection = scrollingLayoutDirection();
    const double primaryDelta = scrollLayoutPrimaryDelta(event, direction, deltaScale);
    const double amount = scrollingLayoutMoveAmount(scrollingDirection, primaryDelta, scrollLayoutPixelsPerGestureDelta(scrollingDirection));
    const bool traceMove = debugLogsEnabled() && m_scrollGestureSession.active && m_scrollGestureSession.debugSamples < 16;
    if (traceMove)
        ++m_scrollGestureSession.debugSamples;

    if (std::abs(amount) < 0.001) {
        if (traceMove) {
            std::ostringstream out;
            out << "[hymission] niri layout scroll delta too small dir=" << trackpadDirectionName(direction) << " delta=" << vectorToString(event.delta)
                << " primary=" << primaryDelta << " amount=" << amount;
            debugLog(out.str());
        }
        return true;
    }

    auto& data = scrolling->m_scrollingData;
    auto* const controller = data->controller.get();
    const CBox usable = scrolling->usableArea();
    const bool fullscreenOnOne = getConfigInt(m_handle, "scrolling:fullscreen_on_one_column", 1) != 0;
    const double viewportLength =
        axisForScrollingLayoutDirection(scrollingDirection) == GestureAxis::Vertical ? static_cast<double>(usable.h) : static_cast<double>(usable.w);
    const double maxExtent = controller->calculateMaxExtent(usable, fullscreenOnOne);
    const double maxOffset = std::max(0.0, maxExtent - std::max(1.0, viewportLength));
    const double offsetBefore = controller->getOffset();
    const double requestedOffset = offsetBefore - amount;
    const double offsetAfter = std::clamp(requestedOffset, 0.0, maxOffset);

    if (std::abs(offsetAfter - offsetBefore) >= 0.001) {
        controller->setOffset(offsetAfter);
        data->recalculate(true);
        if (m_scrollGestureSession.stageTarget)
            StageController::rememberCanvasScroll(workspace, controller->getOffset());
        if (Animation::mgr())
            Animation::mgr()->frameTick();
    }

    if (traceMove) {
        std::ostringstream out;
        out << "[hymission] niri layout direct scroll dir=" << trackpadDirectionName(direction)
            << " layoutDir=" << scrollingDirectionName(scrollingDirection) << " delta=" << vectorToString(event.delta) << " primary=" << primaryDelta
            << " amount=" << amount << " offsetBefore=" << offsetBefore << " requested=" << requestedOffset << " offsetAfter=" << offsetAfter
            << " maxOffset=" << maxOffset << " maxExtent=" << maxExtent << " viewport=" << viewportLength
            << " result=" << (std::abs(offsetAfter - offsetBefore) >= 0.001 ? "moved" : "clamped");
        debugLog(out.str());
    }

    return true;
}

void OverviewController::refreshNiriScrollingOverviewAfterLayoutScroll(const char* source) {
    if (!isVisible() || m_state.phase != Phase::Active || !niriModeEnabled() || !m_state.ownerMonitor || !isScrollingWorkspace(activeLayoutWorkspace()))
        return;

    if (m_state.engine == LayoutEngine::Natural || layoutConfigForState(m_state).engine == LayoutEngine::Natural) {
        rebuildVisibleState(m_state.focusDuringOverview);
        return;
    }

    State next = buildState(m_state.ownerMonitor, m_state.collectionPolicy.requestedScope, {}, false, m_state.suppressWorkspaceStrip, m_state.focusDuringOverview);
    if (next.windows.empty())
        return;

    std::size_t updated = 0;
    m_state.slots.clear();
    for (auto& managed : m_state.windows) {
        auto it = std::find_if(next.windows.begin(), next.windows.end(), [&](const ManagedWindow& candidate) { return candidate.window == managed.window; });
        if (it == next.windows.end()) {
            m_state.slots.push_back(managed.slot);
            continue;
        }

        managed.naturalGlobal = it->naturalGlobal;
        managed.slot = it->slot;
        managed.targetGlobal = it->targetGlobal;
        managed.relayoutFromGlobal = managed.targetGlobal;
        managed.isNiriFloatingOverlay = it->isNiriFloatingOverlay;
        m_state.slots.push_back(managed.slot);
        ++updated;
    }

    if (updated == 0)
        return;

    setRelayoutInactive();

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] niri scrolling overview refresh source=" << (source ? source : "?") << " updated=" << updated;
        debugLog(out.str());
    }

    updateHoveredFromPointer(false, false, false, false, source ? source : "niri-scroll");
    damageOwnedMonitors();
}

void OverviewController::refreshAfterOfficialScrollMove(const char* source) {
    refreshNiriScrollingOverviewAfterLayoutScroll(source);
}

double OverviewController::gestureSwipeDistance() const {
    return std::max(1.0, static_cast<double>(getConfigInt(m_handle, "gestures:workspace_swipe_distance", 300)));
}

double OverviewController::gestureForceSpeedThreshold() const {
    return std::max(0.0, static_cast<double>(getConfigInt(m_handle, "gestures:workspace_swipe_min_speed_to_force", 30)));
}

bool OverviewController::gestureSwipeForeverEnabled() const {
    return getConfigInt(m_handle, "gestures:workspace_swipe_forever", 0) != 0;
}

bool OverviewController::gestureSwipeCreateNewEnabled() const {
    return getConfigInt(m_handle, "gestures:workspace_swipe_create_new", 0) != 0;
}

bool OverviewController::gestureSwipeUseRelativeEnabled() const {
    return getConfigInt(m_handle, "gestures:workspace_swipe_use_r", 0) != 0;
}

bool OverviewController::gestureSwipeDirectionLockEnabled() const {
    return getConfigInt(m_handle, "gestures:workspace_swipe_direction_lock", 0) != 0;
}

double OverviewController::gestureSwipeDirectionLockThreshold() const {
    return std::max(0.0, static_cast<double>(getConfigInt(m_handle, "gestures:workspace_swipe_direction_lock_threshold", 10)));
}

bool OverviewController::allowsWorkspaceSwitchInOverview() const {
    return !sessionLocked() && isVisible() && m_state.collectionPolicy.onlyActiveWorkspace && workspaceChangeKeepsOverviewEnabled();
}

bool OverviewController::shouldBlockWorkspaceSwitchInOverview() const {
    return !sessionLocked() && isVisible() && !m_state.collectionPolicy.onlyActiveWorkspace;
}

bool OverviewController::shouldOverrideWorkspaceNames(const State& state) const {
    if (auto* tiles=TilesController::get(); tiles && std::ranges::any_of(state.participatingMonitors,[&](const auto& m) { return tiles->enabled(m); })) return false;
    return barSingleMissionControlEnabled() && !state.collectionPolicy.onlyActiveWorkspace;
}

std::string OverviewController::workspaceStripAnchor() const {
    switch (parseWorkspaceStripAnchor(getConfigString(m_handle, "plugin:hymission:workspace_strip_anchor", "left"))) {
        case WorkspaceStripAnchor::Left:
            return "left";
        case WorkspaceStripAnchor::Right:
            return "right";
        case WorkspaceStripAnchor::Top:
        default:
            return "top";
    }
}

WorkspaceStripEmptyMode OverviewController::workspaceStripEmptyMode() const {
    return parseWorkspaceStripEmptyMode(getConfigString(m_handle, "plugin:hymission:workspace_strip_empty_mode", "existing"));
}

double OverviewController::workspaceStripThickness(const PHLMONITOR& monitor) const {
    double raw = std::max(64.0, static_cast<double>(getConfigInt(m_handle, "plugin:hymission:workspace_strip_thickness", 160)));
    if (!monitor)
        return raw;

    const bool horizontal = workspaceStripAnchor() == "top";
    const double crossLength = horizontal ? static_cast<double>(monitor->m_size.y) : static_cast<double>(monitor->m_size.x);
    const double limit = crossLength * 0.35;
    return std::clamp(raw, 64.0, std::max(64.0, limit));
}

double OverviewController::workspaceStripGap() const {
    return std::max(0.0, static_cast<double>(getConfigInt(m_handle, "plugin:hymission:workspace_strip_gap", 24)));
}

bool OverviewController::workspaceStripEnabled(const State& state) const {
    const bool forceShow = getConfigInt(m_handle, "plugin:hymission:workspace_strip_force_show", 0) != 0;
    return (state.collectionPolicy.onlyActiveWorkspace || forceShow) && !state.suppressWorkspaceStrip;
}

bool OverviewController::isStripOnlyOverviewState(const State& state) const {
    return workspaceStripEnabled(state) && state.windows.empty() && !state.stripEntries.empty();
}

bool OverviewController::shouldContinuouslyRefreshWorkspaceStripSnapshots() const {
    if (!workspaceStripEnabled(m_state))
        return false;

    if ((m_state.phase != Phase::Opening && m_state.phase != Phase::Active) || m_workspaceTransition.active)
        return false;

    // Once overview has no managed previews left, keep the strip visible but
    // stop re-rendering its snapshots every frame. The empty-state strip is
    // stable until a real workspace/window/monitor change rebuilds it.
    return !isStripOnlyOverviewState(m_state);
}

bool OverviewController::isCurrentActiveWorkspaceStripEntry(const WorkspaceStripEntry& entry) const {
    if (entry.tileId && TilesController::get()) { const auto v=TilesController::get()->view(entry.workspace); return v && v->id==entry.tileId; }
    return entry.monitor && entry.workspace && entry.monitor->m_activeWorkspace && entry.workspace == entry.monitor->m_activeWorkspace;
}

bool OverviewController::workspaceSwipeUsesVerticalAxis(const PHLWORKSPACE& workspace) const {
    if (!workspace)
        return false;

    const auto style = workspace->m_renderOffset->getStyle();
    return style == "slidevert" || style.starts_with("slidefadevert");
}

double OverviewController::workspaceSwipeViewportDistance(const PHLMONITOR& monitor, WorkspaceTransitionAxis axis) const {
    if (!monitor)
        return 1.0;

    const double gaps = static_cast<double>(getConfigInt(m_handle, "general:gaps_workspaces", 0));
    return finiteConfig((axis == WorkspaceTransitionAxis::Vertical ? static_cast<double>(monitor->m_size.y) : static_cast<double>(monitor->m_size.x)) + gaps, 1.0, 1.0, 1000000.0);
}

int OverviewController::resolveOverviewWorkspaceSwipeStep(eTrackpadGestureDirection direction, double totalDelta, double lastDelta) const {
    if (direction != TRACKPAD_GESTURE_DIR_HORIZONTAL && direction != TRACKPAD_GESTURE_DIR_VERTICAL)
        return 0;

    double adjustedTotal = totalDelta;
    double adjustedLast = lastDelta;
    if (workspaceSwipeInvertEnabled()) {
        adjustedTotal = -adjustedTotal;
        adjustedLast = -adjustedLast;
    }

    const double cancelRatio = std::clamp(getConfigFloat(m_handle, "gestures:workspace_swipe_cancel_ratio", 0.5, 0, 1), 0.0, 1.0);
    const double distanceThreshold = gestureSwipeDistance() * cancelRatio;
    const double speedThreshold = gestureForceSpeedThreshold();
    const double decisive = std::abs(adjustedLast) >= speedThreshold ? adjustedLast : adjustedTotal;

    if (std::abs(decisive) < 0.0001 || (std::abs(adjustedTotal) < distanceThreshold && std::abs(adjustedLast) < speedThreshold))
        return 0;

    return decisive < 0.0 ? -1 : 1;
}

bool OverviewController::resolveOverviewWorkspaceTargetByStep(const PHLMONITOR& monitor, int step, WorkspaceKey& workspaceId, std::string& workspaceName,
                                                              PHLWORKSPACE& workspace, bool& syntheticEmpty) const {
    workspaceId = WORKSPACE_INVALID;
    workspaceName.clear();
    workspace.reset();
    syntheticEmpty = false;

    if (!monitor || step == 0 || !monitor->m_activeWorkspace || (monitor->m_activeWorkspace->type() == Workspace::eWorkspaceType::SPECIAL))
        return false;

    const bool        useRelative = gestureSwipeUseRelativeEnabled();
    const std::string selector = step < 0 ? (useRelative ? "r-1" : "m-1") : (useRelative ? "r+1" : "m+1");
    auto              resolved = resolveWorkspaceKey(selector);

    if (resolved.id == WORKSPACE_INVALID)
        return false;

    workspaceId = resolved.id;
    workspaceName = resolved.name;
    workspace = workspaceForKey(workspaceId);

    if (step > 0 && gestureSwipeCreateNewEnabled() && (workspaceId <= workspaceKey(monitor->m_activeWorkspace) || !workspace)) {
        auto createTarget = resolveWorkspaceKey("r+1");
        if (createTarget.id == WORKSPACE_INVALID)
            return false;

        workspaceId = createTarget.id;
        workspaceName = createTarget.name.empty() ? std::to_string(createTarget.id) : createTarget.name;
        workspace = workspaceForKey(workspaceId);
        syntheticEmpty = !workspace;
        return true;
    }

    if (workspaceId == workspaceKey(monitor->m_activeWorkspace))
        return false;

    if (!workspace && !gestureSwipeCreateNewEnabled())
        return false;

    syntheticEmpty = !workspace;
    return true;
}

bool OverviewController::switchOverviewWorkspaceByStep(int step) {
    PHLMONITOR monitor = Desktop::focusState()->monitor();
    if (!monitor || !containsHandle(m_state.participatingMonitors, monitor))
        monitor = m_state.ownerMonitor;
    if (!monitor)
        return false;

    return startOverviewWorkspaceTransitionByStep(monitor, step, WorkspaceTransitionMode::TimedCommit);
}

void OverviewController::restoreWorkspaceNameOverrides() {
    for (auto it = m_workspaceNameBackups.rbegin(); it != m_workspaceNameBackups.rend(); ++it) {
        if (!it->workspace)
            continue;

        it->workspace->rename(it->name);
    }

    m_workspaceNameBackups.clear();
}

void OverviewController::applyWorkspaceNameOverrides(const State& state) {
    restoreWorkspaceNameOverrides();

    if (!shouldOverrideWorkspaceNames(state))
        return;

    const auto backupAndRename = [&](const PHLWORKSPACE& workspace, const std::string& name) {
        if (!workspace || workspace->displayName() == name)
            return;

        const auto alreadyBackedUp = std::ranges::any_of(m_workspaceNameBackups, [&](const WorkspaceNameBackup& backup) { return backup.workspace == workspace; });
        if (!alreadyBackedUp) {
            m_workspaceNameBackups.push_back({
                .workspace = workspace,
                .name = workspace->displayName(),
            });
        }

        workspace->rename(name);
    };

    const bool collapseBar = barSingleMissionControlEnabled();
    PHLWORKSPACE primaryWorkspace;
    if (state.ownerMonitor && state.ownerMonitor->m_activeWorkspace && containsHandle(state.managedWorkspaces, state.ownerMonitor->m_activeWorkspace))
        primaryWorkspace = state.ownerMonitor->m_activeWorkspace;

    if (collapseBar && primaryWorkspace) {
        for (const auto& workspace : state.managedWorkspaces) {
            if (!workspace || (workspace->type() == Workspace::eWorkspaceType::SPECIAL) || workspace == primaryWorkspace)
                continue;

            backupAndRename(workspace, std::string{MISSION_CONTROL_HIDDEN_WORKSPACE_PREFIX} + std::to_string(workspaceKey(workspace)));
        }
    }

    for (const auto& monitor : state.participatingMonitors) {
        if (!monitor || !monitor->m_activeWorkspace)
            continue;

        if (!containsHandle(state.managedWorkspaces, monitor->m_activeWorkspace))
            continue;

        if (collapseBar && primaryWorkspace && monitor->m_activeWorkspace != primaryWorkspace) {
            backupAndRename(monitor->m_activeWorkspace,
                            std::string{MISSION_CONTROL_HIDDEN_WORKSPACE_PREFIX} + std::to_string(workspaceKey(monitor->m_activeWorkspace)));
            continue;
        }

        backupAndRename(monitor->m_activeWorkspace, MISSION_CONTROL_WORKSPACE_NAME);
    }
}

void OverviewController::clearRegisteredTrackpadGestures() {
    if (!Input::Trackpad::gestures())
        return;

    for (const auto& gesture : m_registeredGestures)
        (void)Input::Trackpad::gestures()->removeGesture(gesture.fingerCount, gesture.direction, gesture.modMask, gesture.deltaScale, gesture.disableInhibit);

    m_registeredGestures.clear();
}

void OverviewController::rememberRegisteredTrackpadGesture(const GestureRegistration& gesture) {
    std::erase_if(m_registeredGestures, [&](const GestureRegistration& existing) {
        return existing.fingerCount == gesture.fingerCount && existing.direction == gesture.direction && existing.modMask == gesture.modMask &&
            existing.deltaScale == gesture.deltaScale && existing.disableInhibit == gesture.disableInhibit;
    });
    m_registeredGestures.push_back(gesture);
}

void OverviewController::replaceNativeWorkspaceGestures(const char* source) {
    if (!Input::Trackpad::gestures())
        return;

    std::size_t replaced = 0;
    for (const auto& gesture : Input::Trackpad::gestures()->m_gestures) {
        if (!gesture || !gesture->gesture || !dynamic_cast<CWorkspaceSwipeGesture*>(gesture->gesture.get()))
            continue;

        gesture->gesture = makeUnique<CHymissionWorkspaceTrackpadGesture>(gesture->direction, gesture->deltaScale);
        rememberRegisteredTrackpadGesture({
            .fingerCount = gesture->fingerCount,
            .direction = gesture->direction,
            .modMask = gesture->modMask,
            .deltaScale = gesture->deltaScale,
            .disableInhibit = gesture->disableInhibit,
        });
        ++replaced;
    }

    if (replaced > 0 && debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] replaced native workspace gestures count=" << replaced << " source=" << (source ? source : "?");
        debugLog(out.str());
    }
}

std::optional<std::string> OverviewController::handleGestureConfigHook(const std::string& keyword, const std::string& value) {
    const auto fallbackToHyprlandGesture = [&]() -> std::optional<std::string> {
        // Native gesture config is Lua-only on this branch. The plugin's Lua
        // adapter handles its own gestures; unrelated input is left alone.
        return {};
    };

    const std::string trimmedKeyword = trimCopy(keyword);
    if (!trimmedKeyword.starts_with("gesture"))
        return fallbackToHyprlandGesture();

    const std::string flags = trimmedKeyword.substr(std::string("gesture").size());
    if (flags.find_first_not_of("p") != std::string::npos)
        return fallbackToHyprlandGesture();

    const auto tokens = splitCommaTokens(value);
    if (tokens.size() < 3)
        return fallbackToHyprlandGesture();

    const auto parsedFingerCount = gestureFingerCount(tokens[0]);
    if (!parsedFingerCount)
        return std::string{"invalid gesture finger count: "} + tokens[0];
    const std::size_t fingerCount = *parsedFingerCount;

    const auto direction = Input::Trackpad::gestures()->dirForString(tokens[1]);
    const bool axisDirection = direction == TRACKPAD_GESTURE_DIR_VERTICAL || direction == TRACKPAD_GESTURE_DIR_HORIZONTAL;
    const bool scrollDirection = axisDirection || direction == TRACKPAD_GESTURE_DIR_SWIPE;
    if (!scrollDirection)
        return fallbackToHyprlandGesture();

    Input::ModifierMask modMask = Input::HL_MODIFIER_NONE;
    float       deltaScale = 1.0F;
    std::size_t actionIndex = 2;
    for (; actionIndex < tokens.size(); ++actionIndex) {
        const auto& token = tokens[actionIndex];
        if (token.starts_with("mod:")) {
            const std::string modValue = trimCopy(token.substr(4));
            modMask = modValue.empty() ? Input::ModifierMask{Input::HL_MODIFIER_NONE} : Keybinds::modMaskFromString(modValue);
            continue;
        }

        if (token.starts_with("scale:")) {
            const auto parsedScale = gestureScale(trimCopy(token.substr(6)));
            if (!parsedScale)
                return std::string{"invalid gesture scale: "} + token;
            deltaScale = *parsedScale;
            continue;
        }

        break;
    }

    if (actionIndex >= tokens.size())
        return fallbackToHyprlandGesture();

    if (axisDirection && tokens[actionIndex] == "workspace" && actionIndex + 1 == tokens.size()) {
        const bool disableInhibit = flags.contains('p');
        (void)Input::Trackpad::gestures()->removeGesture(fingerCount, direction, modMask, deltaScale, disableInhibit);
        const auto addResult =
            Input::Trackpad::gestures()->addGesture(makeUnique<CHymissionWorkspaceTrackpadGesture>(direction, deltaScale), fingerCount, direction, modMask, deltaScale, disableInhibit);
        if (!addResult.has_value())
            return addResult.error();

        rememberRegisteredTrackpadGesture({
            .fingerCount = fingerCount,
            .direction = direction,
            .modMask = modMask,
            .deltaScale = deltaScale,
            .disableInhibit = disableInhibit,
        });

        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] register workspace gesture fingers=" << fingerCount << " dir="
                << (direction == TRACKPAD_GESTURE_DIR_HORIZONTAL ? "horizontal" : "vertical") << " scale=" << deltaScale << " modMask=" << static_cast<uint32_t>(modMask)
                << " disableInhibit=" << (disableInhibit ? 1 : 0);
            debugLog(out.str());
        }

        return {};
    }

    if (tokens[actionIndex] != "dispatcher")
        return fallbackToHyprlandGesture();

    if (actionIndex + 1 >= tokens.size())
        return fallbackToHyprlandGesture();

    const std::string dispatcher = tokens[actionIndex + 1];
    const std::string dispatcherArgs = joinTokens(tokens, actionIndex + 2);
    const auto        trimmedDispatcherArgs = trimCopy(dispatcherArgs);

    if (dispatcher == "hymission:stage_toggle") {
        if (direction != TRACKPAD_GESTURE_DIR_HORIZONTAL || !trimmedDispatcherArgs.empty())
            return "hymission:stage_toggle requires horizontal direction and no arguments";
        const bool disableInhibit = flags.contains('p');
        (void)Input::Trackpad::gestures()->removeGesture(fingerCount, direction, modMask, deltaScale, disableInhibit);
        const auto result = Input::Trackpad::gestures()->addGesture(makeUnique<CHymissionStageTrackpadGesture>(deltaScale),
            fingerCount, direction, modMask, deltaScale, disableInhibit);
        if (!result.has_value())
            return result.error();
        rememberRegisteredTrackpadGesture({.fingerCount = fingerCount, .direction = direction, .modMask = modMask,
            .deltaScale = deltaScale, .disableInhibit = disableInhibit});
        return {};
    }

    if (dispatcher == "hymission:scroll") {
        const auto scrollMode = parseHymissionScrollMode(trimmedDispatcherArgs);
        if (!scrollMode)
            return "hymission:scroll only supports layout; use gesture = ..., workspace for workspace swipes";

        const bool disableInhibit = flags.contains('p');
        (void)Input::Trackpad::gestures()->removeGesture(fingerCount, direction, modMask, deltaScale, disableInhibit);
        const auto addResult =
            Input::Trackpad::gestures()->addGesture(makeUnique<CHymissionScrollTrackpadGesture>(*scrollMode, direction, deltaScale), fingerCount, direction, modMask, deltaScale,
                                            disableInhibit);
        if (!addResult.has_value())
            return addResult.error();

        rememberRegisteredTrackpadGesture({
            .fingerCount = fingerCount,
            .direction = direction,
            .modMask = modMask,
            .deltaScale = deltaScale,
            .disableInhibit = disableInhibit,
        });

        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] register niri scroll gesture fingers=" << fingerCount << " dir="
                << (direction == TRACKPAD_GESTURE_DIR_SWIPE ? "swipe" : direction == TRACKPAD_GESTURE_DIR_HORIZONTAL ? "horizontal" : "vertical")
                << " mode=" << trimmedDispatcherArgs << " scale=" << deltaScale << " modMask=" << static_cast<uint32_t>(modMask) << " disableInhibit=" << (disableInhibit ? 1 : 0);
            debugLog(out.str());
        }

        return {};
    }

    if (!axisDirection)
        return fallbackToHyprlandGesture();

    GestureDispatcherKind dispatcherKind;
    if (dispatcher == "hymission:toggle") {
        dispatcherKind = GestureDispatcherKind::Toggle;
    } else if (dispatcher == "hymission:open") {
        dispatcherKind = GestureDispatcherKind::Open;
    } else {
        return fallbackToHyprlandGesture();
    }

    bool         recommand = false;
    ScopeOverride requestedScopeValue = ScopeOverride::Default;
    if (trimmedDispatcherArgs == "recommand" || trimmedDispatcherArgs == "recommend") {
        if (dispatcherKind != GestureDispatcherKind::Toggle)
            return "gesture recommand is only supported with hymission:toggle";

        recommand = true;
    } else {
        std::string scopeError;
        const auto  requestedScope = parseScopeOverride(dispatcherArgs, scopeError);
        if (!requestedScope)
            return scopeError;

        requestedScopeValue = *requestedScope;
    }

    const bool disableInhibit = flags.contains('p');
    (void)Input::Trackpad::gestures()->removeGesture(fingerCount, direction, modMask, deltaScale, disableInhibit);
    const auto addResult =
        Input::Trackpad::gestures()->addGesture(makeUnique<CHymissionTrackpadGesture>(dispatcherKind, requestedScopeValue, recommand, direction, deltaScale), fingerCount, direction,
                                        modMask, deltaScale, disableInhibit);
    if (!addResult.has_value())
        return addResult.error();

    rememberRegisteredTrackpadGesture({
        .fingerCount = fingerCount,
        .direction = direction,
        .modMask = modMask,
        .deltaScale = deltaScale,
        .disableInhibit = disableInhibit,
    });

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] register gesture fingers=" << fingerCount << " dir=" << (direction == TRACKPAD_GESTURE_DIR_HORIZONTAL ? "horizontal" : "vertical")
            << " dispatcher=" << dispatcher << " args=" << dispatcherArgs
            << " recommand=" << (recommand ? 1 : 0)
            << " scale=" << deltaScale << " modMask=" << static_cast<uint32_t>(modMask) << " disableInhibit=" << (disableInhibit ? 1 : 0);
        debugLog(out.str());
    }

    return {};
}

bool OverviewController::beginTrackpadGesture(bool openOnly, ScopeOverride requestedScope, bool recommand, eTrackpadGestureDirection direction,
                                              const IPointer::SSwipeUpdateEvent& event, float deltaScale) {
    if (sessionLocked())
        return false;

    if (m_state.phase == Phase::Closing || m_state.phase == Phase::ClosingSettle)
        return false;

    const bool opening = !isVisible() || openOnly || m_state.phase == Phase::Opening;
    const double initialDelta = normalizedGestureDelta(event, direction, deltaScale, gestureInvertVerticalEnabled());
    const int    initialDirectionSign = signedUnit(initialDelta);

    if (recommand) {
        if (openOnly || initialDirectionSign == 0)
            return false;

        const bool currentlyVisible = isVisible();
        ScopeOverride compactScope = ScopeOverride::OnlyCurrentWorkspace;
        ScopeOverride initialScope = ScopeOverride::Default;
        double       initialSignedProgress = 0.0;
        bool         gestureOpening = true;
        bool         allowTransfer = false;
        int          directionSign = initialDirectionSign;

        if (currentlyVisible) {
            initialScope = m_state.collectionPolicy.requestedScope;
            const int currentSign = recommandScopeSign(initialScope);
            // `recommand` always uses `onlycurrentworkspace` as its compact side,
            // regardless of the config-driven default scope.
            initialSignedProgress = visualProgress() * static_cast<double>(currentSign);
            allowTransfer = resolveRecommandVisibleGestureMode(currentSign, initialDirectionSign) == RecommandVisibleGestureMode::TransferCapable;
            gestureOpening = false;

            if (m_state.phase == Phase::Active && m_state.relayoutActive) {
                for (auto& managed : m_state.windows) {
                    managed.targetGlobal = currentPreviewRect(managed);
                    managed.relayoutFromGlobal = managed.targetGlobal;
                }
                setRelayoutInactive();
            }

            prepareGestureCloseExitGeometry();
        } else {
            const auto monitor = ::State::monitorState()->query().vec(Pointer::mgr()->position()).run();
            if (!monitor)
                return false;

            const auto initialScopeTarget = initialDirectionSign > 0 ? ScopeOverride::ForceAll : compactScope;
            initialScope = initialScopeTarget;
            requestedScope = initialScopeTarget;
            directionSign = recommandScopeSign(initialScopeTarget);

            m_suppressInitialHoverUpdate = true;
            beginOpen(monitor, initialScopeTarget);
            m_suppressInitialHoverUpdate = false;
            if (!isVisible())
                return false;
        }

        m_gestureSession = {
            .active = true,
            .recommand = true,
            .startedVisible = currentlyVisible,
            .opening = gestureOpening,
            .allowRecommandTransfer = allowTransfer,
            .requestedScope = currentlyVisible ? initialScope : requestedScope,
            .initialScope = initialScope,
            .compactScope = compactScope,
            .direction = direction,
            .directionSign = directionSign,
            .openness = currentlyVisible ? std::abs(initialSignedProgress) : visualProgress(),
            .signedProgress = initialSignedProgress,
            .lastAlignedSpeed = 0.0,
            .deltaScale = deltaScale,
        };

        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] recommand gesture begin openness=" << m_gestureSession.openness << " signed=" << m_gestureSession.signedProgress
                << " transfer=" << (m_gestureSession.allowRecommandTransfer ? 1 : 0) << " scale=" << deltaScale << " dir="
                << (direction == TRACKPAD_GESTURE_DIR_HORIZONTAL ? "horizontal" : "vertical");
            debugLog(out.str());
        }

        updateTrackpadGesture(event);
        damageOwnedMonitors();
        return true;
    }

    if (openOnly && isVisible())
        return false;

    // Keeping overview open across workspace changes only affects native workspace swipes.
    // The plugin's own toggle gesture must still be able to close the visible overview.
    if (initialDirectionSign == 0 || (opening && initialDelta <= 0.0)) {
        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] gesture ignored mode=" << (opening ? "open" : "close") << " delta=" << initialDelta
                << " dir=" << (direction == TRACKPAD_GESTURE_DIR_HORIZONTAL ? "horizontal" : "vertical");
            debugLog(out.str());
        }
        return false;
    }

    if (opening) {
        if (!isVisible()) {
            const auto monitor = ::State::monitorState()->query().vec(Pointer::mgr()->position()).run();
            if (!monitor)
                return false;

            m_suppressInitialHoverUpdate = true;
            beginOpen(monitor, requestedScope);
            m_suppressInitialHoverUpdate = false;
            if (!isVisible())
                return false;
        }
    } else {
        if (m_state.phase == Phase::Active && m_state.relayoutActive) {
            for (auto& managed : m_state.windows) {
                managed.targetGlobal = currentPreviewRect(managed);
                managed.relayoutFromGlobal = managed.targetGlobal;
            }
            setRelayoutInactive();
        }

        prepareGestureCloseExitGeometry();
    }

    m_gestureSession = {
        .active = true,
        .opening = opening,
        .requestedScope = opening ? requestedScope : m_state.collectionPolicy.requestedScope,
        .direction = direction,
        .directionSign = opening ? 1 : initialDirectionSign,
        .openness = visualProgress(),
        .lastAlignedSpeed = 0.0,
        .deltaScale = deltaScale,
    };

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] gesture begin mode=" << (opening ? "open" : "close") << " openness=" << m_gestureSession.openness << " scale=" << deltaScale
            << " dir=" << (direction == TRACKPAD_GESTURE_DIR_HORIZONTAL ? "horizontal" : "vertical");
        debugLog(out.str());
    }

    updateTrackpadGesture(event);
    damageOwnedMonitors();
    return true;
}

void OverviewController::updateTrackpadGesture(const IPointer::SSwipeUpdateEvent& event) {
    if (sessionLocked())
        return;

    if (!m_gestureSession.active)
        return;

    const double delta = normalizedGestureDelta(event, m_gestureSession.direction, m_gestureSession.deltaScale, gestureInvertVerticalEnabled());
    const double alignedDelta = delta * static_cast<double>(m_gestureSession.directionSign);

    if (m_gestureSession.recommand) {
        m_gestureSession.lastAlignedSpeed = alignedDelta;
        const double deltaProgress = alignedDelta / gestureSwipeDistance();
        constexpr double MAX_STAGE_PROGRESS = 1.0 + RECOMMAND_STAGE_TRANSFER;

        const auto syncCurrentScopeProgress = [&] {
            m_gestureSession.openness = clampUnit(std::abs(m_gestureSession.signedProgress));
            m_gestureSession.opening = !(m_gestureSession.startedVisible && m_gestureSession.requestedScope == m_gestureSession.initialScope);
        };

        const auto enterScope = [&](ScopeOverride requestedScope, int sign, double openness) -> bool {
            if (m_state.collectionPolicy.requestedScope != requestedScope) {
                if (!retargetGestureScope(requestedScope))
                    return false;

                m_gestureSession.startedVisible = false;
            }

            m_gestureSession.requestedScope = requestedScope;
            m_gestureSession.hiddenGapProgress = 0.0;
            m_gestureSession.signedProgress = static_cast<double>(sign) * clampUnit(openness);
            m_gestureSession.openness = clampUnit(openness);
            m_gestureSession.opening = true;
            m_gestureSession.allowRecommandTransfer = false;
            m_gestureSession.directionSign = sign;
            return true;
        };

        const int currentSign = recommandScopeSign(m_gestureSession.requestedScope);
        const double sideSpaceDelta = static_cast<double>(m_gestureSession.opening ? currentSign : -currentSign) * deltaProgress;

        // Crossing through the hidden workspace should leave a small transfer
        // gap before the opposite scope starts opening.
        if (std::abs(m_gestureSession.hiddenGapProgress) > 0.0001) {
            const double projectedGap = std::clamp(m_gestureSession.hiddenGapProgress + sideSpaceDelta, -MAX_STAGE_PROGRESS, MAX_STAGE_PROGRESS);
            const int    projectedGapSign = signedUnit(projectedGap);

            if (projectedGapSign == 0) {
                m_gestureSession.hiddenGapProgress = 0.0;
                m_gestureSession.signedProgress = 0.0;
                m_gestureSession.openness = 0.0;
            } else if (projectedGapSign == currentSign) {
                m_gestureSession.hiddenGapProgress = 0.0;
                m_gestureSession.signedProgress = static_cast<double>(currentSign) * clampUnit(std::abs(projectedGap));
                syncCurrentScopeProgress();
            } else if (!m_gestureSession.allowRecommandTransfer) {
                m_gestureSession.hiddenGapProgress = 0.0;
                m_gestureSession.signedProgress = 0.0;
                m_gestureSession.openness = 0.0;
            } else if (std::abs(projectedGap) < RECOMMAND_STAGE_TRANSFER) {
                m_gestureSession.hiddenGapProgress = projectedGap;
                m_gestureSession.signedProgress = 0.0;
                m_gestureSession.openness = 0.0;
            } else {
                const auto targetScope = projectedGapSign > 0 ? ScopeOverride::ForceAll : m_gestureSession.compactScope;
                const double targetOpenness = std::abs(projectedGap) - RECOMMAND_STAGE_TRANSFER;
                if (!enterScope(targetScope, projectedGapSign, targetOpenness))
                    return;
            }
        } else {
            const double projectedProgress = std::clamp(m_gestureSession.signedProgress + sideSpaceDelta, -MAX_STAGE_PROGRESS, MAX_STAGE_PROGRESS);
            const int    projectedSign = signedUnit(projectedProgress);

            if (projectedSign == 0) {
                m_gestureSession.signedProgress = 0.0;
                m_gestureSession.openness = 0.0;
            } else if (projectedSign == currentSign) {
                m_gestureSession.signedProgress = static_cast<double>(currentSign) * clampUnit(std::abs(projectedProgress));
                syncCurrentScopeProgress();
            } else if (!m_gestureSession.allowRecommandTransfer) {
                m_gestureSession.hiddenGapProgress = 0.0;
                m_gestureSession.signedProgress = 0.0;
                m_gestureSession.openness = 0.0;
            } else {
                const double overflow = std::abs(projectedProgress);
                if (overflow < RECOMMAND_STAGE_TRANSFER) {
                    m_gestureSession.signedProgress = 0.0;
                    m_gestureSession.hiddenGapProgress = static_cast<double>(projectedSign) * overflow;
                    m_gestureSession.openness = 0.0;
                } else {
                    const auto targetScope = projectedSign > 0 ? ScopeOverride::ForceAll : m_gestureSession.compactScope;
                    const double targetOpenness = overflow - RECOMMAND_STAGE_TRANSFER;
                    if (!enterScope(targetScope, projectedSign, targetOpenness))
                        return;
                }
            }
        }

        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] recommand gesture update openness=" << m_gestureSession.openness << " signed=" << m_gestureSession.signedProgress
                << " gap=" << m_gestureSession.hiddenGapProgress << " aligned=" << alignedDelta << " scope=";
            switch (m_gestureSession.requestedScope) {
                case ScopeOverride::ForceAll:
                    out << "forceall";
                    break;
                case ScopeOverride::OnlyCurrentWorkspace:
                    out << "onlycurrentworkspace";
                    break;
                case ScopeOverride::Default:
                default:
                    out << "default";
                    break;
            }
            debugLog(out.str());
        }

        damageOwnedMonitors();
        return;
    }

    m_gestureSession.lastAlignedSpeed = alignedDelta;
    m_gestureSession.openness = clampUnit(m_gestureSession.openness + (m_gestureSession.opening ? alignedDelta : -alignedDelta) / gestureSwipeDistance());

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] gesture update openness=" << m_gestureSession.openness << " aligned=" << alignedDelta;
        debugLog(out.str());
    }

    damageOwnedMonitors();
}

void OverviewController::settleGestureAnimation(bool opening, double openness) {
    // Sample before clearing gesture ownership: the phase's stored progress
    // can differ from the last finger frame, including at zero openness.
    std::vector<std::pair<PHLWINDOW, stage::OverviewEndpoint>> samples;
    for (auto& managed : m_state.windows) {
        const auto mon = managed.targetMonitor;
        if (!mon)
            continue;
        const Rect output{mon->m_position.x, mon->m_position.y, mon->m_size.x, mon->m_size.y};
        const auto frame = stageTransitionFrame(managed.window, mon).value_or(stage::EdgeFrame{stage::edgeViewport(output, 0, 0), output});
        samples.emplace_back(managed.window, stage::OverviewEndpoint{currentPreviewRect(managed), frame.viewport, frame.clip});
        if (opening && !m_gestureSession.opening) {
            // Cancel a close along its prepared Stage scene, not an older
            // opening scene from before the user selected another workspace.
            managed.stageOpeningGlobal = managed.exitGlobal;
            managed.stageOpeningEndpoint = managed.stageClosingEndpoint;
        }
    }
    m_gestureSession = {};
    m_deactivatePending = false;
    if (!opening) {
        clearPostCloseDispatcher();
        m_state.pendingExitFocus = m_state.focusBeforeOpen;
        m_state.closeMode = m_state.focusBeforeOpen ? CloseMode::Normal : CloseMode::Abort;
        if (m_state.focusBeforeOpen && m_state.focusBeforeOpen->mapped())
            commitOverviewExitFocus(m_state.focusBeforeOpen);
        for (auto& managed : m_state.windows)
            managed.exitGlobal = liveGlobalRectForWindow(managed.window);
        applyOffscreenExitAnimationEndpoints(m_state, m_state.pendingExitFocus ? m_state.pendingExitFocus->m_workspace : PHLWORKSPACE{});
    }
    for (auto& managed : m_state.windows) {
        for (const auto& [window, sample] : samples) {
            if (window != managed.window)
                continue;
            managed.stageTransitionStart = sample;
            managed.stageTransitionStartProgress = openness;
            managed.stageTransitionOpening = opening;
            break;
        }
    }
    m_state.phase = opening ? Phase::Opening : Phase::Closing;
    m_state.animationProgress = 0.0;
    m_state.animationFromVisual = openness;
    m_state.animationToVisual = opening ? 1.0 : 0.0;
    m_state.animationStart = {};
    damageOwnedMonitors();
}

void OverviewController::endTrackpadGesture(bool cancelled) {
    if (sessionLocked())
        return;

    if (!m_gestureSession.active)
        return;

    const GestureSession gesture = m_gestureSession;

    if (gesture.recommand) {
        const double speedThreshold = gestureForceSpeedThreshold();
        const int    commitDirection =
            resolveRecommandGestureCommitDirection(gesture.signedProgress, gesture.opening, gesture.lastAlignedSpeed, speedThreshold, cancelled);

        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] recommand gesture end cancelled=" << (cancelled ? 1 : 0) << " target=" << commitDirection << " openness=" << gesture.openness
                << " signed=" << gesture.signedProgress << " lastAligned=" << gesture.lastAlignedSpeed;
            debugLog(out.str());
        }

        if (commitDirection == 0) {
            if (!gesture.opening) {
                beginClose(CloseMode::Normal, gesture.openness, true);
                return;
            }

            settleGestureAnimation(false, gesture.openness);
            return;
        }

        const auto targetScope = commitDirection > 0 ? ScopeOverride::ForceAll : gesture.compactScope;
        if (m_state.collectionPolicy.requestedScope != targetScope && !retargetGestureScope(targetScope)) {
            m_gestureSession = {};
            return;
        }

        settleGestureAnimation(true, gesture.openness);
        return;
    }

    const double speedThreshold = gestureForceSpeedThreshold();
    const bool   commit = resolveOverviewGestureCommit(gesture.opening, gesture.openness, gesture.lastAlignedSpeed, speedThreshold, cancelled);

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] gesture end mode=" << (gesture.opening ? "open" : "close") << " cancelled=" << (cancelled ? 1 : 0) << " commit=" << (commit ? 1 : 0)
            << " openness=" << gesture.openness << " lastAligned=" << gesture.lastAlignedSpeed;
        debugLog(out.str());
    }

    if (!gesture.opening && commit) {
        beginClose(CloseMode::Normal, gesture.openness, true);
        return;
    }

    settleGestureAnimation(!gesture.opening || commit, gesture.openness);
}

bool OverviewController::suppressScrollGestureHardFitForAlgorithm(void* algorithm, bool hardInput) const {
    // Recalculate(UNKNOWN) hard-fits the focused column even with follow_focus=0.
    // Match the algorithm, not the focused target: a recalc can use a target from
    // another workspace. Stage canvas gestures write this same native offset.
    const auto workspace = m_scrollGestureSession.workspace.lock();
    return !sessionLocked() && suppressScrollGestureHardFit(m_scrollGestureSession.active, m_scrollGestureSession.route == ScrollGestureRoute::Layout,
                                                            workspace && scrollingAlgorithmForWorkspace(workspace) == algorithm, hardInput);
}

bool OverviewController::beginScrollGesture(HymissionScrollMode mode, eTrackpadGestureDirection direction, const IPointer::SSwipeUpdateEvent& event, float deltaScale) {
    if (sessionLocked())
        return false;

    m_scrollGestureSession = {};
    const auto stageWorkspace = isVisible() ? std::optional<PHLWORKSPACE>{} : StageController::hoveredScrollWorkspace();
    m_scrollGestureSession.stageTarget = stageWorkspace.has_value();
    if (stageWorkspace)
        m_scrollGestureSession.stageWorkspace = *stageWorkspace;

    const auto phaseName = [this]() {
        switch (m_state.phase) {
            case Phase::Inactive: return "inactive";
            case Phase::Opening: return "opening";
            case Phase::Active: return "active";
            case Phase::ClosingSettle: return "closing_settle";
            case Phase::Closing: return "closing";
        }
        return "unknown";
    };

    if (debugLogsEnabled()) {
        const auto layoutDirection = scrollingLayoutDirection();
        const auto workspace = scrollGestureWorkspace();
        std::ostringstream out;
        out << "[hymission] scroll gesture begin request mode=" << (mode == HymissionScrollMode::Layout ? "layout" : "unknown")
            << " dir=" << trackpadDirectionName(direction) << " gestureAxis=" << gestureAxisName(gestureAxisForDirection(direction))
            << " layoutDir=" << scrollingDirectionName(layoutDirection) << " layoutAxis=" << gestureAxisName(axisForScrollingLayoutDirection(layoutDirection))
            << " delta=" << vectorToString(event.delta) << " scale=" << deltaScale << " phase=" << phaseName() << " visible=" << (isVisible() ? 1 : 0)
            << " overviewGestureActive=" << (m_gestureSession.active ? 1 : 0) << " workspace=" << (workspace ? workspace->displayName() : std::string{"<none>"})
            << " workspaceScrolling=" << (isScrollingWorkspace(workspace) ? 1 : 0);
        debugLog(out.str());
    }

    const auto reject = [&](const char* reason) {
        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] scroll gesture reject reason=" << reason;
            debugLog(out.str());
        }
        m_scrollGestureSession = {};
        return false;
    };

    if (mode != HymissionScrollMode::Layout)
        return reject("unsupported-mode");

    if (m_gestureSession.active)
        return reject("overview-gesture-active");

    if (m_state.phase == Phase::Closing || m_state.phase == Phase::ClosingSettle)
        return reject("overview-closing");

    const bool overviewVisible = isVisible();
    if (overviewVisible && (!niriModeEnabled() || m_state.phase != Phase::Active))
        return reject("overview-visible");

    const auto workspace = scrollGestureWorkspace();
    if (!workspace)
        return reject("no-scroll-workspace");
    if (Fullscreen::controller()->hasFullscreen(workspace))
        return reject("fullscreen-active");

    if (!canScrollActiveLayoutWithGesture(direction))
        return reject("axis-mismatch");

    if (!isScrollingWorkspace(workspace))
        return reject("active-workspace-not-scrolling");

    const bool scrollingFollowFocusWasOverridden = m_scrollingFollowFocusOverridden;
    if (!stageWorkspace)
        setScrollingFollowFocusOverride(true);

    m_scrollGestureSession = {
        .active = true,
        .mode = mode,
        .route = ScrollGestureRoute::Layout,
        .direction = direction,
        .deltaScale = deltaScale,
        .skipNextUpdate = true,
        .restoreScrollingFollowFocus =
            scrollGestureOwnsFollowFocusRestore(stageWorkspace.has_value(), scrollingFollowFocusWasOverridden, m_scrollingFollowFocusOverridden,
                                                m_restoreScrollingFollowFocusAfterScrollMouseMove),
        .stageTarget = stageWorkspace.has_value(),
        .stageWorkspace = stageWorkspace ? *stageWorkspace : PHLWORKSPACE{},
        .workspace = workspace,
    };

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] scroll gesture accepted route=layout dir=" << trackpadDirectionName(direction) << " scale=" << deltaScale
            << " stageTarget=" << (stageWorkspace ? 1 : 0) << " workspace=" << workspace->displayName()
            << " suppressScrollingFollowFocus=" << (m_scrollGestureSession.restoreScrollingFollowFocus ? 1 : 0);
        debugLog(out.str());
    }

    // Transfer the deferred restore to this session across libinput restarts.
    if (m_scrollGestureSession.restoreScrollingFollowFocus)
        m_restoreScrollingFollowFocusAfterScrollMouseMove = false;

    if (!scrollActiveLayoutByGestureDelta(event, direction, deltaScale)) {
        if (m_scrollGestureSession.restoreScrollingFollowFocus)
            setScrollingFollowFocusOverride(false);
        return reject("initial-layout-scroll-failed");
    }
    refreshNiriScrollingOverviewAfterLayoutScroll("scroll-begin");

    return true;
}

void OverviewController::updateScrollGesture(const IPointer::SSwipeUpdateEvent& event) {
    if (sessionLocked())
        return;

    if (!m_scrollGestureSession.active)
        return;

    if (m_scrollGestureSession.skipNextUpdate) {
        m_scrollGestureSession.skipNextUpdate = false;
        return;
    }

    switch (m_scrollGestureSession.route) {
        case ScrollGestureRoute::Layout:
            (void)scrollActiveLayoutByGestureDelta(event, m_scrollGestureSession.direction, m_scrollGestureSession.deltaScale);
            refreshNiriScrollingOverviewAfterLayoutScroll("scroll-update");
            break;
        case ScrollGestureRoute::None:
        default:
            break;
    }
}

void OverviewController::endScrollGesture(bool cancelled) {
    if (sessionLocked())
        return;

    if (!m_scrollGestureSession.active)
        return;

    const bool deferScrollingFollowFocusRestore = m_scrollGestureSession.restoreScrollingFollowFocus;
    const bool forceInputRefocus = !isVisible() && !cancelled && !m_scrollGestureSession.stageTarget &&
        m_scrollGestureSession.route == ScrollGestureRoute::Layout;

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] scroll gesture end cancelled=" << (cancelled ? 1 : 0) << " samples=" << m_scrollGestureSession.debugSamples
            << " deferScrollingFollowFocusRestore=" << (deferScrollingFollowFocusRestore ? 1 : 0)
            << " forceInputRefocus=" << (forceInputRefocus ? 1 : 0);
        debugLog(out.str());
    }

    m_scrollGestureSession = {};

    if (forceInputRefocus && Input::mgr()) {
        if (debugLogsEnabled())
            debugLog("[hymission] scroll gesture end force input refocus");
        Input::mgr()->refocus();
    }

    if (deferScrollingFollowFocusRestore)
        m_restoreScrollingFollowFocusAfterScrollMouseMove = true;
}

bool OverviewController::beginOverviewWorkspaceSwipeGesture(eTrackpadGestureDirection direction) {
    if (sessionLocked())
        return false;

    if (!isVisible() || !allowsWorkspaceSwitchInOverview() || m_gestureSession.active || m_state.phase != Phase::Active || m_workspaceTransition.active)
        return false;

    PHLMONITOR monitor = Desktop::focusState()->monitor();
    if (!monitor || !containsHandle(m_state.participatingMonitors, monitor))
        monitor = m_state.ownerMonitor;
    if (!monitor)
        return false;

    m_workspaceSwipeGesture = {
        .active = true,
        .monitor = monitor,
        .direction = direction,
    };

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] overview workspace swipe begin monitor=" << monitor->m_name << " dir="
            << (direction == TRACKPAD_GESTURE_DIR_HORIZONTAL ? "horizontal" : direction == TRACKPAD_GESTURE_DIR_VERTICAL ? "vertical" : "other");
        debugLog(out.str());
    }

    return true;
}

bool OverviewController::beginOverviewWorkspaceTransition(const PHLMONITOR& monitor, WorkspaceKey workspaceId, std::string workspaceName, PHLWORKSPACE workspace,
                                                         bool syntheticEmpty, WorkspaceTransitionMode mode) {
    if (!monitor || !isVisible() || m_state.phase != Phase::Active)
        return false;

    if (syntheticEmpty && !canCreateOverviewWorkspace(monitor))
        return false;

    if (m_state.relayoutActive) {
        for (auto& managed : m_state.windows) {
            managed.targetGlobal = currentPreviewRect(managed);
            managed.relayoutFromGlobal = managed.targetGlobal;
        }
        setRelayoutInactive();
    }

    State source = m_state;
    source.phase = Phase::Active;
    source.relayoutActive = false;
    source.relayoutProgress = 1.0;
    source.relayoutStart = {};
    for (auto& managed : source.windows) {
        if (const auto* currentManaged = managedWindowFor(m_state, managed.window, false))
            managed.targetGlobal = currentPreviewRect(*currentManaged);
        managed.relayoutFromGlobal = managed.targetGlobal;
    }

    uint64_t transitionTile = 0;
    if (auto* tiles=TilesController::get();tiles && tiles->enabled(monitor) && source.collectionPolicy.onlyActiveWorkspace)
        for (const auto& view:tiles->views(monitor)) if (view.focused) { transitionTile=view.id;break; }
    const auto anchorMonitor = m_state.ownerMonitor ? m_state.ownerMonitor : monitor;
    std::vector<WorkspaceOverride> overrides = {{
        .tileId = transitionTile,
        .monitorId = monitor->m_id,
        .workspace = workspace,
        .workspaceId = workspaceId,
        .workspaceName = std::move(workspaceName),
        .syntheticEmpty = syntheticEmpty,
    }};

    State target = buildState(anchorMonitor, m_state.collectionPolicy.requestedScope, overrides, true, false, {}, &m_state);
    if (target.participatingMonitors.empty())
        return false;

    if (workspace)
        target.ownerWorkspace = workspace;

    target.phase = Phase::Active;
    target.focusBeforeOpen = m_state.focusBeforeOpen;
    target.closeMode = m_state.closeMode;
    target.pendingExitFocus = m_state.pendingExitFocus;
    target.relayoutActive = false;
    target.relayoutProgress = 1.0;
    target.relayoutStart = {};

    const auto transitionWorkspace = monitor->m_activeWorkspace ? monitor->m_activeWorkspace : source.ownerWorkspace;
    const auto transitionAxis = workspaceSwipeUsesVerticalAxis(transitionWorkspace) ? WorkspaceTransitionAxis::Vertical : WorkspaceTransitionAxis::Horizontal;

    m_workspaceTransition = {
        .active = true,
        .monitor = monitor,
        .tileId = transitionTile,
        .gestureDirection = m_workspaceSwipeGesture.direction,
        .axis = transitionAxis,
        .mode = mode,
        .distance = workspaceSwipeViewportDistance(monitor, transitionAxis),
        .delta = 0.0,
        .step = workspaceId > workspaceKey(monitor->m_activeWorkspace) ? 1 : -1,
        .initialDirection = 0,
        .avgSpeed = 0.0,
        .speedPoints = 0,
        .targetWorkspaceId = workspaceId,
        .targetWorkspaceName = overrides.front().workspaceName,
        .targetWorkspaceSyntheticEmpty = syntheticEmpty,
        .sourceState = std::move(source),
        .targetState = std::move(target),
        .animationFromDelta = 0.0,
        .animationToDelta = 0.0,
        .animationProgress = 0.0,
        .animationStart = {},
    };

    if (transitionTile && transitionAxis==WorkspaceTransitionAxis::Horizontal)
        for (const auto& view:TilesController::get()->views(monitor)) if (view.id==transitionTile)
            m_workspaceTransition.distance=std::max(1.0,view.allocation.w+static_cast<double>(getConfigInt(m_handle,"general:gaps_workspaces",0)));
    if (mode == WorkspaceTransitionMode::TimedCommit)
        m_workspaceTransition.animationToDelta = static_cast<double>(m_workspaceTransition.step) * m_workspaceTransition.distance;

    armWorkspaceTransitionRenderState();

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] overview workspace transition begin monitor=" << monitor->m_name << " targetId=" << workspaceId
            << " synthetic=" << (syntheticEmpty ? 1 : 0) << " mode="
            << (mode == WorkspaceTransitionMode::Gesture ? "gesture" : mode == WorkspaceTransitionMode::TimedCommit ? "commit" : "revert")
            << " axis=" << (m_workspaceTransition.axis == WorkspaceTransitionAxis::Vertical ? "vertical" : "horizontal");
        debugLog(out.str());
    }

    damageOwnedMonitors();
    return true;
}

bool OverviewController::beginExternalOverviewWorkspaceTransition(const PHLWORKSPACE& workspace) {
    if (!workspace || (workspace->type() == Workspace::eWorkspaceType::SPECIAL) || !allowsWorkspaceSwitchInOverview() || m_workspaceTransition.active || m_gestureSession.active ||
        m_state.phase != Phase::Active)
        return false;

    const auto previousWorkspace = m_state.ownerWorkspace;
    if (!previousWorkspace || previousWorkspace == workspace || (previousWorkspace->type() == Workspace::eWorkspaceType::SPECIAL))
        return false;

    auto monitor = workspace->m_monitor.lock();
    if (!monitor && m_state.ownerMonitor && m_state.ownerMonitor->m_activeWorkspace == workspace)
        monitor = m_state.ownerMonitor;
    if (!monitor)
        monitor = Desktop::focusState()->monitor();
    if (!monitor || !containsHandle(m_state.participatingMonitors, monitor) || monitor->m_activeWorkspace != workspace)
        return false;

    int step = workspaceKey(workspace) > workspaceKey(previousWorkspace) ? 1 : -1;
    if (shouldWrapWorkspaceIds(workspaceKey(workspace), workspaceKey(previousWorkspace)))
        step = -step;

    if (!beginOverviewWorkspaceTransition(monitor, workspaceKey(workspace), workspace->displayName(), workspace, false, WorkspaceTransitionMode::TimedCommit))
        return false;

    m_workspaceTransition.step = step;
    m_workspaceTransition.initialDirection = 0;
    m_workspaceTransition.delta = 0.0;
    m_workspaceTransition.animationFromDelta = 0.0;
    m_workspaceTransition.animationToDelta = static_cast<double>(step) * m_workspaceTransition.distance;
    m_workspaceTransition.animationProgress = 0.0;
    m_workspaceTransition.animationStart = {};

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] external workspace change converted to overview transition previous=" << debugWorkspaceLabel(previousWorkspace)
            << " target=" << debugWorkspaceLabel(workspace) << " step=" << step;
        debugLog(out.str());
    }

    damageOwnedMonitors();
    return true;
}

bool OverviewController::canCreateOverviewWorkspace(const PHLMONITOR& monitor) const {
    if (!m_state.collectionPolicy.onlyActiveWorkspace)
        return true;

    // Do not extend an empty edge workspace again, even after lifting the
    // fingers or reopening overview. Hidden group members still count as
    // content; pinned windows follow the user and do not populate a workspace.
    return monitor && monitor->m_activeWorkspace && std::ranges::any_of(Desktop::viewState()->windows(), [&](const auto& window) {
        return window && window->mapped() && !static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED) && window->m_workspace == monitor->m_activeWorkspace;
    });
}

bool OverviewController::startOverviewWorkspaceTransitionByStep(const PHLMONITOR& monitor, int step, WorkspaceTransitionMode mode) {
    if (!allowsWorkspaceSwitchInOverview() || !monitor || step == 0)
        return false;

    WorkspaceKey targetId = WORKSPACE_INVALID;
    std::string targetName;
    PHLWORKSPACE targetWorkspace;
    bool syntheticEmpty = false;
    if (!resolveOverviewWorkspaceTargetByStep(monitor, step, targetId, targetName, targetWorkspace, syntheticEmpty))
        return false;

    // A long swipe may traverse existing workspaces, but may create at most
    // one new workspace until the fingers are lifted and a new gesture begins.
    if (m_workspaceSwipeGesture.active && !m_workspaceSwipeGesture.progress.allowsTarget(syntheticEmpty))
        return false;

    if (!beginOverviewWorkspaceTransition(monitor, targetId, std::move(targetName), targetWorkspace, syntheticEmpty, mode))
        return false;

    m_workspaceTransition.step = step < 0 ? -1 : 1;
    if (mode == WorkspaceTransitionMode::TimedCommit)
        m_workspaceTransition.animationToDelta = static_cast<double>(m_workspaceTransition.step) * m_workspaceTransition.distance;
    return true;
}

void OverviewController::updateOverviewWorkspaceSwipeGesture(double delta) {
    if (sessionLocked())
        return;

    updateOverviewWorkspaceSwipeGestureAdjusted(workspaceSwipeInvertEnabled() ? -delta : delta, false);
}

void OverviewController::setOverviewWorkspaceSwipeGestureDelta(double delta) {
    if (sessionLocked())
        return;

    updateOverviewWorkspaceSwipeGestureAdjusted(delta, true);
}

void OverviewController::updateOverviewWorkspaceSwipeGestureAdjusted(double delta, bool absolute) {
    if (sessionLocked())
        return;

    if (!m_workspaceSwipeGesture.active || !m_workspaceSwipeGesture.monitor)
        return;

    const double candidateTotal = m_workspaceSwipeGesture.progress.nextDelta(delta, absolute);
    if (std::abs(candidateTotal) < 0.0001) {
        m_workspaceSwipeGesture.progress.delta = 0.0;
        if (m_workspaceTransition.active) {
            m_workspaceTransition.delta = 0.0;
            damageOwnedMonitors();
        }
        return;
    }

    const int intendedStep = candidateTotal < 0.0 ? -1 : 1;
    if (!m_workspaceTransition.active || m_workspaceTransition.step != intendedStep) {
        if (!startOverviewWorkspaceTransitionByStep(m_workspaceSwipeGesture.monitor, intendedStep, WorkspaceTransitionMode::Gesture))
            return;
    }

    double nextGestureDelta = candidateTotal;
    if (gestureSwipeDirectionLockEnabled()) {
        if (m_workspaceTransition.initialDirection != 0 && m_workspaceTransition.initialDirection != (nextGestureDelta < 0.0 ? -1 : 1)) {
            nextGestureDelta = 0.0;
        } else if (m_workspaceTransition.initialDirection == 0 && std::abs(nextGestureDelta) > gestureSwipeDirectionLockThreshold()) {
            m_workspaceTransition.initialDirection = nextGestureDelta < 0.0 ? -1 : 1;
        }
    }

    const double gestureDistance = gestureSwipeDistance();
    nextGestureDelta = std::clamp(nextGestureDelta, -gestureDistance, gestureDistance);

    const double previousDelta = m_workspaceTransition.delta;
    m_workspaceSwipeGesture.progress.delta = nextGestureDelta;
    m_workspaceTransition.delta = (nextGestureDelta / gestureDistance) * m_workspaceTransition.distance;
    const double deltaStep = std::abs(previousDelta - m_workspaceTransition.delta);
    m_workspaceTransition.avgSpeed = (m_workspaceTransition.avgSpeed * static_cast<double>(m_workspaceTransition.speedPoints) + deltaStep) /
        static_cast<double>(m_workspaceTransition.speedPoints + 1);
    ++m_workspaceTransition.speedPoints;

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] overview workspace swipe update gestureDelta=" << m_workspaceSwipeGesture.progress.delta
            << " visualDelta=" << m_workspaceTransition.delta << " avgSpeed=" << m_workspaceTransition.avgSpeed << " step=" << m_workspaceTransition.step;
        debugLog(out.str());
    }

    damageOwnedMonitors();

    if (gestureSwipeForeverEnabled() && std::abs(m_workspaceSwipeGesture.progress.delta) >= gestureDistance - 0.5)
        requestOverviewWorkspaceTransitionCommit(true);
}

void OverviewController::endOverviewWorkspaceSwipeGesture(bool cancelled) {
    if (sessionLocked())
        return;

    const double gestureDelta = m_workspaceSwipeGesture.progress.delta;
    const bool touchActive = m_workspaceSwipeGesture.touchActive;
    m_workspaceSwipeGesture = {};

    if (!m_workspaceTransition.active)
        return;

    const double cancelRatio = std::clamp(getConfigFloat(m_handle, "gestures:workspace_swipe_cancel_ratio", 0.5, 0, 1), 0.0, 1.0);
    const double gestureDistance = gestureSwipeDistance();
    const double speedThreshold = gestureForceSpeedThreshold();
    const double visualSpeedThreshold = speedThreshold * (m_workspaceTransition.distance / gestureDistance);
    const bool revert =
        cancelled || ((std::abs(gestureDelta) < gestureDistance * cancelRatio &&
                       (speedThreshold == 0.0 || m_workspaceTransition.avgSpeed < visualSpeedThreshold)) ||
                      std::abs(gestureDelta) < 2.0);

    m_workspaceTransition.mode = revert ? WorkspaceTransitionMode::TimedRevert : WorkspaceTransitionMode::TimedCommit;
    m_workspaceTransition.animationFromDelta = m_workspaceTransition.delta;
    m_workspaceTransition.animationToDelta = revert ? 0.0 : static_cast<double>(m_workspaceTransition.step) * m_workspaceTransition.distance;
    m_workspaceTransition.animationProgress = 0.0;
    m_workspaceTransition.animationStart = {};

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] overview workspace swipe end cancelled=" << (cancelled ? 1 : 0) << " revert=" << (revert ? 1 : 0)
            << " touch=" << (touchActive ? 1 : 0) << " gestureDelta=" << gestureDelta << " visualDelta=" << m_workspaceTransition.delta
            << " avgSpeed=" << m_workspaceTransition.avgSpeed;
        debugLog(out.str());
    }

    damageOwnedMonitors();
}

void OverviewController::updateOverviewWorkspaceTransition() {
    if (sessionLocked())
        return;

    if (!m_workspaceTransition.active || m_workspaceTransition.mode == WorkspaceTransitionMode::Gesture)
        return;

    const auto now = std::chrono::steady_clock::now();
    if (m_workspaceTransition.animationStart == std::chrono::steady_clock::time_point{}) {
        m_workspaceTransition.animationStart = now;
        m_workspaceTransition.animationProgress = 0.0;
        return;
    }

    const double elapsedMs = std::chrono::duration<double, std::milli>(now - m_workspaceTransition.animationStart).count();
    m_workspaceTransition.animationProgress = clampUnit(elapsedMs / WORKSPACE_TRANSITION_DURATION_MS);
    const double eased = easeOutCubic(m_workspaceTransition.animationProgress);
    m_workspaceTransition.delta =
        m_workspaceTransition.animationFromDelta + (m_workspaceTransition.animationToDelta - m_workspaceTransition.animationFromDelta) * eased;

    if (m_workspaceTransition.animationProgress < 1.0)
        return;

    if (m_workspaceTransition.mode == WorkspaceTransitionMode::TimedRevert) {
        clearOverviewWorkspaceTransition();
        updateHoveredFromPointer(false, false, false, false, "workspace-transition-revert");
        damageOwnedMonitors();
        return;
    }

    requestOverviewWorkspaceTransitionCommit(false);
}

void OverviewController::requestOverviewWorkspaceTransitionCommit(bool followGesture) {
    if (sessionLocked())
        return;

    if (!m_workspaceTransition.active)
        return;

    if (!(Render::GL::gl() && renderContext().m_data.pMonitor)) {
        commitOverviewWorkspaceTransition(followGesture);
        return;
    }

    m_pendingWorkspaceTransitionCommitFollowGesture = m_pendingWorkspaceTransitionCommitFollowGesture || followGesture;
    if (m_workspaceTransitionCommitScheduled)
        return;
    if (!EventLoop::mgr()) {
        commitOverviewWorkspaceTransition(m_pendingWorkspaceTransitionCommitFollowGesture);
        return;
    }

    m_workspaceTransitionCommitScheduled = true;
    const auto generation = ++m_workspaceTransitionCommitGeneration;

    if (debugLogsEnabled())
        debugLog("[hymission] defer overview workspace transition commit until after render");

    m_idleTasks.post([this, generation] {
        if (g_controller != this || sessionLocked() || generation != m_workspaceTransitionCommitGeneration)
            return;

        m_workspaceTransitionCommitScheduled = false;
        if (!m_workspaceTransition.active)
            return;

        const bool followGesture = m_pendingWorkspaceTransitionCommitFollowGesture;
        m_pendingWorkspaceTransitionCommitFollowGesture = false;

        // Workspace transition commit mutates live workspace/window ownership.
        // If a frame is still rendering, reschedule instead of tearing the render
        // state mid-frame.
        if (Render::GL::gl() && renderContext().m_data.pMonitor) {
            requestOverviewWorkspaceTransitionCommit(followGesture);
            return;
        }

        commitOverviewWorkspaceTransition(followGesture);
    });
}

void OverviewController::commitOverviewWorkspaceTransition(bool followGesture) {
    if (sessionLocked())
        return;

    if (!m_workspaceTransition.active || !m_workspaceTransition.monitor)
        return;

    clearPendingWindowGeometryRetry();

    const auto transitionMonitor = m_workspaceTransition.monitor;
    auto oldWorkspace = transitionMonitor->m_activeWorkspace;
    if (m_workspaceTransition.tileId && TilesController::get())
        for (const auto& view:TilesController::get()->views(transitionMonitor)) if (view.id==m_workspaceTransition.tileId) oldWorkspace=view.workspace;
    const auto targetWorkspaceId = m_workspaceTransition.targetWorkspaceId;
    const bool targetWorkspaceSyntheticEmpty = m_workspaceTransition.targetWorkspaceSyntheticEmpty;
    const auto targetWorkspaceName = m_workspaceTransition.targetWorkspaceName;
    State      next = m_workspaceTransition.targetState;

    auto targetWorkspace = workspaceForKey(targetWorkspaceId);
    if (!targetWorkspace && targetWorkspaceSyntheticEmpty) {
        // Recheck live content: windows may close or move during the gesture.
        if (!canCreateOverviewWorkspace(transitionMonitor)) {
            clearOverviewWorkspaceTransition();
            damageOwnedMonitors();
            return;
        }
        targetWorkspace = createWorkspaceForKey(targetWorkspaceId, transitionMonitor->m_id, targetWorkspaceName);
    }
    if (!targetWorkspace) {
        clearOverviewWorkspaceTransition();
        damageOwnedMonitors();
        return;
    }

    if (followGesture && m_workspaceSwipeGesture.active)
        m_workspaceSwipeGesture.progress.committed(targetWorkspaceSyntheticEmpty);

    const bool temporarilyDisabledAnimations = !m_animationsEnabledOverridden;
    if (temporarilyDisabledAnimations)
        setAnimationsEnabledOverride(true);

    m_rebuildVisibleStateAfterWorkspaceTransitionCommit = false;
    {
        ScopedFlag applyingWorkspaceTransitionCommit(m_applyingWorkspaceTransitionCommit);

        if (m_workspaceTransition.tileId && TilesController::get())
            (void)TilesController::get()->activate(transitionMonitor,m_workspaceTransition.tileId,targetWorkspace);
        else
            transitionMonitor->changeWorkspace(targetWorkspace, static_cast<Monitor::eWorkspaceChangeProps>(Monitor::WORKSPACE_CHANGE_INTERNAL | Monitor::WORKSPACE_CHANGE_NO_MOUSE_MOVE | Monitor::WORKSPACE_CHANGE_NO_FOCUS));

        if (oldWorkspace && oldWorkspace != targetWorkspace) {
            for (const auto& window : Desktop::viewState()->windows()) {
                if (!window || window->m_workspace != oldWorkspace || !static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED))
                    continue;

                // Match Hyprland's native changeworkspace ordering: the monitor's
                // active workspace flips first, then pinned windows follow.
                window->layoutTarget()->assignToSpace(targetWorkspace->space());
            }
        }

        // `internal=true` skips Hyprland's workspace IN animation, so the target
        // workspace can retain its old off-screen renderOffset (e.g. +/- one
        // monitor height). Normalize it immediately or the new active workspace
        // remains visually shifted after the overview transition commits.
        targetWorkspace->m_renderOffset->setValueAndWarp(Vector2D{});
        targetWorkspace->m_alpha->setValueAndWarp(1.F);
        Layout::mgr()->recalculateMonitor(transitionMonitor);
        if (Animation::mgr())
            Animation::mgr()->frameTick();

        if (targetWorkspaceSyntheticEmpty || !containsHandle(next.managedWorkspaces, targetWorkspace) || next.ownerWorkspace != targetWorkspace) {
            const auto rebuildMonitor = m_state.ownerMonitor ? m_state.ownerMonitor : transitionMonitor;
            const std::vector<WorkspaceOverride> overrides = {{
                .tileId = m_workspaceTransition.tileId,
                .monitorId = transitionMonitor->m_id,
                .workspace = targetWorkspace,
                .workspaceId = targetWorkspaceId,
                .workspaceName = targetWorkspaceName,
                .syntheticEmpty = false,
            }};

            if (State rebuilt = buildState(rebuildMonitor, m_state.collectionPolicy.requestedScope, overrides, true, false, {}, &next); !rebuilt.participatingMonitors.empty())
                next = std::move(rebuilt);
        }

        next.phase = Phase::Active;
        next.focusBeforeOpen = m_state.focusBeforeOpen;
        next.pendingExitFocus = m_state.pendingExitFocus;
        next.closeMode = m_state.closeMode;
        next.relayoutActive = false;
        next.relayoutProgress = 1.0;
        next.relayoutStart = {};

        clearOverviewWorkspaceTransition(targetWorkspace);
        carryOverWorkspaceStripSnapshots(next, m_state);
        m_state = std::move(next);
        // The target state was built before the monitor switched, so its strip
        // still marks the workspace we just left as active.
        (void)refreshWorkspaceStripActivity();
        sendSearchResultCount();
        applyWorkspaceNameOverrides(m_state);
        refreshWorkspaceStripSnapshots();
        if (const auto focused = Desktop::focusState()->window()) {
            const auto focusedIt =
                std::find_if(m_state.windows.begin(), m_state.windows.end(), [&](const ManagedWindow& managed) { return managed.window == focused; });
            if (focusedIt != m_state.windows.end()) {
                m_state.selectedIndex = static_cast<std::size_t>(std::distance(m_state.windows.begin(), focusedIt));
                m_state.focusDuringOverview = focused;
            }
        }

        emitWorkspaceActiveEvents(targetWorkspace);
    }

    if (temporarilyDisabledAnimations)
        setAnimationsEnabledOverride(false);

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] overview workspace transition commit target=" << targetWorkspace->displayName() << " followGesture=" << (followGesture ? 1 : 0);
        debugLog(out.str());
    }

    if (m_rebuildVisibleStateAfterWorkspaceTransitionCommit) {
        m_rebuildVisibleStateAfterWorkspaceTransitionCommit = false;
        rebuildVisibleState();
    } else {
        updateHoveredFromPointer(false, false, false, false, "workspace-transition-commit");
    }
    damageOwnedMonitors();
}

void OverviewController::armWorkspaceTransitionRenderState() {
    restoreWorkspaceTransitionRenderState();

    if (!m_workspaceTransition.active)
        return;

    std::vector<PHLWORKSPACE> workspaces;
    const auto appendWorkspace = [&](const PHLWORKSPACE& workspace) {
        if (!workspace || containsHandle(workspaces, workspace))
            return;
        workspaces.push_back(workspace);
    };

    for (const auto& workspace : m_workspaceTransition.sourceState.managedWorkspaces)
        appendWorkspace(workspace);
    for (const auto& workspace : m_workspaceTransition.targetState.managedWorkspaces)
        appendWorkspace(workspace);

    m_workspaceTransitionRenderStateBackups.reserve(workspaces.size());
    for (const auto& workspace : workspaces) {
        m_workspaceTransitionRenderStateBackups.push_back({
            .workspace = workspace,
            .visible = workspace->visible(),
            .forceRendering = workspace->m_forceRendering,
            .renderOffsetValue = workspace->m_renderOffset->value(),
            .renderOffsetGoal = workspace->m_renderOffset->goal(),
            .alphaValue = workspace->m_alpha->value(),
            .alphaGoal = workspace->m_alpha->goal(),
        });

        workspace->setVisible(true);
        workspace->m_forceRendering = true;
        workspace->m_renderOffset->setValueAndWarp(Vector2D{});
        *workspace->m_renderOffset = Vector2D{};
        workspace->m_alpha->setValueAndWarp(1.F);
        *workspace->m_alpha = 1.F;
    }

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] arm workspace transition render state count=" << m_workspaceTransitionRenderStateBackups.size();
        debugLog(out.str());
    }
}

void OverviewController::restoreWorkspaceTransitionRenderState(const PHLWORKSPACE& committedWorkspace) {
    for (const auto& backup : m_workspaceTransitionRenderStateBackups) {
        if (!backup.workspace)
            continue;

        if (committedWorkspace) {
            const auto workspaceMonitor = backup.workspace->m_monitor.lock();
            const bool activeOnMonitor = workspaceMonitor && (workspaceMonitor->m_activeWorkspace == backup.workspace || (TilesController::get() && TilesController::get()->presented(backup.workspace)));
            const bool committed = backup.workspace == committedWorkspace;

            backup.workspace->setVisible(committed || activeOnMonitor);
            backup.workspace->m_forceRendering = activeOnMonitor && !committed ? backup.forceRendering : false;

            if (backup.workspace->visible() && !committed) {
                backup.workspace->m_renderOffset->setValueAndWarp(backup.renderOffsetValue);
                if (backup.renderOffsetGoal != backup.renderOffsetValue)
                    *backup.workspace->m_renderOffset = backup.renderOffsetGoal;
                backup.workspace->m_alpha->setValueAndWarp(backup.alphaValue);
                if (std::abs(backup.alphaGoal - backup.alphaValue) > 0.0001F)
                    *backup.workspace->m_alpha = backup.alphaGoal;
            } else {
                backup.workspace->m_renderOffset->setValueAndWarp(Vector2D{});
                *backup.workspace->m_renderOffset = Vector2D{};
                backup.workspace->m_alpha->setValueAndWarp(1.F);
                *backup.workspace->m_alpha = 1.F;
            }
            continue;
        }

        backup.workspace->setVisible(backup.visible);
        backup.workspace->m_forceRendering = backup.forceRendering;
        backup.workspace->m_renderOffset->setValueAndWarp(backup.renderOffsetValue);
        if (backup.renderOffsetGoal != backup.renderOffsetValue)
            *backup.workspace->m_renderOffset = backup.renderOffsetGoal;
        backup.workspace->m_alpha->setValueAndWarp(backup.alphaValue);
        if (std::abs(backup.alphaGoal - backup.alphaValue) > 0.0001F)
            *backup.workspace->m_alpha = backup.alphaGoal;
    }

    m_workspaceTransitionRenderStateBackups.clear();
}

void OverviewController::armOverviewRenderState(const State& state) {
    restoreOverviewRenderState();

    if (state.collectionPolicy.onlyActiveWorkspace)
        return;

    std::vector<PHLWORKSPACE> workspaces;
    workspaces.reserve(state.managedWorkspaces.size());
    const auto appendWorkspace = [&](const PHLWORKSPACE& workspace) {
        if (!workspace || containsHandle(workspaces, workspace))
            return;
        workspaces.push_back(workspace);
    };

    for (const auto& workspace : state.managedWorkspaces)
        appendWorkspace(workspace);

    m_overviewRenderStateBackups.reserve(workspaces.size());
    for (const auto& workspace : workspaces) {
        m_overviewRenderStateBackups.push_back({
            .workspace = workspace,
            .visible = workspace->visible(),
            .forceRendering = workspace->m_forceRendering,
            .renderOffsetValue = workspace->m_renderOffset->value(),
            .renderOffsetGoal = workspace->m_renderOffset->goal(),
            .alphaValue = workspace->m_alpha->value(),
            .alphaGoal = workspace->m_alpha->goal(),
        });

        workspace->setVisible(true);
        workspace->m_forceRendering = true;
        workspace->m_renderOffset->setValueAndWarp(Vector2D{});
        *workspace->m_renderOffset = Vector2D{};
        workspace->m_alpha->setValueAndWarp(1.F);
        *workspace->m_alpha = 1.F;
    }

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] arm overview render state count=" << m_overviewRenderStateBackups.size();
        debugLog(out.str());
    }
}

void OverviewController::restoreOverviewRenderState() {
    for (const auto& backup : m_overviewRenderStateBackups) {
        if (!backup.workspace)
            continue;

        const auto workspaceMonitor = backup.workspace->m_monitor.lock();
        const bool activeRegular = workspaceMonitor && (workspaceMonitor->m_activeWorkspace == backup.workspace || (TilesController::get() && TilesController::get()->presented(backup.workspace)));
        const bool activeSpecial = workspaceMonitor && workspaceMonitor->m_activeSpecialWorkspace == backup.workspace;
        const bool activeOnMonitor = activeRegular || activeSpecial;

        // Real focus may switch workspaces while all-scope overview is open, so restore
        // visibility from the compositor's current active workspace, not the opening snapshot.
        backup.workspace->setVisible(activeOnMonitor);
        backup.workspace->m_forceRendering = activeOnMonitor ? backup.forceRendering : false;
        backup.workspace->m_renderOffset->setValueAndWarp(Vector2D{});
        *backup.workspace->m_renderOffset = Vector2D{};
        // Hidden workspaces must stay transparent even if native rendering
        // briefly admits them through its animation/force-rendering paths.
        backup.workspace->m_alpha->setValueAndWarp(activeOnMonitor ? 1.F : 0.F);
    }

    m_overviewRenderStateBackups.clear();
}

void OverviewController::clearOverviewWorkspaceTransition(const PHLWORKSPACE& committedWorkspace) {
    restoreWorkspaceTransitionRenderState(committedWorkspace);
    clearPendingWindowGeometryRetry();
    m_workspaceTransitionCommitScheduled = false;
    m_pendingWorkspaceTransitionCommitFollowGesture = false;
    ++m_workspaceTransitionCommitGeneration;
    m_workspaceTransition = {};
}

SDispatchResult OverviewController::startOverviewWorkspaceTransitionForDispatcher(const std::string& args, bool currentMonitorOnly) {
    if (m_workspaceTransition.active)
        return {};

    if (m_state.phase != Phase::Active)
        return {};

    const auto monitor = Desktop::focusState()->monitor();
    if (!monitor || !monitor->m_activeWorkspace)
        return {.success = false, .error = "no active monitor for overview workspace transition"};

    if (!allowsWorkspaceSwitchInOverview())
        return {.success = false, .error = "overview workspace transition unavailable"};

    WorkspaceKey targetId = WORKSPACE_INVALID;
    std::string targetName;
    PHLWORKSPACE targetWorkspace;
    bool syntheticEmpty = false;

    if (currentMonitorOnly) {
        auto [workspaceId, workspaceName, isAutoID] = resolveWorkspaceKey(args);
        if (workspaceId == WORKSPACE_INVALID)
            return {.success = false, .error = "focusWorkspaceOnCurrentMonitor invalid workspace!"};

        targetId = workspaceId;
        targetName = workspaceName;
        targetWorkspace = workspaceForKey(targetId);
        if (targetWorkspace && targetWorkspace->m_monitor.lock() != monitor)
            return {.success = false, .error = "focusWorkspaceOnCurrentMonitor workspace is on another monitor"};
        syntheticEmpty = !targetWorkspace;
    } else {
        const auto currentWorkspace = monitor->m_activeWorkspace;
        if (!currentWorkspace)
            return {.success = false, .error = "Last monitor not found"};

        auto resolveWorkspaceToChange = [&](std::string value) -> WorkspaceKeyName {
            if (!value.starts_with("previous"))
                return resolveWorkspaceKey(value);

            const bool perMonitor = value.contains("_per_monitor");
            const auto previous = perMonitor ? previousWorkspaceKey(currentWorkspace, monitor) :
                                               previousWorkspaceKey(currentWorkspace);
            if (previous.id == -1 || previous.id == workspaceKey(currentWorkspace))
                return {.id = WORKSPACE_NOT_CHANGED};

            if (const auto existing = workspaceForKey(previous.id); existing)
                return {.id = workspaceKey(existing), .name = existing->displayName()};

            return {.id = previous.id, .name = previous.name.empty() ? std::to_string(previous.id) : previous.name};
        };

        static auto PBACKANDFORTH = CConfigValue<Config::INTEGER>("binds:workspace_back_and_forth");
        const bool explicitPrevious = args.contains("previous");
        const auto resolved = resolveWorkspaceToChange(args);
        if (resolved.id == WORKSPACE_INVALID)
            return {.success = false, .error = "Error in changeworkspace, invalid value"};
        if (resolved.id == WORKSPACE_NOT_CHANGED)
            return {};

        const auto previousWorkspace = args.contains("_per_monitor") ? previousWorkspaceKey(currentWorkspace, monitor) :
                                                                       previousWorkspaceKey(currentWorkspace);
        const bool targetCurrent = resolved.id == workspaceKey(currentWorkspace);
        if (targetCurrent && ((!*PBACKANDFORTH && !explicitPrevious) || previousWorkspace.id == -1))
            return {.success = false, .error = "Previous workspace doesn't exist"};

        targetId = targetCurrent ? previousWorkspace.id : resolved.id;
        targetName = targetCurrent ? (previousWorkspace.name.empty() ? std::to_string(previousWorkspace.id) : previousWorkspace.name) : resolved.name;
        targetWorkspace = workspaceForKey(targetId);
        if (targetWorkspace && (targetWorkspace->type() == Workspace::eWorkspaceType::SPECIAL))
            return {.success = false, .error = "overview workspace transition does not support special workspaces"};
        if (targetWorkspace && targetWorkspace->m_monitor.lock() != monitor)
            return {.success = false, .error = "overview workspace transition requires workspace on current monitor"};
        syntheticEmpty = !targetWorkspace;
    }

    if (!beginOverviewWorkspaceTransition(monitor, targetId, targetName, targetWorkspace, syntheticEmpty, WorkspaceTransitionMode::TimedCommit))
        return {.success = false, .error = "failed to start overview workspace transition"};

    return {};
}

void OverviewController::setInputFollowMouseOverride(bool disable) {
    if (disable) {
        if (m_inputFollowMouseOverridden)
            return;

        m_inputFollowMouseBackup = getConfigInt(m_handle, "input:follow_mouse", 0);
        const auto err = setConfigKeyword("input:follow_mouse", "0");
        if (!err.empty()) {
            notify("[hymission] failed to disable input:follow_mouse", CHyprColor(1.0, 0.2, 0.2, 1.0), 4000);
            return;
        }

        m_inputFollowMouseOverridden = true;
        return;
    }

    if (!m_inputFollowMouseOverridden)
        return;

    const auto err = setConfigKeyword("input:follow_mouse", std::to_string(m_inputFollowMouseBackup));
    if (!err.empty()) {
        notify("[hymission] failed to restore input:follow_mouse", CHyprColor(1.0, 0.2, 0.2, 1.0), 4000);
        return;
    }

    m_inputFollowMouseOverridden = false;
}

void OverviewController::setScrollingFollowFocusOverride(bool disable) {
    if (!disable && m_restoreScrollingFollowFocusAfterScrollMouseMove)
        m_restoreScrollingFollowFocusAfterScrollMouseMove = false;

    if (!hasScrollingWorkspace() && !isScrollingWorkspace(activeLayoutWorkspace()))
        return;

    if (disable) {
        if (m_scrollingFollowFocusOverridden)
            return;

        m_scrollingFollowFocusBackup = getConfigInt(m_handle, "scrolling:follow_focus", 0);
        const auto err = setConfigKeyword("scrolling:follow_focus", "0");
        if (!err.empty()) {
            notify("[hymission] failed to disable scrolling:follow_focus", CHyprColor(1.0, 0.2, 0.2, 1.0), 4000);
            return;
        }

        m_scrollingFollowFocusOverridden = true;
        return;
    }

    if (!m_scrollingFollowFocusOverridden)
        return;

    const auto err = setConfigKeyword("scrolling:follow_focus", std::to_string(m_scrollingFollowFocusBackup));
    if (!err.empty()) {
        notify("[hymission] failed to restore scrolling:follow_focus", CHyprColor(1.0, 0.2, 0.2, 1.0), 4000);
        return;
    }

    m_scrollingFollowFocusOverridden = false;
}

void OverviewController::setAnimationsEnabledOverride(bool disable, std::optional<std::chrono::milliseconds> restoreDelay) {
    if (disable) {
        if (!m_animationsEnabledOverridden) {
            m_animationsEnabledBackup = getConfigInt(m_handle, "animations:enabled", 1);
            if (m_animationsEnabledBackup == 0)
                return;

            const auto err = setConfigKeyword("animations:enabled", "0");
            if (!err.empty()) {
                notify("[hymission] failed to disable animations:enabled", CHyprColor(1.0, 0.2, 0.2, 1.0), 4000);
                return;
            }

            m_animationsEnabledOverridden = true;
            if (debugLogsEnabled())
                debugLog("[hymission] disabled animations:enabled");
        }

        if (m_animationsEnabledOverridden && restoreDelay) {
            if (!m_animationsEnabledRestoreTimer) {
                m_animationsEnabledRestoreTimer = makeShared<EventLoop::CEventLoopTimer>(
                    *restoreDelay,
                    [this](SP<EventLoop::CEventLoopTimer> self, void* data) { setAnimationsEnabledOverride(false); },
                    nullptr);
                EventLoop::mgr()->addTimer(m_animationsEnabledRestoreTimer);
            } else {
                m_animationsEnabledRestoreTimer->updateTimeout(*restoreDelay);
            }

            if (debugLogsEnabled()) {
                std::ostringstream out;
                out << "[hymission] animations restore scheduled in " << restoreDelay->count() << "ms";
                debugLog(out.str());
            }
        }

        return;
    }

    if (m_animationsEnabledRestoreTimer) {
        EventLoop::mgr()->removeTimer(m_animationsEnabledRestoreTimer);
        m_animationsEnabledRestoreTimer.reset();
    }

    if (!m_animationsEnabledOverridden)
        return;

    const auto err = setConfigKeyword("animations:enabled", std::to_string(m_animationsEnabledBackup));
    if (!err.empty()) {
        notify("[hymission] failed to restore animations:enabled", CHyprColor(1.0, 0.2, 0.2, 1.0), 4000);
        return;
    }

    m_animationsEnabledOverridden = false;
    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] restored animations:enabled=" << m_animationsEnabledBackup;
        debugLog(out.str());
    }
}

void OverviewController::releaseAllHooks() {
    for (auto** hook : {&m_captureOverviewMonitorHook, &m_saveOverviewMirrorHook}) {
        if (*hook)
            hooks::remove(m_handle, *hook);
        *hook = nullptr;
    }
    for (auto** hook : {&m_surfaceTexBoxHook, &m_surfaceBoundingBoxHook, &m_surfaceOpaqueRegionHook, &m_surfaceVisibleRegionHook, &m_surfaceDrawHook, &m_surfaceNeedsLiveBlurHook, &m_surfaceNeedsPrecomputeBlurHook, &m_shouldRenderWindowHook, &m_effectiveAlphaHook, &m_rendererDrawElementHook, &m_borderDrawHook, &m_shadowDrawHook, &m_customShadowHook, &m_groupBarDrawHook, &m_calculateUVForSurfaceHook, &m_workspaceSwipeBeginFunctionHook, &m_workspaceSwipeUpdateFunctionHook, &m_workspaceSwipeEndFunctionHook, &m_unifiedWorkspaceSwipeBeginFunctionHook, &m_unifiedWorkspaceSwipeUpdateFunctionHook, &m_unifiedWorkspaceSwipeEndFunctionHook, &m_scrollMoveGestureBeginFunctionHook, &m_scrollMoveGestureUpdateFunctionHook, &m_scrollMoveGestureEndFunctionHook, &m_decorationGradientHook, &m_renderLayerHook}) {
        if (*hook) hooks::remove(m_handle,*hook);
        *hook=nullptr;
    }
    m_surfaceTexBoxOriginal=nullptr;
    m_surfaceBoundingBoxOriginal=nullptr;
    m_surfaceOpaqueRegionOriginal=nullptr;
    m_surfaceVisibleRegionOriginal=nullptr;
    m_surfaceDrawOriginal=nullptr;
    m_surfaceNeedsLiveBlurOriginal=nullptr;
    m_surfaceNeedsPrecomputeBlurOriginal=nullptr;
    m_shouldRenderWindowOriginal=nullptr;
    m_effectiveAlphaOriginal=nullptr;
    m_rendererDrawElementOriginal=nullptr;
    m_renderLayerOriginal=nullptr;
    m_borderDrawOriginal=nullptr;
    m_shadowDrawOriginal=nullptr;
    m_groupBarDrawOriginal=nullptr;
    m_calculateUVForSurfaceOriginal=nullptr;
    m_customShadowOriginal=nullptr;
    m_workspaceSwipeBeginOriginal=nullptr;
    m_workspaceSwipeUpdateOriginal=nullptr;
    m_workspaceSwipeEndOriginal=nullptr;
    m_unifiedWorkspaceSwipeBeginOriginal=nullptr;
    m_unifiedWorkspaceSwipeUpdateOriginal=nullptr;
    m_unifiedWorkspaceSwipeEndOriginal=nullptr;
    m_scrollMoveGestureBeginOriginal=nullptr;
    m_scrollMoveGestureUpdateOriginal=nullptr;
    m_scrollMoveGestureEndOriginal=nullptr;
    if (m_scrollFocusFunctionHook)
        hooks::remove(m_handle, m_scrollFocusFunctionHook);
    m_scrollFocusFunctionHook = nullptr;
    scrollFocusOriginal = nullptr;
    decorationGradientOriginal=nullptr;
}

bool OverviewController::initFailed(const std::string& reason) {
    m_initError = reason;
    releaseAllHooks();
    actionHooks::remove(m_handle);
    if (auto* tiles=TilesController::get()) tiles->fail(reason);
    notify(reason, CHyprColor(1.0, 0.2, 0.2, 1.0), 4000);
    return false;
}

bool OverviewController::installHooks() {
    static_assert(std::is_same_v<SaveOverviewMirrorFn, decltype(&hkSaveOverviewMirror)>);
    HYMISSION_NATIVE_HOOK_ABI(SaveOverviewMirrorFn, Render::GL::CHyprOpenGLImpl, Render::GL::CHyprOpenGLImpl, saveBufferForMirror);
    static_assert(std::is_same_v<CaptureOverviewMonitorFn, decltype(&hkCaptureOverviewMonitor)>);
    HYMISSION_NATIVE_HOOK_ABI(CaptureOverviewMonitorFn, Screenshare::CScreenshareFrame, Screenshare::CScreenshareFrame, renderMonitor);
    static_assert(std::is_same_v<SurfaceGetTexBoxFn, decltype(&hkSurfaceTexBox)>);
    static_assert(std::is_same_v<SurfaceBoundingBoxFn, decltype(&hkSurfaceBoundingBox)>);
    static_assert(std::is_same_v<SurfaceOpaqueRegionFn, decltype(&hkSurfaceOpaqueRegion)>);
    static_assert(std::is_same_v<SurfaceVisibleRegionFn, decltype(&hkSurfaceVisibleRegion)>);
    static_assert(std::is_same_v<SurfaceDrawFn, decltype(&hkSurfaceDraw)>);
    static_assert(std::is_same_v<SurfaceBlurNeedsFn, decltype(&hkSurfaceNeedsLiveBlur)>);
    static_assert(std::is_same_v<ShouldRenderWindowFn, decltype(&hkShouldRenderWindow)>);
    HYMISSION_NATIVE_HOOK_ABI(ShouldRenderWindowFn, Desktop::View::CWindowPresentation, Desktop::View::CWindowPresentation, visibleOn);
    static_assert(std::is_same_v<EffectiveAlphaFn, decltype(&hkEffectiveAlpha)>);
    static_assert(std::is_same_v<RendererDrawElementFn, decltype(&hkRendererDrawElement)>);
    static_assert(std::is_same_v<RenderLayerFn, decltype(&hkRenderLayer)>);
    HYMISSION_NATIVE_HOOK_ABI(RenderLayerFn, Render::IHyprRenderer, OverviewRendererMembers, renderLayer);
    static_assert(std::is_same_v<CustomShadowFn, decltype(&hkCustomShadow)>);
    HYMISSION_NATIVE_HOOK_ABI(CustomShadowFn, Render::GL::CHyprGLRenderer, Render::GL::CHyprGLRenderer, drawShadow);
    static_assert(std::is_same_v<BorderDrawFn, decltype(&hkBorderDraw)>);
    static_assert(std::is_same_v<CalculateUVForSurfaceFn, decltype(&hkCalculateUVForSurface)>);
    static_assert(std::is_same_v<WorkspaceSwipeBeginFn, decltype(&hkWorkspaceSwipeBegin)>);
    static_assert(std::is_same_v<WorkspaceSwipeUpdateFn, decltype(&hkWorkspaceSwipeUpdate)>);
    static_assert(std::is_same_v<WorkspaceSwipeEndFn, decltype(&hkWorkspaceSwipeEnd)>);
    static_assert(std::is_same_v<UnifiedWorkspaceSwipeBeginFn, decltype(&hkUnifiedWorkspaceSwipeBegin)>);
    static_assert(std::is_same_v<UnifiedWorkspaceSwipeUpdateFn, decltype(&hkUnifiedWorkspaceSwipeUpdate)>);
    static_assert(std::is_same_v<UnifiedWorkspaceSwipeEndFn, decltype(&hkUnifiedWorkspaceSwipeEnd)>);
    static_assert(std::is_same_v<ScrollMoveGestureBeginFn, decltype(&hkScrollMoveGestureBegin)>);
    static_assert(std::is_same_v<ScrollMoveGestureUpdateFn, decltype(&hkScrollMoveGestureUpdate)>);
    static_assert(std::is_same_v<ScrollMoveGestureEndFn, decltype(&hkScrollMoveGestureEnd)>);
    static_assert(std::is_same_v<ScrollFocusFn, decltype(&hkScrollFocus)>);
    HYMISSION_NATIVE_HOOK_ABI(ScrollFocusFn, Layout::Tiled::CScrollingAlgorithm, Layout::Tiled::CScrollingAlgorithm, focusOnInput);
    static_assert(std::is_same_v<BorderDrawFn, decltype(&hkShadowDraw)>);
    static_assert(std::is_same_v<BorderDrawFn, decltype(&hkGroupBarDraw)>);
    static_assert(std::is_same_v<SurfaceBlurNeedsFn, decltype(&hkSurfaceNeedsPrecomputeBlur)>);
    if (!actionHooks::install(m_handle, this))
        return initFailed("[hymission] failed to hook Actions fullscreen/workspace functions");
    if (!hookFunction("renderState", "CAnimatedDecorationGradient::renderState() const", m_decorationGradientHook,
                      hooks::target(&hookDecorationGradient)) || !m_decorationGradientHook->hook())
        return initFailed("[hymission] failed to hook CAnimatedDecorationGradient::renderState");
    decorationGradientOriginal = reinterpret_cast<DecorationGradientFn>(m_decorationGradientHook->m_original);

    const auto attach = [&](const char* name, const char* signature, hooks::Lease*& hook, auto& original, auto thunk) {
        const auto target = hooks::findSymbol(hooks::findFunctions(m_handle, name), signature, true);
        if (!target)
            return false;
        hook = hooks::create(m_handle, target, hooks::target(thunk));
        if (!hook || !hook->hook())
            return false;
        original = reinterpret_cast<std::remove_reference_t<decltype(original)>>(hook->m_original);
        return true;
    };
    if (!attach("saveBufferForMirror", "Render::GL::CHyprOpenGLImpl::saveBufferForMirror(Render::CRenderContext&, Hyprutils::Math::CBox const&)",
                m_saveOverviewMirrorHook, m_saveOverviewMirrorOriginal, &hkSaveOverviewMirror) ||
        !attach("renderMonitor", "Screenshare::CScreenshareFrame::renderMonitor(Render::CRenderContext&)",
                m_captureOverviewMonitorHook, m_captureOverviewMonitorOriginal, &hkCaptureOverviewMonitor))
        return initFailed("[hymission] failed to attach overview screenshare protection");

    const auto activateOptionalHook = [&](hooks::Lease*& hook, auto& original, const char* label) {
        if (!hook)
            return;

        if (!hook->hook()) {
            if (debugLogsEnabled()) {
                std::ostringstream out;
                out << "[hymission] optional hook activation failed: " << label;
                debugLog(out.str());
            }
            hooks::remove(m_handle, hook);
            hook = nullptr;
            original = nullptr;
            return;
        }

        using OriginalT = std::remove_reference_t<decltype(original)>;
        original = reinterpret_cast<OriginalT>(hook->m_original);
    };

    if (!hookFunction("visibleOn", "Desktop::View::CWindowPresentation::visibleOn(Hyprutils::Memory::CSharedPointer<Monitor::CMonitor>) const",
                      m_shouldRenderWindowHook, hooks::target(&hkShouldRenderWindow))) {
        return initFailed("[hymission] failed to hook CWindowPresentation::visibleOn(monitor)");
    }

    if (!hookFunction("renderPresentation", "Desktop::View::CWindowPresentation::renderPresentation(Render::eSceneMode) const", m_effectiveAlphaHook,
                      hooks::target(&hkEffectiveAlpha))) {
        return initFailed("[hymission] failed to hook CWindow::effectiveAlpha for expanded groups");
    }

    (void)hookFunction("renderLayer", std::vector<std::string>{"IHyprRenderer::renderLayer(", "CHyprRenderer::renderLayer("}, m_renderLayerHook,
                       hooks::target(&hkRenderLayer));

    (void)hookFunction("draw",
                       std::vector<std::string>{
                           "Render::IHyprRenderer::draw(Render::CRenderContext&, Hyprutils::Memory::CWeakPointer<IPassElement>, Hyprutils::Math::CRegion const&)",
                           "Render::IHyprRenderer::draw(Render::CRenderContext&, Hyprutils::Memory::CWeakPointer<IPassElement>, Hyprutils::Math::CRegion const&)"},
                       m_rendererDrawElementHook, hooks::target(&hkRendererDrawElement));

    if (!hookFunction("getTexBox", "CSurfacePassElement::getTexBox()", m_surfaceTexBoxHook, hooks::target(&hkSurfaceTexBox))) {
        return initFailed("[hymission] failed to hook getTexBox");
    }

    if (!hookFunction("boundingBox", "CSurfacePassElement::boundingBox(Render::CRenderContext&)", m_surfaceBoundingBoxHook, hooks::target(&hkSurfaceBoundingBox))) {
        return initFailed("[hymission] failed to hook boundingBox");
    }

    if (!hookFunction("opaqueRegion", "CSurfacePassElement::opaqueRegion(Render::CRenderContext&)", m_surfaceOpaqueRegionHook, hooks::target(&hkSurfaceOpaqueRegion))) {
        return initFailed("[hymission] failed to hook opaqueRegion");
    }

    if (!hookFunction("visibleRegion", "CSurfacePassElement::visibleRegion(Render::CRenderContext&, bool&)", m_surfaceVisibleRegionHook, hooks::target(&hkSurfaceVisibleRegion))) {
        return initFailed("[hymission] failed to hook visibleRegion");
    }

    if (!hookFunction("draw", "IPassElement::draw(Render::CRenderContext&)", m_surfaceDrawHook, hooks::target(&hkSurfaceDraw))) {
        return initFailed("[hymission] failed to hook surface draw");
    }

    if (!hookFunction("needsLiveBlur", "CSurfacePassElement::needsLiveBlur(Render::CRenderContext&)", m_surfaceNeedsLiveBlurHook, hooks::target(&hkSurfaceNeedsLiveBlur))) {
        return initFailed("[hymission] failed to hook surface needsLiveBlur");
    }

    if (!hookFunction("needsPrecomputeBlur", "CSurfacePassElement::needsPrecomputeBlur(Render::CRenderContext&)", m_surfaceNeedsPrecomputeBlurHook,
                      hooks::target(&hkSurfaceNeedsPrecomputeBlur))) {
        return initFailed("[hymission] failed to hook surface needsPrecomputeBlur");
    }

    if (!hookFunction("draw", "CHyprBorderDecoration::draw(Render::CRenderContext&, Hyprutils::Memory::CSharedPointer<Monitor::CMonitor>, float const&, Render::SWindowRenderPresentation const&)", m_borderDrawHook, hooks::target(&hkBorderDraw))) {
        return initFailed("[hymission] failed to hook border decoration draw");
    }

    if (!hookFunction("draw", "CHyprDropShadowDecoration::draw(Render::CRenderContext&, Hyprutils::Memory::CSharedPointer<Monitor::CMonitor>, float const&, Render::SWindowRenderPresentation const&)", m_shadowDrawHook, hooks::target(&hkShadowDraw))) {
        return initFailed("[hymission] failed to hook shadow decoration draw");
    }

    if (!hookFunction("drawShadow", "Render::GL::CHyprGLRenderer::drawShadow(Render::CRenderContext&, Hyprutils::Math::CBox const&, Math::SCornerRadii, float, int, Config::CGradientValueData const&, float, Render::SWindowRenderPresentation const&)",
                      m_customShadowHook, hooks::target(&hkCustomShadow)))
        debugLog("[hymission] Viewflow shadow hook unavailable");

    if (!hookFunction("draw", "CHyprGroupBarDecoration::draw(Render::CRenderContext&, Hyprutils::Memory::CSharedPointer<Monitor::CMonitor>, float const&, Render::SWindowRenderPresentation const&)", m_groupBarDrawHook, hooks::target(&hkGroupBarDraw))) {
        notify("[hymission] groupbar draw hook unavailable; grouped previews may retain the native bar", CHyprColor(1.0, 0.65, 0.2, 1.0), 4000);
    }

    if (!hookFunction("calculateUVForSurface",
                      std::vector<std::string>{"Render::IElementRenderer::calculateUVForSurface(Render::CRenderContext&, Hyprutils::Memory::CSharedPointer<Desktop::View::CWindow>, Hyprutils::Memory::CSharedPointer<CWLSurfaceResource>, Hyprutils::Memory::CSharedPointer<Monitor::CMonitor>, bool, Hyprutils::Math::Vector2D const&, Hyprutils::Math::Vector2D const&, bool)", "CHyprRenderer::calculateUVForSurface("},
                      m_calculateUVForSurfaceHook, hooks::target(&hkCalculateUVForSurface))) {
        return initFailed("[hymission] failed to hook calculateUVForSurface");
    }

    if (!wrapDispatcher("fullscreen", m_fullscreenActiveOriginal, [this](std::string args) { return fullscreenDispatcherHook(std::move(args)); })) {
        return initFailed("[hymission] failed to wrap fullscreen dispatcher");
    }
    m_fullscreenActiveDispatcherWrapped = true;

    if (!wrapDispatcher("fullscreenstate", m_fullscreenStateActiveOriginal, [this](std::string args) { return fullscreenStateDispatcherHook(std::move(args)); })) {
        return initFailed("[hymission] failed to wrap fullscreenstate dispatcher");
    }
    m_fullscreenStateDispatcherWrapped = true;

    m_changeWorkspaceDispatcherWrapped =
        wrapDispatcher("workspace", m_changeWorkspaceOriginal, [this](std::string args) { return changeWorkspaceDispatcherHook(std::move(args)); });
    m_focusWorkspaceOnCurrentMonitorDispatcherWrapped = wrapDispatcher(
        "focusworkspaceoncurrentmonitor",
        m_focusWorkspaceOnCurrentMonitorOriginal,
        [this](std::string args) { return focusWorkspaceOnCurrentMonitorDispatcherHook(std::move(args)); });
    (void)hookFunction("begin", "CWorkspaceSwipeGesture::begin(ITrackpadGesture::STrackpadGestureBegin const&)", m_workspaceSwipeBeginFunctionHook, hooks::target(&hkWorkspaceSwipeBegin));
    (void)hookFunction("update", "CWorkspaceSwipeGesture::update(ITrackpadGesture::STrackpadGestureUpdate const&)", m_workspaceSwipeUpdateFunctionHook, hooks::target(&hkWorkspaceSwipeUpdate));
    (void)hookFunction("end", "CWorkspaceSwipeGesture::end(ITrackpadGesture::STrackpadGestureEnd const&)", m_workspaceSwipeEndFunctionHook, hooks::target(&hkWorkspaceSwipeEnd));
    (void)hookFunction("begin", "Input::CUnifiedWorkspaceSwipeGesture::begin(Hyprutils::Memory::CSharedPointer<Monitor::CMonitor>)", m_unifiedWorkspaceSwipeBeginFunctionHook,
                       hooks::target(&hkUnifiedWorkspaceSwipeBegin));
    (void)hookFunction("update", "Input::CUnifiedWorkspaceSwipeGesture::update(double)", m_unifiedWorkspaceSwipeUpdateFunctionHook,
                       hooks::target(&hkUnifiedWorkspaceSwipeUpdate));
    (void)hookFunction("end", "Input::CUnifiedWorkspaceSwipeGesture::end()", m_unifiedWorkspaceSwipeEndFunctionHook,
                       hooks::target(&hkUnifiedWorkspaceSwipeEnd));
    (void)hookFunction("begin", "CScrollMoveTrackpadGesture::begin(ITrackpadGesture::STrackpadGestureBegin const&)", m_scrollMoveGestureBeginFunctionHook, hooks::target(&hkScrollMoveGestureBegin));
    (void)hookFunction("update", "CScrollMoveTrackpadGesture::update(ITrackpadGesture::STrackpadGestureUpdate const&)", m_scrollMoveGestureUpdateFunctionHook, hooks::target(&hkScrollMoveGestureUpdate));
    (void)hookFunction("end", "CScrollMoveTrackpadGesture::end(ITrackpadGesture::STrackpadGestureEnd const&)", m_scrollMoveGestureEndFunctionHook, hooks::target(&hkScrollMoveGestureEnd));

    (void)hookFunction(
        "focusOnInput",
        "Layout::Tiled::CScrollingAlgorithm::focusOnInput(Hyprutils::Memory::CSharedPointer<Layout::ITarget>, Layout::Tiled::CScrollingAlgorithm::eInputMode)",
        m_scrollFocusFunctionHook, hooks::target(&hkScrollFocus));
    activateOptionalHook(m_scrollFocusFunctionHook, scrollFocusOriginal, "layout scroll hard-fit guard");
    if (!scrollFocusOriginal && Log::logger())
        LOG(Log::WARN, "[hymission] layout scroll hard-fit guard disabled: focusOnInput hook unavailable");

    m_shouldRenderWindowOriginal = nullptr;
    m_effectiveAlphaOriginal = nullptr;
    m_surfaceTexBoxOriginal = nullptr;
    m_surfaceBoundingBoxOriginal = nullptr;
    m_surfaceOpaqueRegionOriginal = nullptr;
    m_surfaceVisibleRegionOriginal = nullptr;
    m_surfaceDrawOriginal = nullptr;
    m_surfaceNeedsLiveBlurOriginal = nullptr;
    m_surfaceNeedsPrecomputeBlurOriginal = nullptr;
    m_borderDrawOriginal = nullptr;
    m_shadowDrawOriginal = nullptr;
    m_groupBarDrawOriginal = nullptr;
    m_calculateUVForSurfaceOriginal = nullptr;
    m_rendererDrawElementOriginal = nullptr;
    m_renderLayerOriginal = nullptr;
    if (!m_changeWorkspaceDispatcherWrapped)
        m_changeWorkspaceOriginal = nullptr;
    if (!m_focusWorkspaceOnCurrentMonitorDispatcherWrapped)
        m_focusWorkspaceOnCurrentMonitorOriginal = nullptr;
    m_workspaceSwipeBeginOriginal = nullptr;
    m_workspaceSwipeUpdateOriginal = nullptr;
    m_workspaceSwipeEndOriginal = nullptr;
    m_unifiedWorkspaceSwipeBeginOriginal = nullptr;
    m_unifiedWorkspaceSwipeUpdateOriginal = nullptr;
    m_unifiedWorkspaceSwipeEndOriginal = nullptr;
    m_scrollMoveGestureBeginOriginal = nullptr;
    m_scrollMoveGestureUpdateOriginal = nullptr;
    m_scrollMoveGestureEndOriginal = nullptr;

    activateOptionalHook(m_workspaceSwipeBeginFunctionHook, m_workspaceSwipeBeginOriginal, "workspace swipe begin");
    activateOptionalHook(m_workspaceSwipeUpdateFunctionHook, m_workspaceSwipeUpdateOriginal, "workspace swipe update");
    activateOptionalHook(m_workspaceSwipeEndFunctionHook, m_workspaceSwipeEndOriginal, "workspace swipe end");
    activateOptionalHook(m_unifiedWorkspaceSwipeBeginFunctionHook, m_unifiedWorkspaceSwipeBeginOriginal, "unified workspace swipe begin");
    activateOptionalHook(m_unifiedWorkspaceSwipeUpdateFunctionHook, m_unifiedWorkspaceSwipeUpdateOriginal, "unified workspace swipe update");
    activateOptionalHook(m_unifiedWorkspaceSwipeEndFunctionHook, m_unifiedWorkspaceSwipeEndOriginal, "unified workspace swipe end");
    activateOptionalHook(m_scrollMoveGestureBeginFunctionHook, m_scrollMoveGestureBeginOriginal, "scroll move gesture begin");
    activateOptionalHook(m_scrollMoveGestureUpdateFunctionHook, m_scrollMoveGestureUpdateOriginal, "scroll move gesture update");
    activateOptionalHook(m_scrollMoveGestureEndFunctionHook, m_scrollMoveGestureEndOriginal, "scroll move gesture end");
    activateOptionalHook(m_groupBarDrawHook, m_groupBarDrawOriginal, "groupbar decoration draw");
    return true;
}

bool OverviewController::activateHooks() {
    if (m_hooksActive)
        return true;

    if (!m_shouldRenderWindowHook || !m_effectiveAlphaHook || !m_surfaceTexBoxHook || !m_surfaceBoundingBoxHook || !m_surfaceOpaqueRegionHook || !m_surfaceVisibleRegionHook ||
        !m_surfaceDrawHook || !m_surfaceNeedsLiveBlurHook || !m_surfaceNeedsPrecomputeBlurHook || !m_borderDrawHook || !m_shadowDrawHook || !m_calculateUVForSurfaceHook)
        return false;

    StageController::setOverviewRendering(true);
    const bool hooked = m_shouldRenderWindowHook->hook() && m_effectiveAlphaHook->hook() && m_surfaceTexBoxHook->hook() && m_surfaceBoundingBoxHook->hook() &&
        m_surfaceOpaqueRegionHook->hook() && m_surfaceVisibleRegionHook->hook() && m_surfaceDrawHook->hook() && m_surfaceNeedsLiveBlurHook->hook() &&
        m_surfaceNeedsPrecomputeBlurHook->hook() && m_borderDrawHook->hook() && m_shadowDrawHook->hook() && m_calculateUVForSurfaceHook->hook();
    if (!hooked) {
        notify("[hymission] surface pass hook attach failed", CHyprColor(1.0, 0.2, 0.2, 1.0), 4000);
        if (m_shouldRenderWindowHook)
            m_shouldRenderWindowHook->unhook();
        if (m_effectiveAlphaHook)
            m_effectiveAlphaHook->unhook();
        if (m_surfaceTexBoxHook)
            m_surfaceTexBoxHook->unhook();
        if (m_surfaceBoundingBoxHook)
            m_surfaceBoundingBoxHook->unhook();
        if (m_surfaceOpaqueRegionHook)
            m_surfaceOpaqueRegionHook->unhook();
        if (m_surfaceVisibleRegionHook)
            m_surfaceVisibleRegionHook->unhook();
        if (m_surfaceDrawHook)
            m_surfaceDrawHook->unhook();
        if (m_surfaceNeedsLiveBlurHook)
            m_surfaceNeedsLiveBlurHook->unhook();
        if (m_surfaceNeedsPrecomputeBlurHook)
            m_surfaceNeedsPrecomputeBlurHook->unhook();
        if (m_borderDrawHook)
            m_borderDrawHook->unhook();
        if (m_shadowDrawHook)
            m_shadowDrawHook->unhook();
        if (m_calculateUVForSurfaceHook)
            m_calculateUVForSurfaceHook->unhook();
        StageController::setOverviewRendering(false);
        return false;
    }

    m_shouldRenderWindowOriginal = reinterpret_cast<ShouldRenderWindowFn>(m_shouldRenderWindowHook->m_original);
    m_effectiveAlphaOriginal = reinterpret_cast<EffectiveAlphaFn>(m_effectiveAlphaHook->m_original);
    m_surfaceTexBoxOriginal = reinterpret_cast<SurfaceGetTexBoxFn>(m_surfaceTexBoxHook->m_original);
    m_surfaceBoundingBoxOriginal = reinterpret_cast<SurfaceBoundingBoxFn>(m_surfaceBoundingBoxHook->m_original);
    m_surfaceOpaqueRegionOriginal = reinterpret_cast<SurfaceOpaqueRegionFn>(m_surfaceOpaqueRegionHook->m_original);
    m_surfaceVisibleRegionOriginal = reinterpret_cast<SurfaceVisibleRegionFn>(m_surfaceVisibleRegionHook->m_original);
    m_surfaceDrawOriginal = reinterpret_cast<SurfaceDrawFn>(m_surfaceDrawHook->m_original);
    m_surfaceNeedsLiveBlurOriginal = reinterpret_cast<SurfaceBlurNeedsFn>(m_surfaceNeedsLiveBlurHook->m_original);
    m_surfaceNeedsPrecomputeBlurOriginal = reinterpret_cast<SurfaceBlurNeedsFn>(m_surfaceNeedsPrecomputeBlurHook->m_original);
    m_borderDrawOriginal = reinterpret_cast<BorderDrawFn>(m_borderDrawHook->m_original);
    m_shadowDrawOriginal = reinterpret_cast<BorderDrawFn>(m_shadowDrawHook->m_original);
    m_calculateUVForSurfaceOriginal = reinterpret_cast<CalculateUVForSurfaceFn>(m_calculateUVForSurfaceHook->m_original);
    if (m_rendererDrawElementHook) {
        if (m_rendererDrawElementHook->hook()) {
            m_rendererDrawElementOriginal = reinterpret_cast<RendererDrawElementFn>(m_rendererDrawElementHook->m_original);
        } else {
            if (debugLogsEnabled())
                debugLog("[hymission] optional hook activation failed: renderer draw element");
            hooks::remove(m_handle, m_rendererDrawElementHook);
            m_rendererDrawElementHook = nullptr;
            m_rendererDrawElementOriginal = nullptr;
        }
    }
    // Stage may already have activated this hook to capture its wallpapers.
    // Re-hooking an active source fails and must not remove that shared hook.
    if (m_renderLayerHook && !m_renderLayerOriginal) {
        if (m_renderLayerHook->hook()) {
            m_renderLayerOriginal = reinterpret_cast<RenderLayerFn>(m_renderLayerHook->m_original);
        } else {
            if (debugLogsEnabled())
                debugLog("[hymission] optional hook activation failed: renderLayer");
            hooks::remove(m_handle, m_renderLayerHook);
            m_renderLayerHook = nullptr;
            m_renderLayerOriginal = nullptr;
        }
    }
    if (m_customShadowHook) {
        if (m_customShadowHook->hook())
            m_customShadowOriginal = reinterpret_cast<CustomShadowFn>(m_customShadowHook->m_original);
        else
            debugLog("[hymission] Viewflow shadow hook activation failed");
    }
    m_hooksActive = true;
    return true;
}

void OverviewController::deactivateHooks() {
    if (!m_hooksActive)
        return;

    if (m_shouldRenderWindowHook)
        m_shouldRenderWindowHook->unhook();
    if (m_effectiveAlphaHook)
        m_effectiveAlphaHook->unhook();
    if (m_customShadowHook)
        m_customShadowHook->unhook();
    m_customShadowOriginal = nullptr;
    if (m_rendererDrawElementHook)
        m_rendererDrawElementHook->unhook();
    if (m_renderLayerHook)
        m_renderLayerHook->unhook();
    if (m_surfaceTexBoxHook)
        m_surfaceTexBoxHook->unhook();
    if (m_surfaceBoundingBoxHook)
        m_surfaceBoundingBoxHook->unhook();
    if (m_surfaceOpaqueRegionHook)
        m_surfaceOpaqueRegionHook->unhook();
    if (m_surfaceVisibleRegionHook)
        m_surfaceVisibleRegionHook->unhook();
    if (m_surfaceDrawHook)
        m_surfaceDrawHook->unhook();
    if (m_surfaceNeedsLiveBlurHook)
        m_surfaceNeedsLiveBlurHook->unhook();
    if (m_surfaceNeedsPrecomputeBlurHook)
        m_surfaceNeedsPrecomputeBlurHook->unhook();
    if (m_borderDrawHook)
        m_borderDrawHook->unhook();
    if (m_shadowDrawHook)
        m_shadowDrawHook->unhook();
    if (m_calculateUVForSurfaceHook)
        m_calculateUVForSurfaceHook->unhook();
    m_shouldRenderWindowOriginal = nullptr;
    m_effectiveAlphaOriginal = nullptr;
    m_surfaceTexBoxOriginal = nullptr;
    m_surfaceBoundingBoxOriginal = nullptr;
    m_surfaceOpaqueRegionOriginal = nullptr;
    m_surfaceVisibleRegionOriginal = nullptr;
    m_surfaceDrawOriginal = nullptr;
    m_surfaceNeedsLiveBlurOriginal = nullptr;
    m_surfaceNeedsPrecomputeBlurOriginal = nullptr;
    m_borderDrawOriginal = nullptr;
    m_shadowDrawOriginal = nullptr;
    m_calculateUVForSurfaceOriginal = nullptr;
    m_rendererDrawElementOriginal = nullptr;
    m_renderLayerOriginal = nullptr;
    m_surfaceRenderDataTransformDepth = 0;
    m_hooksActive = false;
    StageController::setOverviewRendering(false);

}

bool OverviewController::hookFunction(const std::string& symbolName, const std::string& demangledNeedle, hooks::Lease*& hook, void* destination) {
    return hookFunction(symbolName, std::vector<std::string>{demangledNeedle}, hook, destination);
}

bool OverviewController::hookFunction(const std::string& symbolName, const std::vector<std::string>& demangledNeedles, hooks::Lease*& hook, void* destination) {
    void* source = findFunction(symbolName, demangledNeedles);
    if (!source)
        return false;

    hook = hooks::create(m_handle, source, destination);
    return hook != nullptr;
}

bool OverviewController::wrapDispatcher(const std::string& name, DispatcherHandler& original, DispatcherHandler replacement) {
    original = actionHooks::dispatcher(name);
    return static_cast<bool>(original);
}

void OverviewController::restoreWrappedDispatchers() {
    m_fullscreenActiveOriginal = nullptr;
    m_fullscreenStateActiveOriginal = nullptr;
    m_changeWorkspaceOriginal = nullptr;
    m_focusWorkspaceOnCurrentMonitorOriginal = nullptr;
    actionHooks::remove(m_handle);
}

void* OverviewController::findFunction(const std::string& symbolName, const std::string& demangledNeedle) const {
    return findFunction(symbolName, std::vector<std::string>{demangledNeedle});
}

void* OverviewController::findFunction(const std::string& symbolName, const std::vector<std::string>& demangledNeedles) const {
    const auto matches = hooks::findFunctions(m_handle, symbolName);
    for (const auto& demangledNeedle : demangledNeedles) {
        if (void* source=hooks::findSymbol(matches,demangledNeedle))
            return source;
    }

    return nullptr;
}

void OverviewController::handleTilesChange() {
    if (!isVisible() || m_tilesRebuild || !EventLoop::mgr()) return;
    m_tilesRebuild=IdleTask::later([this] {
        m_tilesRebuild.reset();
        if ((m_state.phase!=Phase::Active && m_state.phase!=Phase::Opening) || sessionLocked()) return;
        clearStripWindowDragState();
        // Tile notifications also include focus changes. Reuse the opening
        // layout unless the scene's membership or content bounds changed.
        rebuildVisibleState(selectedWindow());
        damageOwnedMonitors();
    });
}

bool OverviewController::pointInWindowTile(const ManagedWindow& managed,double x,double y) const {
    auto* tiles=TilesController::get();
    if (!workspaceScoped() || !tiles || !tiles->enabled(managed.targetMonitor) || managed.isPinned) return true;
    const auto id=tiles->preferredTile(managed.window->m_workspace,managed.targetMonitor);
    for (const auto& view:tiles->views(managed.targetMonitor)) if (view.id==id) return view.allocation.containsPoint({x,y});
    return false;
}

bool OverviewController::isAnimating() const {
    return m_gestureSession.active || m_workspaceTransition.active || m_state.phase == Phase::Opening || m_state.phase == Phase::Closing;
}

bool OverviewController::isVisible() const {
    return m_state.phase != Phase::Inactive;
}

bool OverviewController::shouldHandleInput() const {
    if (sessionLocked() || captureInputSuppressed())
        return false;

    if (m_gestureSession.active || m_workspaceTransition.active || m_workspaceSwipeGesture.active)
        return false;

    return isVisible() && (m_state.phase == Phase::Opening || m_state.phase == Phase::Active);
}

std::vector<PHLMONITOR> OverviewController::ownedMonitors() const {
    std::vector<PHLMONITOR> monitors;
    const auto append = [&](const PHLMONITOR& monitor) {
        if (!monitor || containsHandle(monitors, monitor))
            return;
        monitors.push_back(monitor);
    };

    for (const auto& monitor : m_state.participatingMonitors)
        append(monitor);

    if (m_workspaceTransition.active) {
        for (const auto& monitor : m_workspaceTransition.sourceState.participatingMonitors)
            append(monitor);
        for (const auto& monitor : m_workspaceTransition.targetState.participatingMonitors)
            append(monitor);
    }

    return monitors;
}

bool OverviewController::shouldSyncRealFocusDuringOverview() const {
    return !m_searchActive && shouldSyncOverviewLiveFocus(shouldHandleInput(), focusFollowsMouseEnabled(), m_inputFollowMouseBackup);
}

bool OverviewController::insideRenderLifecycle() const {
    return m_surfaceRenderDataTransformDepth > 0 || m_stripSnapshotRenderDepth > 0 || (Render::GL::gl() && renderContext().m_data.pMonitor);
}

bool OverviewController::ownsMonitor(const PHLMONITOR& monitor) const {
    if (!monitor)
        return false;

    const auto monitors = ownedMonitors();
    return containsHandle(monitors, monitor);
}

bool OverviewController::ownsWorkspace(const PHLWORKSPACE& workspace) const {
    if (!workspace)
        return false;

    if (containsHandle(m_state.managedWorkspaces, workspace))
        return true;

    return m_workspaceTransition.active &&
        (containsHandle(m_workspaceTransition.sourceState.managedWorkspaces, workspace) || containsHandle(m_workspaceTransition.targetState.managedWorkspaces, workspace));
}

bool OverviewController::hasManagedWindow(const PHLWINDOW& window) const {
    return managedWindowFor(window) != nullptr;
}

bool OverviewController::sameOverviewItem(const ManagedWindow& lhs, const ManagedWindow& rhs) const {
    if (lhs.collapsedGroup || rhs.collapsedGroup)
        return lhs.collapsedGroup && rhs.collapsedGroup && lhs.group && lhs.group == rhs.group;
    return lhs.window && lhs.window == rhs.window;
}

bool OverviewController::isWindowClosePending(const PHLWINDOW& window) const {
    if (!window)
        return false;

    return std::ranges::any_of(m_closePendingWindows, [&](const PHLWINDOWREF& candidate) { return candidate.lock() == window; });
}

bool OverviewController::shouldApplyOverviewTransform(const PHLWINDOW& window) const {
    return shouldApplyOverviewWindowTransform(hasManagedWindow(window), isWindowClosePending(window));
}

void OverviewController::markWindowClosePending(const PHLWINDOW& window) {
    if (!window)
        return;

    clearWindowClosePending(window);
    m_closePendingWindows.emplace_back(window);

    if (debugLogsEnabled())
        debugLog("[hymission] stop overview transforms for closing window " + debugWindowLabel(window));
}

void OverviewController::clearWindowClosePending(const PHLWINDOW& window) {
    std::erase_if(m_closePendingWindows, [&](const PHLWINDOWREF& candidate) {
        const auto candidateWindow = candidate.lock();
        return !candidateWindow || (window && candidateWindow == window);
    });
}

bool OverviewController::windowHasUsableStateGeometry(const PHLWINDOW& window) const {
    if (!window)
        return false;

    if (hasUsableWindowSize(window->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT)))
        return true;

    return hasUsableWindowSize(window->size(Desktop::View::IGeometric::GEOMETRIC_GOAL));
}

bool OverviewController::windowMatchesOverviewScope(const PHLWINDOW& window, const State& state, bool requireUsableGeometry) const {
    if (!window)
        return false;

    if (!window->mapped() || isWindowFadingOut(window) || window->isHidden())
        return false;

    if (requireUsableGeometry && !windowHasUsableStateGeometry(window))
        return false;

    if (static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED)) {
        if (window->onSpecialWorkspace())
            return false;
        return std::ranges::any_of(state.participatingMonitors, [&](const PHLMONITOR& monitor) { return monitor && window->presentation().intersectsMonitor(monitor); });
    }

    if (!window->m_workspace)
        return false;

    if ((window->m_workspace->type() == Workspace::eWorkspaceType::SPECIAL))
        return state.collectionPolicy.includeSpecial && containsHandle(state.managedWorkspaces, window->m_workspace) && window->m_workspace->visible();

    return containsHandle(state.managedWorkspaces, window->m_workspace);
}

bool OverviewController::shouldAutoCloseFor(const PHLWINDOW& window) const {
    if (!window || !m_state.ownerMonitor)
        return false;

    if (hasManagedWindow(window))
        return true;

    return windowMatchesOverviewScope(window, m_state, false);
}

bool OverviewController::shouldManageWindow(const PHLWINDOW& window, const State& state) const {
    return windowMatchesOverviewScope(window, state, true);
}

std::string OverviewController::collectionSummary(const PHLMONITOR& monitor) const {
    std::string error;
    const auto requestedScope = parseScopeOverride({}, error);
    const auto policy = loadCollectionPolicy(requestedScope.value_or(ScopeOverride::Default));
    std::size_t total = 0;
    std::size_t accepted = 0;
    std::size_t noWorkspace = 0;
    std::size_t specialWorkspace = 0;
    std::size_t unmapped = 0;
    std::size_t hidden = 0;
    std::size_t fading = 0;
    std::size_t workspaceMismatch = 0;
    std::size_t invalidSize = 0;

    for (const auto& window : Desktop::viewState()->windows()) {
        if (!window)
            continue;

        ++total;

        if (!window->m_workspace && !static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED)) {
            ++noWorkspace;
            continue;
        }

        if (window->onSpecialWorkspace() && !policy.includeSpecial) {
            ++specialWorkspace;
            continue;
        }

        if (!window->mapped()) {
            ++unmapped;
            continue;
        }

        if (window->isHidden()) {
            ++hidden;
            continue;
        }

        if (isWindowFadingOut(window)) {
            ++fading;
            continue;
        }

        if (!monitor) {
            ++workspaceMismatch;
            continue;
        }

        std::vector<PHLMONITOR> participatingMonitors;
        if (policy.onlyActiveMonitor) {
            participatingMonitors.push_back(monitor);
        } else {
            for (const auto& candidate : ::State::monitorState()->monitors()) {
                if (candidate)
                    participatingMonitors.push_back(candidate);
            }
        }

        if (static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED)) {
            const bool visibleOnAnyMonitor =
                std::ranges::any_of(participatingMonitors, [&](const PHLMONITOR& candidate) { return candidate && window->presentation().intersectsMonitor(candidate); });
            if (window->onSpecialWorkspace() || !visibleOnAnyMonitor) {
                ++workspaceMismatch;
                continue;
            }
        } else {
            bool workspaceAccepted = false;
            if (window->m_workspace) {
                if ((window->m_workspace->type() == Workspace::eWorkspaceType::SPECIAL)) {
                    workspaceAccepted = policy.includeSpecial && window->m_workspace->visible();
                } else if (policy.onlyActiveWorkspace) {
                    workspaceAccepted = std::ranges::any_of(participatingMonitors, [&](const PHLMONITOR& candidate) {
                        return candidate && candidate->m_activeWorkspace && (window->m_workspace == candidate->m_activeWorkspace || (TilesController::get() && TilesController::get()->presented(window->m_workspace) && window->m_workspace->m_monitor==candidate));
                    });
                } else {
                    const auto workspaceMonitor = window->m_workspace->m_monitor.lock();
                    workspaceAccepted = workspaceMonitor && containsHandle(participatingMonitors, workspaceMonitor);
                }
            }

            if (!workspaceAccepted) {
                ++workspaceMismatch;
                continue;
            }
        }

        if (!windowHasUsableStateGeometry(window)) {
            ++invalidSize;
            continue;
        }

        ++accepted;
    }

    std::ostringstream summary;
    summary << "[hymission] collect scope=";
    switch (policy.requestedScope) {
        case ScopeOverride::Default:
            summary << "default";
            break;
        case ScopeOverride::OnlyCurrentWorkspace:
            summary << "onlycurrentworkspace";
            break;
        case ScopeOverride::ForceAll:
            summary << "forceall";
            break;
    }
    summary << " mon=" << (monitor ? monitor->m_name : "?") << " total=" << total << " ok=" << accepted
            << " mismatch=" << workspaceMismatch << " hidden=" << hidden << " unmapped=" << unmapped << " special=" << specialWorkspace;

    if (fading || invalidSize || noWorkspace)
        summary << " fade=" << fading << " size=" << invalidSize << " nows=" << noWorkspace;

    return summary.str();
}

std::vector<Rect> OverviewController::targetRects() const {
    std::vector<Rect> rects;
    rects.reserve(m_state.windows.size());

    for (const auto& window : m_state.windows)
        rects.push_back(currentPreviewRect(window));

    return rects;
}

std::vector<std::size_t> OverviewController::pickOrderForCurrentState() const {
    std::vector<std::size_t> monitorRanks(m_state.windows.size());

    for (std::size_t i = 0; i < m_state.windows.size(); ++i) {
        const auto it = std::find(m_state.participatingMonitors.begin(), m_state.participatingMonitors.end(), m_state.windows[i].targetMonitor);
        monitorRanks[i] = static_cast<std::size_t>(std::distance(m_state.participatingMonitors.begin(), it));
    }

    return computePickOrder(targetRects(), monitorRanks);
}

const SpatialPickMap& OverviewController::spatialPickMapForCurrentState() const {
    Rect canvas;
    bool haveCanvas = false;
    for (const auto& monitor : m_state.participatingMonitors) {
        if (!monitor)
            continue;

        const Rect monitorRect = makeRect(monitor->m_position.x, monitor->m_position.y, monitor->m_size.x, monitor->m_size.y);
        if (!haveCanvas) {
            canvas = monitorRect;
            haveCanvas = true;
            continue;
        }

        const double right = std::max(canvas.x + canvas.width, monitorRect.x + monitorRect.width);
        const double bottom = std::max(canvas.y + canvas.height, monitorRect.y + monitorRect.height);
        canvas.x = std::min(canvas.x, monitorRect.x);
        canvas.y = std::min(canvas.y, monitorRect.y);
        canvas.width = right - canvas.x;
        canvas.height = bottom - canvas.y;
    }

    if (!haveCanvas || !std::isfinite(canvas.x) || !std::isfinite(canvas.y) || !std::isfinite(canvas.width) ||
        !std::isfinite(canvas.height) || canvas.width <= 0.0 || canvas.height <= 0.0)
        canvas = makeRect(0.0, 0.0, 1.0, 1.0);

    const auto cacheMatches = [&] {
        if (!m_spatialPickCache || m_spatialPickCache->windows.size() != m_state.windows.size())
            return false;
        if (std::abs(m_spatialPickCache->canvas.x - canvas.x) > 0.5 || std::abs(m_spatialPickCache->canvas.y - canvas.y) > 0.5 ||
            std::abs(m_spatialPickCache->canvas.width - canvas.width) > 0.5 || std::abs(m_spatialPickCache->canvas.height - canvas.height) > 0.5)
            return false;

        for (std::size_t index = 0; index < m_state.windows.size(); ++index) {
            if (m_spatialPickCache->windows[index].lock() != m_state.windows[index].window)
                return false;
        }
        return true;
    };

    if (cacheMatches())
        return m_spatialPickCache->map;

    SpatialPickCache next;
    next.canvas = canvas;
    next.windows.reserve(m_state.windows.size());
    std::vector<SpatialPickPoint> centers;
    centers.reserve(m_state.windows.size());

    std::vector<std::size_t> centerIndices;
    for (const auto& managed : m_state.windows) {
        next.windows.emplace_back(managed.window);
        const Rect rect = currentPreviewRect(managed);
        if (!std::isfinite(rect.centerX()) || !std::isfinite(rect.centerY()))
            continue;
        centerIndices.push_back(next.windows.size() - 1);
        centers.push_back({
            .x = std::clamp((rect.centerX() - canvas.x) / canvas.width, 0.0, 1.0),
            .y = std::clamp((rect.centerY() - canvas.y) / canvas.height, 0.0, 1.0),
        });
    }

    next.map = computeSpatialPickMap(centers);
    for (auto& route : next.map.routes)
        route.windowIndex = centerIndices[route.windowIndex];
    for (auto& nearest : next.map.nearestWindowByKey) {
        if (nearest)
            nearest = centerIndices[*nearest];
    }
    m_spatialPickCache = std::move(next);
    return m_spatialPickCache->map;
}

void OverviewController::clearSpatialPickCache() {
    m_spatialPickCache.reset();
}

Rect OverviewController::monitorAvailableRect(const PHLMONITOR& monitor) const {
    if (!monitor)
        return {};
    // Hiding an exclusive bar changes painting, not its reservation. Keep strip,
    // search and previews in the same reserved-safe logical coordinate space.
    const auto& reserved = monitor->m_reservedArea;
    return makeRect(reserved.left(), reserved.top(),
                    std::max(1.0, monitor->m_size.x - reserved.left() - reserved.right()),
                    std::max(1.0, monitor->m_size.y - reserved.top() - reserved.bottom()));
}

Rect OverviewController::workspaceStripBandRectForMonitor(const PHLMONITOR& monitor, const State& state) const {
    if (!monitor || !workspaceStripEnabled(state))
        return {};
    // Strip bands are global, including the per-tile columns. All content
    // rectangles below are monitor-local; translate only at this boundary.
    if (auto* tiles = TilesController::get(); tiles && tiles->enabled(monitor)) {
        const auto views = tiles->views(monitor);
        if (!views.empty()) {
            const auto first = tileStripBand(monitor, views.front().id, state);
            const auto last = tileStripBand(monitor, views.back().id, state);
            return {first.x, first.y, last.x + last.width - first.x, first.height};
        }
    }
    const auto reservation = reserveWorkspaceStripBand(monitorAvailableRect(monitor),
        parseWorkspaceStripAnchor(workspaceStripAnchor()), workspaceStripThickness(monitor), workspaceStripGap());
    return makeRect(reservation.band.x + monitor->m_position.x, reservation.band.y + monitor->m_position.y,
                    reservation.band.width, reservation.band.height);
}

Rect OverviewController::overviewAvailableRectForMonitor(const PHLMONITOR& monitor, const State& state) const {
    if (!monitor)
        return {};
    const Rect available = monitorAvailableRect(monitor);
    if (!workspaceStripEnabled(state))
        return available;
    if (auto* tiles = TilesController::get(); tiles && tiles->enabled(monitor)) {
        const auto band = workspaceStripBandRectForMonitor(monitor, state);
        return contentAfterGlobalStripColumns(available, band, monitor->m_position.x, workspaceStripGap());
    }
    return reserveWorkspaceStripBand(available, parseWorkspaceStripAnchor(workspaceStripAnchor()),
                                      workspaceStripThickness(monitor), workspaceStripGap()).content;
}

Rect OverviewController::overviewContentRectForMonitor(const PHLMONITOR& monitor, const State& state) const {
    if (!monitor)
        return {};
    return reserveSearchHeader(overviewAvailableRectForMonitor(monitor, state)).content;
}

std::string OverviewController::searchInputPlacement() const {
    const auto& monitor = m_state.ownerMonitor;
    if (!monitor)
        return {};
    // Both scopes share one search query across all collected workspaces. In
    // workspace overview each visible tile reserves the same header height;
    // the helper remains centered over their combined content area.
    const Rect header = reserveSearchHeader(overviewAvailableRectForMonitor(monitor, m_state)).header;
    std::ostringstream placement;
    placement << header.x << ' ' << header.y << ' ' << header.width << ' ' << header.height << ' ' << monitor->m_name;
    return placement.str();
}

Rect OverviewController::tileStripBand(const PHLMONITOR& monitor,uint64_t tile,const State& state) const {
    if (!tile || !TilesController::get() || !TilesController::get()->enabled(monitor)) return workspaceStripBandRectForMonitor(monitor,state);
    const auto views=TilesController::get()->views(monitor);
    const auto available=monitor->logicalBoxMinusReserved();
    double narrowest=available.w;
    for (const auto& view:views) narrowest=std::min(narrowest,view.allocation.w);
    const double width=std::min(workspaceStripThickness(monitor),narrowest*.5/views.size());
    for (size_t i=0;i<views.size();++i) if (views[i].id==tile)
        return {available.x+i*width,available.y,width,available.h};
    return {};
}
Rect OverviewController::tileContentRect(const PHLMONITOR& monitor,uint64_t tile,const State& state) const {
    auto* tiles = TilesController::get();
    if (!monitor || !tile || !tiles || !tiles->enabled(monitor))
        return overviewContentRectForMonitor(monitor, state);
    for (const auto& view : tiles->views(monitor)) {
        if (view.id != tile)
            continue;
        const auto box = view.allocation.intersection(monitor->logicalBoxMinusReserved());
        Rect area{box.x - monitor->m_position.x, box.y - monitor->m_position.y, box.w, box.h};
        if (workspaceStripEnabled(state))
            area = contentAfterGlobalStripColumns(area, workspaceStripBandRectForMonitor(monitor, state),
                                                 monitor->m_position.x, workspaceStripGap());
        return reserveSearchHeader(area).content;
    }
    return {};
}

std::vector<Rect> OverviewController::stripRects() const {
    std::vector<Rect> rects;
    rects.reserve(m_state.stripEntries.size());

    for (const auto& entry : m_state.stripEntries)
        rects.push_back(animatedWorkspaceStripRect(entry.rect, entry.monitor));

    return rects;
}

const OverviewController::ManagedWindow* OverviewController::managedWindowFor(const State& state, const PHLWINDOW& window, bool includeTransient) const {
    const auto it = std::find_if(state.windows.begin(), state.windows.end(), [&](const ManagedWindow& managed) { return managed.window == window; });
    if (it != state.windows.end())
        return &*it;

    if (!includeTransient)
        return nullptr;

    const auto transientIt =
        std::find_if(state.transientClosingWindows.begin(), state.transientClosingWindows.end(), [&](const ManagedWindow& managed) { return managed.window == window; });
    return transientIt == state.transientClosingWindows.end() ? nullptr : &*transientIt;
}

const OverviewController::ManagedWindow* OverviewController::collapsedOverviewItemFor(const State& state, const PHLWINDOW& window) const {
    if (!window || !window->grouping().group())
        return nullptr;

    const auto it = std::find_if(state.windows.begin(), state.windows.end(), [&](const ManagedWindow& managed) {
        return managed.collapsedGroup && managed.group && managed.group == window->grouping().group() && managed.group->has(window);
    });
    return it == state.windows.end() ? nullptr : &*it;
}

const OverviewController::ManagedWindow* OverviewController::collapsedOverviewItemFor(const PHLWINDOW& window) const {
    if (m_stripPreviewContext.active)
        return collapsedOverviewItemFor(m_stripPreviewContext.state, window);

    if (m_workspaceTransition.active) {
        if (const auto* managed = collapsedOverviewItemFor(m_workspaceTransition.targetState, window))
            return managed;
        if (const auto* managed = collapsedOverviewItemFor(m_workspaceTransition.sourceState, window))
            return managed;
    }

    return collapsedOverviewItemFor(m_state, window);
}

const OverviewController::ManagedWindow* OverviewController::managedWindowForWorkspaceTransition(const PHLWINDOW& window) const {
    if (!m_workspaceTransition.active)
        return nullptr;

    const auto* sourceManaged = managedWindowFor(m_workspaceTransition.sourceState, window, true);
    const auto* targetManaged = managedWindowFor(m_workspaceTransition.targetState, window, true);
    if (sourceManaged && !targetManaged)
        return sourceManaged;

    return targetManaged;
}

const OverviewController::ManagedWindow* OverviewController::managedWindowFor(const PHLWINDOW& window) const {
    if (m_stripPreviewContext.active)
        return managedWindowFor(m_stripPreviewContext.state, window, true);

    if (const auto* managed = managedWindowForWorkspaceTransition(window); managed)
        return managed;

    if (const auto* managed = managedWindowFor(m_state, window, true); managed)
        return managed;

    return nullptr;
}

PHLWINDOW OverviewController::selectedWindow() const {
    if (!m_state.selectedIndex || *m_state.selectedIndex >= m_state.windows.size())
        return {};

    return m_state.windows[*m_state.selectedIndex].window;
}

float OverviewController::managedPreviewAlphaFor(const PHLWINDOW& window, float fallback) const {
    const auto* managed = managedWindowFor(window);
    float alpha = managed && window ? managed->previewAlphaWithoutActive *
        std::clamp(window->presentation().alphaValue(Desktop::View::WINDOW_ALPHA_ACTIVE), 0.0F, 1.0F) : fallback;
    if (managed && m_groupDragSession && m_groupDragSession->settling && m_groupDragSession->commitDrop && managed->group == m_groupDragSession->group) {
        const auto elapsed = std::chrono::steady_clock::now() - m_groupDragSession->settleStart;
        const double raw = clampUnit(static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()) /
                                     static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(STRIP_DROP_ANIMATION_DURATION).count()));
        alpha *= static_cast<float>(1.0 - raw * raw * (3.0 - 2.0 * raw));
    }
    return alpha;
}

PHLMONITOR OverviewController::preferredMonitorForWindow(const PHLWINDOW& window, const State& state) const {
    if (!window)
        return {};

    if (static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED)) {
        for (const auto& monitor : state.participatingMonitors) {
            if (monitor && window->presentation().intersectsMonitor(monitor))
                return monitor;
        }
    }

    if (const auto monitor = window->m_monitor.lock(); monitor && containsHandle(state.participatingMonitors, monitor))
        return monitor;

    if (window->m_workspace) {
        if (const auto workspaceMonitor = window->m_workspace->m_monitor.lock(); workspaceMonitor && containsHandle(state.participatingMonitors, workspaceMonitor))
            return workspaceMonitor;
    }

    if (const auto monitor = ::State::monitorState()->query().id(window->monitorID()).run(); monitor && containsHandle(state.participatingMonitors, monitor))
        return monitor;

    return state.ownerMonitor;
}

PHLMONITOR OverviewController::previewMonitorForWindow(const PHLWINDOW& window) const {
    if (m_stripPreviewContext.active) {
        const auto* managed = managedWindowFor(m_stripPreviewContext.state, window, true);
        return managed && managed->targetMonitor ? managed->targetMonitor : PHLMONITOR{};
    }

    if (const auto* managed = managedWindowForWorkspaceTransition(window); managed && managed->targetMonitor)
        return managed->targetMonitor;

    const auto* managed = managedWindowFor(window);
    if (!managed || !managed->targetMonitor)
        return {};

    return managed->targetMonitor;
}

PHLWINDOW OverviewController::hoveredWindow() const {
    if (!m_state.hoveredIndex || *m_state.hoveredIndex >= m_state.windows.size())
        return {};

    return m_state.windows[*m_state.hoveredIndex].window;
}

PHLWINDOW OverviewController::preferredOverviewExitFocus() const {
    const auto focusDuringOverview = m_state.focusDuringOverview && hasManagedWindow(m_state.focusDuringOverview) ? m_state.focusDuringOverview : PHLWINDOW{};
    const auto selected = selectedWindow();
    const auto hovered = hoveredWindow();

    if (focusDuringOverview && focusDuringOverview != m_state.focusBeforeOpen)
        return focusDuringOverview;
    if (selected && selected != m_state.focusBeforeOpen)
        return selected;
    if (hovered)
        return hovered;
    if (focusDuringOverview)
        return focusDuringOverview;
    if (selected)
        return selected;

    return {};
}

const OverviewController::FullscreenWorkspaceBackup* OverviewController::fullscreenBackupForWorkspace(const PHLWORKSPACE& workspace) const {
    const auto it = std::find_if(m_state.fullscreenBackups.begin(), m_state.fullscreenBackups.end(),
                                 [&](const FullscreenWorkspaceBackup& backup) { return backup.workspace == workspace; });
    return it == m_state.fullscreenBackups.end() ? nullptr : &*it;
}

const OverviewController::FullscreenWorkspaceBackup* OverviewController::fullscreenBackupForWindow(const PHLWINDOW& window) const {
    return window ? fullscreenBackupForWorkspace(window->m_workspace) : nullptr;
}

Rect OverviewController::liveGlobalRectForWindow(const PHLWINDOW& window) const {
    if (!window)
        return {};

    return sceneGlobalRectForWindow(window);
}

Rect OverviewController::goalGlobalRectForWindow(const PHLWINDOW& window) const {
    if (!window)
        return {};

    return sceneGlobalRectForWindow(window, true);
}

bool OverviewController::shouldUseGoalGeometryForStateSnapshot(const PHLWINDOW& window) const {
    if (!window)
        return false;

    if (window->m_workspace && !window->m_workspace->visible())
        return true;

    if (hasUsableWindowSize(window->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT)))
        return false;

    return hasUsableWindowSize(window->size(Desktop::View::IGeometric::GEOMETRIC_GOAL));
}

void OverviewController::refreshWorkspaceLayoutSnapshot(const PHLWORKSPACE& workspace, bool force) const {
    if (!workspace || !workspace->space())
        return;

    const bool shouldRefresh = force || !workspace->visible() || isScrollingWorkspace(workspace);
    if (!shouldRefresh)
        return;

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] refresh workspace layout snapshot workspace=" << debugWorkspaceLabel(workspace) << " visible=" << (workspace->visible() ? 1 : 0)
            << " scrolling=" << (isScrollingWorkspace(workspace) ? 1 : 0) << " force=" << (force ? 1 : 0);
        debugLog(out.str());
    }

    // Preserve the current scrolling offset when snapshotting overview geometry.
    // CScrollingAlgorithm::recalculate() may hard-fit the focused column back
    // into view; update target boxes directly so overview layout scrolling can
    // travel across the whole tape instead of snapping around the focused window.
    if (isScrollingWorkspace(workspace)) {
        auto* const scrolling = scrollingAlgorithmForWorkspace(workspace);
        if (scrolling && scrolling->m_scrollingData) {
            scrolling->m_scrollingData->recalculate(true);
            return;
        }
    }

    workspace->space()->recalculate();
}

std::optional<Vector2D> OverviewController::predictedScrollingExitTranslation(const PHLWINDOW& window) const {
    if (!window || !window->mapped() || !window->m_workspace || !window->m_workspace->space() || !isScrollingWorkspace(window->m_workspace))
        return std::nullopt;

    const auto target = window->layoutTarget();
    if (!target || target->floating())
        return Vector2D{};

    auto direction = getConfigString(m_handle, "scrolling:direction", "right");
    const auto workspaceRule = Config::workspaceRuleMgr()->getWorkspaceRuleFor(window->m_workspace).value_or(Config::CWorkspaceRule{});
    if (workspaceRule.m_layoutopts.contains("direction") && !workspaceRule.m_layoutopts.at("direction").empty())
        direction = workspaceRule.m_layoutopts.at("direction");

    const bool vertical = direction == "down" || direction == "up";
    const auto workArea = window->m_workspace->space()->workArea();
    const auto targetBox = target->position();

    const double viewStart = vertical ? workArea.y : workArea.x;
    const double viewEnd = vertical ? (workArea.y + workArea.h) : (workArea.x + workArea.w);
    const double stripStart = vertical ? targetBox.y : targetBox.x;
    const double stripEnd = vertical ? (targetBox.y + targetBox.h) : (targetBox.x + targetBox.w);

    double deltaPrimary = 0.0;
    const bool fullyVisible = stripStart >= viewStart && stripEnd <= viewEnd;
    if (!fullyVisible) {
        if (getConfigInt(m_handle, "scrolling:focus_fit_method", 0) == 1) {
            if (stripStart < viewStart)
                deltaPrimary = viewStart - stripStart;
            else if (stripEnd > viewEnd)
                deltaPrimary = viewEnd - stripEnd;
        } else {
            deltaPrimary = (viewStart + viewEnd) * 0.5 - (stripStart + stripEnd) * 0.5;
        }
    }

    return vertical ? Vector2D{0.0, deltaPrimary} : Vector2D{deltaPrimary, 0.0};
}

PHLWORKSPACE OverviewController::activeWorkspaceForAnimationEndpoint(const ManagedWindow& window, const PHLWORKSPACE& activeWorkspaceOverride) const {
    if (activeWorkspaceOverride && !(activeWorkspaceOverride->type() == Workspace::eWorkspaceType::SPECIAL) && window.targetMonitor) {
        const auto overrideMonitor = activeWorkspaceOverride->m_monitor.lock();
        if (overrideMonitor && overrideMonitor == window.targetMonitor)
            return activeWorkspaceOverride;
    }

    if (window.targetMonitor && window.targetMonitor->m_activeWorkspace)
        return window.targetMonitor->m_activeWorkspace;

    if (window.window && window.window->m_workspace) {
        if (const auto workspaceMonitor = window.window->m_workspace->m_monitor.lock(); workspaceMonitor)
            return workspaceMonitor->m_activeWorkspace;
    }

    return {};
}

bool OverviewController::shouldUseOffscreenAnimationEndpoint(const ManagedWindow& window, const State& state,
                                                            const PHLWORKSPACE& activeWorkspaceOverride) const {
    if (state.collectionPolicy.onlyActiveWorkspace || state.managedWorkspaces.size() <= 1)
        return false;

    if (!window.window || window.isPinned || !window.targetMonitor || !window.window->m_workspace)
        return false;

    const auto workspace = window.window->m_workspace;
    if (!workspace || (workspace->type() == Workspace::eWorkspaceType::SPECIAL))
        return false;
    // A second tile's desktop is already on screen even though the physical
    // monitor has a different m_activeWorkspace. Keep its real scene endpoint.
    if (auto* tiles=TilesController::get();tiles && tiles->presented(workspace))
        return false;

    const auto activeWorkspace = activeWorkspaceForAnimationEndpoint(window, activeWorkspaceOverride);
    if (!activeWorkspace || (activeWorkspace->type() == Workspace::eWorkspaceType::SPECIAL))
        return false;

    return workspace != activeWorkspace;
}

Rect OverviewController::offscreenAnimationEndpointFor(const ManagedWindow& window, const Rect& baseRect, const PHLWORKSPACE& activeWorkspaceOverride) const {
    if (!window.targetMonitor)
        return baseRect;

    Rect bounds = makeRect(window.targetMonitor->m_position.x, window.targetMonitor->m_position.y, window.targetMonitor->m_size.x, window.targetMonitor->m_size.y);
    if (auto* tiles=TilesController::get();tiles && tiles->enabled(window.targetMonitor)) {
        const auto id=tiles->preferredTile(window.window?window.window->m_workspace:nullptr,window.targetMonitor);
        for (const auto& view:tiles->views(window.targetMonitor)) if (view.id==id)
            bounds={view.allocation.x,view.allocation.y,view.allocation.w,view.allocation.h};
    }
    if (bounds.width <= 1.0 || bounds.height <= 1.0)
        return baseRect;

    if (window.window && !window.isFloating && scrollingAlgorithmForWorkspace(window.window->m_workspace)) {
        const auto& layout=window.naturalGlobal;
        if (layout.x+layout.width<=bounds.x || layout.x>=bounds.x+bounds.width)
            return {layout.x+layout.width<=bounds.x?bounds.x-baseRect.width:bounds.x+bounds.width,
                    layout.y,baseRect.width,baseRect.height};
    }

    Vector2D direction;
    const auto workspace = window.window ? window.window->m_workspace : PHLWORKSPACE{};
    const auto activeWorkspace = activeWorkspaceForAnimationEndpoint(window, activeWorkspaceOverride);
    if (workspace && activeWorkspace && !(workspace->type() == Workspace::eWorkspaceType::SPECIAL) && !(activeWorkspace->type() == Workspace::eWorkspaceType::SPECIAL) && workspaceKey(workspace) >= 0 && workspaceKey(activeWorkspace) >= 0) {
        const bool incomingFromHighSide = shouldWrapWorkspaceIds(workspaceKey(workspace), workspaceKey(activeWorkspace)) ^ (workspaceKey(workspace) > workspaceKey(activeWorkspace));
        direction = predictedWorkspaceAnimationOffset(m_handle, window.targetMonitor, workspace, incomingFromHighSide, true);
        if (std::hypot(direction.x, direction.y) <= 1.0)
            direction = Vector2D{incomingFromHighSide ? 1.0 : -1.0, 0.0};
    }

    if (std::hypot(direction.x, direction.y) <= 0.001) {
        const double dx = window.targetGlobal.centerX() - bounds.centerX();
        const double dy = window.targetGlobal.centerY() - bounds.centerY();
        if (std::abs(dy) > std::abs(dx))
            direction = Vector2D{0.0, dy >= 0.0 ? 1.0 : -1.0};
        else
            direction = Vector2D{dx >= 0.0 ? 1.0 : -1.0, 0.0};
    }

    return moveRectOutsideBoundsAlongDirection(baseRect, bounds, direction.x, direction.y);
}

void OverviewController::applyOffscreenOpenAnimationEndpoints(State& state) const {
    for (auto& window : state.windows) {
        if (!shouldUseOffscreenAnimationEndpoint(window, state))
            continue;

        const Rect endpoint = offscreenAnimationEndpointFor(window, window.naturalGlobal);
        window.naturalGlobal = endpoint;
        window.exitGlobal = endpoint;
    }
}

void OverviewController::applyOffscreenExitAnimationEndpoints(State& state, const PHLWORKSPACE& activeWorkspaceOverride) const {
    StageController::prepareOverviewExit(state.participatingMonitors, activeWorkspaceOverride);
    for (auto& window : state.windows) {
        window.stageClosingEndpoint.reset();
        if (const auto destination = StageController::overviewDestination(window.window, activeWorkspaceOverride, window.exitGlobal)) {
            if (stage::overviewEndpointVisible(*destination) || destination->viewport.revealDecorations) {
                window.exitGlobal = destination->window;
                window.stageClosingEndpoint = destination;
            } else
                window.exitGlobal = offscreenAnimationEndpointFor(window, destination->window, activeWorkspaceOverride);
            continue;
        }
        if (!shouldUseOffscreenAnimationEndpoint(window, state, activeWorkspaceOverride))
            continue;

        window.exitGlobal = offscreenAnimationEndpointFor(window, window.exitGlobal, activeWorkspaceOverride);
    }
}

void OverviewController::prepareGestureCloseExitGeometry() {
    const auto predictedExitFocus = resolveGestureCloseFocus();
    const auto predictedExitWorkspace = predictedExitFocus ? predictedExitFocus->m_workspace : PHLWORKSPACE{};
    const auto predictedExitMonitor =
        predictedExitWorkspace && predictedExitWorkspace->m_monitor.lock() ? predictedExitWorkspace->m_monitor.lock() :
        (predictedExitFocus ? predictedExitFocus->m_monitor.lock() : PHLMONITOR{});
    const auto currentWorkspaceOnTargetMonitor = predictedExitMonitor ? predictedExitMonitor->m_activeWorkspace : PHLWORKSPACE{};
    const auto scrollingTranslation = predictedScrollingExitTranslation(predictedExitFocus);
    const bool workspaceSwitchOnExit =
        predictedExitWorkspace && predictedExitMonitor && !(predictedExitWorkspace->type() == Workspace::eWorkspaceType::SPECIAL) && currentWorkspaceOnTargetMonitor &&
        predictedExitWorkspace != currentWorkspaceOnTargetMonitor;

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] prepare gesture close exit";
        if (predictedExitFocus)
            out << " target=" << debugWindowLabel(predictedExitFocus);
        else
            out << " target=<null>";
        out << " workspaceSwitch=" << (workspaceSwitchOnExit ? 1 : 0);
        if (currentWorkspaceOnTargetMonitor)
            out << " currentWorkspace=" << workspaceKey(currentWorkspaceOnTargetMonitor);
        if (predictedExitWorkspace)
            out << " targetWorkspace=" << workspaceKey(predictedExitWorkspace);
        if (scrollingTranslation)
            out << " scrollingDelta=" << vectorToString(*scrollingTranslation);
        else
            out << " scrollingDelta=<none>";
        if (workspaceSwitchOnExit)
            out << " incomingWsDelta=0,0 (settled endpoint)";
        debugLog(out.str());
    }

    for (auto& managed : m_state.windows) {
        managed.exitGlobal = liveGlobalRectForWindow(managed.window);

        if (workspaceSwitchOnExit && managed.window && managed.window->m_workspace) {
            if (managed.window->m_workspace == predictedExitWorkspace) {
                const auto currentOffset = managed.window->m_workspace->m_renderOffset->value();
                managed.exitGlobal = gestureIncomingWorkspaceEndpoint(managed.exitGlobal, currentOffset.x, currentOffset.y);
            }
        }

        if (!scrollingTranslation || !predictedExitFocus || !managed.window || !managed.window->mapped())
            continue;

        if (managed.window->m_workspace != predictedExitFocus->m_workspace)
            continue;

        const auto layoutTarget = managed.window->layoutTarget();
        if (!layoutTarget || layoutTarget->floating())
            continue;

        managed.exitGlobal = translateRect(managed.exitGlobal, scrollingTranslation->x, scrollingTranslation->y);
    }

    applyOffscreenExitAnimationEndpoints(m_state, predictedExitWorkspace);
}

double OverviewController::overviewBorderOutsetForWindow(const PHLWINDOW& window) const {
    if (!windowDecorationsEnabled() || !window)
        return 0.0;

    const int borderSize = window->presentation().borderSize();
    if (borderSize <= 0 || window->backend().traits().suggestsNoBorder || Fullscreen::controller()->getFullscreenModes(window).internal == Fullscreen::FSMODE_FULLSCREEN)
        return 0.0;
    if (window->m_ruleApplicator && !window->m_ruleApplicator->decorate().valueOrDefault())
        return 0.0;

    return static_cast<double>(borderSize);
}

Rect OverviewController::overviewBorderOuterRectForWindow(const PHLWINDOW& window, const Rect& contentRect) const {
    const double outset = overviewBorderOutsetForWindow(window);
    return outset > 0.0 ? inflateRect(contentRect, outset, outset) : contentRect;
}

Rect OverviewController::overviewContentRectForBorderOuter(const PHLWINDOW& window, const Rect& outerRect) const {
    const double outset = overviewBorderOutsetForWindow(window);
    return outset > 0.0 ? deflateRectFromCenter(outerRect, outset, outset) : outerRect;
}

Rect OverviewController::overviewContentTargetForSlot(const PHLWINDOW& window, const PHLMONITOR& monitor, const WindowSlot& slot) const {
    if (!monitor)
        return slot.target;

    const Rect outerGlobal = makeRect(monitor->m_position.x + slot.target.x, monitor->m_position.y + slot.target.y, slot.target.width, slot.target.height);
    return overviewContentRectForBorderOuter(window, outerGlobal);
}

std::optional<OverviewController::WindowTransform> OverviewController::windowTransformFor(const PHLWINDOW& window, const PHLMONITOR& monitor) const {
    if (nativeWindowRenderActive() || !window || !monitor || !isVisible() || !ownsMonitor(monitor) || !shouldApplyOverviewTransform(window))
        return std::nullopt;

    const auto* managed = managedWindowFor(window);
    if (!managed || !managed->targetMonitor || managed->targetMonitor != monitor)
        return std::nullopt;

    Rect current;
    if (m_stripPreviewContext.active) {
        // Strip thumbnails should snapshot the fully-open mini preview, not the
        // main overview's current animation frame. In strip-only openings from
        // an empty workspace, using the opening snapshot geometry leaves hidden
        // workspaces at their off-screen render offsets and the thumbnail falls
        // back to wallpaper-only until another refresh happens.
        current = managed->targetGlobal;
    } else {
        current = workspaceTransitionRectForWindow(window).value_or(currentPreviewRect(*managed));
        if (const auto draggedPreview = draggedPreviewRenderRectFor(window); draggedPreview)
            current = *draggedPreview;
        else if (m_dropAnimation && m_dropAnimation->returning && m_dropAnimation->window == window) {
            const double raw = dropAnimationProgress();
            const double motion = 1.0 - std::pow(1.0 - raw, 3.0);
            current = lerpRect(m_dropAnimation->from, m_dropAnimation->to, motion);
        }
    }
    const Rect   actual = surfaceRenderGlobalRectForWindow(window);
    const double actualWidth = std::max(1.0, actual.width);
    const double actualHeight = std::max(1.0, actual.height);
    const double uniformScale = std::max(0.0, std::min(current.width / actualWidth, current.height / actualHeight));
    const Rect   fitted = makeRect(current.centerX() - actualWidth * uniformScale * 0.5, current.centerY() - actualHeight * uniformScale * 0.5,
                                   actualWidth * uniformScale, actualHeight * uniformScale);
    return WindowTransform{
        .actualGlobal = actual,
        .targetGlobal = fitted,
        .scaleX = uniformScale,
        .scaleY = uniformScale,
    };
}

bool OverviewController::transformSurfaceRenderDataForWindow(const PHLWINDOW& window, const PHLMONITOR& monitor, CSurfacePassElement::SRenderData& renderData) const {
    const auto transform = windowTransformFor(window, monitor);
    if (!transform)
        return false;

    const Vector2D originalPos = renderData.pos;
    const Vector2D originalLocalPos = renderData.localPos;
    const Vector2D effectiveOrigin = originalPos + originalLocalPos;
    const Vector2D transformedLocalPos = Vector2D(originalLocalPos.x * transform->scaleX, originalLocalPos.y * transform->scaleY);
    const Vector2D transformedEffectiveOrigin = Vector2D(transform->targetGlobal.x + (effectiveOrigin.x - transform->actualGlobal.x) * transform->scaleX,
                                                         transform->targetGlobal.y + (effectiveOrigin.y - transform->actualGlobal.y) * transform->scaleY);

    renderData.pos = transformedEffectiveOrigin - transformedLocalPos;
    renderData.localPos = transformedLocalPos;
    renderData.w = std::max(1.0, renderData.w * transform->scaleX);
    renderData.h = std::max(1.0, renderData.h * transform->scaleY);
    if (!renderData.dontRound && renderData.rounding.isRounded()) {
        const double scale = previewDecorationRoundingScale(monitor);
        renderData.rounding = previewSurfaceRadii(renderData.rounding, scale, {renderData.w, renderData.h});
        renderData.dontRound = !renderData.rounding.isRounded();
    }

    // Keep overview previews independent from normal-layout monitor clipping.
    renderData.clipBox = {};

    return true;
}

bool OverviewController::adjustTransformedSurfaceBoxSize(const CSurfacePassElement::SRenderData& renderData, const PHLMONITOR& monitor, CBox& box) const {
    if (renderData.mainSurface)
        return false;

    const auto transform = windowTransformFor(renderData.pWindow, monitor);
    if (!transform)
        return false;

    Vector2D baseSize{box.width, box.height};
    if (renderData.surface) {
        if (renderData.surface->m_current.viewport.hasDestination)
            baseSize = renderData.surface->m_current.viewport.destination;
        else if (renderData.surface->m_current.viewport.hasSource)
            baseSize = renderData.surface->m_current.viewport.source.size();
        else
            baseSize = renderData.surface->m_current.size;
    }

    box.width = std::max(1.0, baseSize.x * transform->scaleX);
    box.height = std::max(1.0, baseSize.y * transform->scaleY);
    return true;
}

double OverviewController::hiddenStripLayerProgress(const PHLLS& layer, const PHLMONITOR& monitor) const {
    if (!shouldHideLayerSurface(layer, monitor))
        return 0.0;

    return clampUnit(visualProgress());
}

void OverviewController::clearHiddenStripLayerProxies() {
    cancelAndClearTimer(m_hiddenStripProxyRefreshTimer);
    m_hiddenStripProxyRefresh.reset();
    m_hiddenStripLayerProxies.clear();
}

OverviewController::HiddenStripLayerProxy* OverviewController::hiddenStripLayerProxyFor(const PHLLS& layer, const PHLMONITOR& monitor) {
    const auto it = std::find_if(m_hiddenStripLayerProxies.begin(), m_hiddenStripLayerProxies.end(),
                                 [&](const HiddenStripLayerProxy& proxy) { return proxy.layer == layer && proxy.monitor == monitor; });
    return it == m_hiddenStripLayerProxies.end() ? nullptr : &*it;
}

const OverviewController::HiddenStripLayerProxy* OverviewController::hiddenStripLayerProxyFor(const PHLLS& layer, const PHLMONITOR& monitor) const {
    const auto it = std::find_if(m_hiddenStripLayerProxies.begin(), m_hiddenStripLayerProxies.end(),
                                 [&](const HiddenStripLayerProxy& proxy) { return proxy.layer == layer && proxy.monitor == monitor; });
    return it == m_hiddenStripLayerProxies.end() ? nullptr : &*it;
}

bool OverviewController::captureHiddenStripLayerProxy(const PHLLS& layer, const PHLMONITOR& monitor) {
    if (insideRenderLifecycle() || (Render::GL::gl() && renderContext().m_data.pMonitor)) {
        m_hiddenStripProxyRefresh.request();
        scheduleHiddenStripLayerProxyRefresh();
        return false;
    }
    if (!layer || !monitor || !Render::renderer() || !Render::GL::gl() || !shouldHideLayerSurface(layer, monitor))
        return false;

    constexpr double kHiddenStripBlurPaddingLogical = 24.0;
    const Rect capturedRectGlobal = makeRect(layer->m_geometry.x, layer->m_geometry.y, layer->m_geometry.w, layer->m_geometry.h);
    const Rect proxyRectGlobal =
        makeRect(capturedRectGlobal.x - kHiddenStripBlurPaddingLogical, capturedRectGlobal.y - kHiddenStripBlurPaddingLogical,
                 capturedRectGlobal.width + kHiddenStripBlurPaddingLogical * 2.0, capturedRectGlobal.height + kHiddenStripBlurPaddingLogical * 2.0);
    if (capturedRectGlobal.width <= 1.0 || capturedRectGlobal.height <= 1.0) {
        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] strip-bar capture skipped namespace=" << layer->m_namespace << " monitor=" << monitor->m_name
                << " captured=" << rectToString(capturedRectGlobal);
            debugLog(out.str());
        }
        return false;
    }

    const int fbWidth = std::max(1, static_cast<int>(std::ceil(proxyRectGlobal.width * renderScaleForMonitor(monitor))));
    const int fbHeight = std::max(1, static_cast<int>(std::ceil(proxyRectGlobal.height * renderScaleForMonitor(monitor))));

    // Snapshot rendering can emit render events; keep our overlay out of it.
    ++m_stripSnapshotRenderDepth;
    Hyprutils::Utils::CScopeGuard restoreDepth{[this] { --m_stripSnapshotRenderDepth; }};
    Render::GL::gl()->makeEGLCurrent();
    auto sourceFramebuffer = layerFramebufferFor(layer);
    if (!sourceFramebuffer || !sourceFramebuffer->isAllocated() || !sourceFramebuffer->getTexture()) {
        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] strip-bar capture missing source namespace=" << layer->m_namespace << " monitor=" << monitor->m_name;
            debugLog(out.str());
        }
        return false;
    }

    sourceFramebuffer = normalizeMonitorFramebuffer(monitor, sourceFramebuffer, "hymission normalized hidden strip layer");
    if (!sourceFramebuffer) {
        if (debugLogsEnabled())
            debugLog("[hymission] strip-bar capture failed to normalize rotated monitor framebuffer");
        return false;
    }

    // Build into fresh storage. Allocation, cropping, blitting or blur failure
    // must not destroy the last usable proxy (including its old geometry).
    HiddenStripLayerProxy candidate;
    candidate.layer = layer;
    candidate.monitor = monitor;
    auto* existing = &candidate;
    existing->capturedRectGlobal = capturedRectGlobal;
    existing->proxyRectGlobal = proxyRectGlobal;
    existing->snapshotSize = Vector2D{static_cast<double>(fbWidth), static_cast<double>(fbHeight)};
    if (!existing->framebuffer)
        existing->framebuffer = createFramebuffer("hymission hidden strip layer");
    for (auto& blurredFramebuffer : existing->blurredFramebuffers) {
        if (!blurredFramebuffer)
            blurredFramebuffer = createFramebuffer("hymission hidden strip layer blur");
    }

    if (!existing->framebuffer)
        return false;

    if (!existing->framebuffer->isAllocated() || std::abs(existing->framebuffer->m_size.x - fbWidth) > 0.5 || std::abs(existing->framebuffer->m_size.y - fbHeight) > 0.5) {
        existing->framebuffer->release();
        if (!allocateSnapshotFramebufferLike(*existing->framebuffer, *sourceFramebuffer, fbWidth, fbHeight)) {
            if (debugLogsEnabled()) {
                std::ostringstream out;
                out << "[hymission] strip-bar capture framebuffer alloc failed namespace=" << layer->m_namespace << " monitor=" << monitor->m_name
                    << " fb=(" << fbWidth << "x" << fbHeight << ")";
                debugLog(out.str());
            }
            return false;
        }
        setFramebufferLinearFiltering(*existing->framebuffer);
    }

    for (auto& blurredFramebuffer : existing->blurredFramebuffers) {
        if (!blurredFramebuffer)
            return false;
        if (!blurredFramebuffer->isAllocated() || std::abs(blurredFramebuffer->m_size.x - fbWidth) > 0.5 || std::abs(blurredFramebuffer->m_size.y - fbHeight) > 0.5) {
            blurredFramebuffer->release();
            if (!allocateSnapshotFramebufferLike(*blurredFramebuffer, *sourceFramebuffer, fbWidth, fbHeight)) {
                if (debugLogsEnabled()) {
                    std::ostringstream out;
                    out << "[hymission] strip-bar capture blur framebuffer alloc failed namespace=" << layer->m_namespace << " monitor=" << monitor->m_name
                        << " fb=(" << fbWidth << "x" << fbHeight << ")";
                    debugLog(out.str());
                }
                return false;
            }
            setFramebufferLinearFiltering(*blurredFramebuffer);
        }
    }

    const double monitorRenderWidth = std::max(1.0, static_cast<double>(monitor->m_size.x) * renderScaleForMonitor(monitor));
    const double monitorRenderHeight = std::max(1.0, static_cast<double>(monitor->m_size.y) * renderScaleForMonitor(monitor));
    const Rect   proxyRectRenderLocal = rectToMonitorRenderLocal(proxyRectGlobal, monitor);
    const Rect   capturedRectRenderLocal = rectToMonitorRenderLocal(capturedRectGlobal, monitor);
    const double targetOffsetX = capturedRectRenderLocal.x - proxyRectRenderLocal.x;
    const double targetOffsetY = capturedRectRenderLocal.y - proxyRectRenderLocal.y;
    constexpr double kSnapshotSizeTolerance = 2.0;
    const bool       sourceMatchesProxy =
        std::abs(sourceFramebuffer->m_size.x - static_cast<double>(fbWidth)) <= kSnapshotSizeTolerance &&
        std::abs(sourceFramebuffer->m_size.y - static_cast<double>(fbHeight)) <= kSnapshotSizeTolerance;
    const bool sourceMatchesCaptured =
        std::abs(sourceFramebuffer->m_size.x - capturedRectRenderLocal.width) <= kSnapshotSizeTolerance &&
        std::abs(sourceFramebuffer->m_size.y - capturedRectRenderLocal.height) <= kSnapshotSizeTolerance;
    const bool sourceMatchesMonitor =
        std::abs(sourceFramebuffer->m_size.x - monitorRenderWidth) <= kSnapshotSizeTolerance &&
        std::abs(sourceFramebuffer->m_size.y - monitorRenderHeight) <= kSnapshotSizeTolerance;

    Rect         sourceRect = makeRect(0.0, 0.0, sourceFramebuffer->m_size.x, sourceFramebuffer->m_size.y);
    Rect         targetRect = makeRect(targetOffsetX, targetOffsetY, sourceFramebuffer->m_size.x, sourceFramebuffer->m_size.y);
    SP<Render::IFramebuffer> croppedFramebuffer;
    bool                     useCroppedFramebuffer = false;
    if (sourceMatchesProxy) {
        targetRect = makeRect(0.0, 0.0, sourceFramebuffer->m_size.x, sourceFramebuffer->m_size.y);
    } else if (sourceMatchesCaptured) {
        targetRect = makeRect(targetOffsetX, targetOffsetY, sourceFramebuffer->m_size.x, sourceFramebuffer->m_size.y);
    } else if (sourceMatchesMonitor) {
        const double sourceX = std::clamp(capturedRectRenderLocal.x * sourceFramebuffer->m_size.x / monitorRenderWidth, 0.0,
                                          std::max(0.0, sourceFramebuffer->m_size.x - capturedRectRenderLocal.width));
        const double sourceY = std::clamp(capturedRectRenderLocal.y * sourceFramebuffer->m_size.y / monitorRenderHeight, 0.0,
                                          std::max(0.0, sourceFramebuffer->m_size.y - capturedRectRenderLocal.height));
        const int croppedWidth = std::max(1, static_cast<int>(std::lround(capturedRectRenderLocal.width)));
        const int croppedHeight = std::max(1, static_cast<int>(std::lround(capturedRectRenderLocal.height)));
        croppedFramebuffer = createFramebuffer("hymission hidden strip layer crop");
        if (!croppedFramebuffer || !allocateSnapshotFramebufferLike(*croppedFramebuffer, *sourceFramebuffer, croppedWidth, croppedHeight)) {
            if (debugLogsEnabled()) {
                std::ostringstream out;
                out << "[hymission] strip-bar capture cropped framebuffer alloc failed namespace=" << layer->m_namespace << " monitor=" << monitor->m_name
                    << " fb=(" << croppedWidth << "x" << croppedHeight << ")";
                debugLog(out.str());
            }
            return false;
        }
        setFramebufferLinearFiltering(*croppedFramebuffer);

        if (!renderTextureIntoFramebuffer(monitor, croppedFramebuffer, sourceFramebuffer->getTexture(),
                                          CBox(-sourceX, -sourceY, sourceFramebuffer->m_size.x, sourceFramebuffer->m_size.y))) {
            if (debugLogsEnabled()) {
                std::ostringstream out;
                out << "[hymission] strip-bar capture cropped blit failed namespace=" << layer->m_namespace << " monitor=" << monitor->m_name
                    << " sourceOffset=(" << sourceX << "," << sourceY << ")";
                debugLog(out.str());
            }
            return false;
        }

        sourceRect = makeRect(0.0, 0.0, croppedFramebuffer->m_size.x, croppedFramebuffer->m_size.y);
        targetRect = makeRect(targetOffsetX, targetOffsetY, capturedRectRenderLocal.width, capturedRectRenderLocal.height);
        useCroppedFramebuffer = true;
    }

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] strip-bar capture namespace=" << layer->m_namespace << " monitor=" << monitor->m_name
            << " captured=" << rectToString(capturedRectGlobal) << " proxy=" << rectToString(proxyRectGlobal)
            << " capturedRender=" << rectToString(capturedRectRenderLocal) << " proxyRender=" << rectToString(proxyRectRenderLocal)
            << " targetOffset=(" << targetOffsetX << "," << targetOffsetY << ")"
            << " sourceFb=(" << sourceFramebuffer->m_size.x << "x" << sourceFramebuffer->m_size.y << ")"
            << " fb=(" << fbWidth << "x" << fbHeight << ")"
            << " matchProxy=" << sourceMatchesProxy << " matchCaptured=" << sourceMatchesCaptured << " matchMonitor=" << sourceMatchesMonitor
            << " sourceRect=" << rectToString(sourceRect) << " targetRect=" << rectToString(targetRect);
        debugLog(out.str());
    }

    auto& blitSourceFramebuffer = useCroppedFramebuffer ? *croppedFramebuffer : *sourceFramebuffer;
    if (!blitFramebufferRegion(blitSourceFramebuffer, *existing->framebuffer, sourceRect, targetRect)) {
        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] strip-bar capture blit failed namespace=" << layer->m_namespace << " monitor=" << monitor->m_name
                << " sourceRect=" << rectToString(sourceRect) << " targetRect=" << rectToString(targetRect);
            debugLog(out.str());
        }
        return false;
    }

    if (!buildBlurredProxyFramebuffers(existing->framebuffer, existing->blurredFramebuffers)) {
        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] strip-bar capture blur build failed namespace=" << layer->m_namespace << " monitor=" << monitor->m_name;
            debugLog(out.str());
        }
        return false;
    }

    if (auto* previous = hiddenStripLayerProxyFor(layer, monitor))
        *previous = std::move(candidate);
    else
        m_hiddenStripLayerProxies.push_back(std::move(candidate));
    return true;
}

void OverviewController::scheduleHiddenStripLayerProxyRefresh() {
    if (!m_hiddenStripProxyRefresh.pending() || m_hiddenStripProxyRefreshTimer || !EventLoop::mgr())
        return;

    armOrRescheduleTimer(m_hiddenStripProxyRefreshTimer, std::chrono::milliseconds(1), [this](SP<EventLoop::CEventLoopTimer>, void*) {
        cancelAndClearTimer(m_hiddenStripProxyRefreshTimer);
        if (g_controller != this || sessionLocked())
            return;
        // A nested event loop may fire this during rendering. Leave it pending;
        // POST_WINDOWS will queue the next attempt. Never self-reschedule here.
        if (insideRenderLifecycle() || (Render::GL::gl() && renderContext().m_data.pMonitor))
            return;
        if (m_hiddenStripProxyRefresh.pending()) {
            syncHiddenStripLayerProxies();
            if (isVisible())
                damageOwnedMonitors();
        }
    });
}

void OverviewController::syncHiddenStripLayerProxies() {
    if (!isVisible() || !workspaceStripEnabled(m_state) || !hideBarsWhenStripShownEnabled() || !hideBarAnimationEffectsEnabled()) {
        clearHiddenStripLayerProxies();
        return;
    }

    m_hiddenStripProxyRefresh.request();
    if (!m_hiddenStripProxyRefresh.take(insideRenderLifecycle() || (Render::GL::gl() && renderContext().m_data.pMonitor))) {
        scheduleHiddenStripLayerProxyRefresh();
        return;
    }
    cancelAndClearTimer(m_hiddenStripProxyRefreshTimer);

    std::vector<std::pair<PHLLS, PHLMONITOR>> desired;
    for (const auto& layer : Desktop::viewState()->layers()) {
        const auto monitor = layer ? layer->m_monitor.lock() : PHLMONITOR{};
        if (!shouldHideLayerSurface(layer, monitor))
            continue;

        desired.emplace_back(layer, monitor);
        const bool captured = captureHiddenStripLayerProxy(layer, monitor);
        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] strip-bar sync namespace=" << layer->m_namespace << " monitor="
                << (monitor ? monitor->m_name : std::string("<null-monitor>")) << " captured=" << (captured ? 1 : 0);
            debugLog(out.str());
        }
    }

    m_hiddenStripLayerProxies.erase(std::remove_if(m_hiddenStripLayerProxies.begin(), m_hiddenStripLayerProxies.end(),
                                                   [&](const HiddenStripLayerProxy& proxy) {
                                                       return std::none_of(desired.begin(), desired.end(), [&](const auto& entry) {
                                                           return entry.first == proxy.layer && entry.second == proxy.monitor;
                                                       });
                                                   }),
                                    m_hiddenStripLayerProxies.end());
}

Rect OverviewController::hiddenStripLayerProxyRect(const HiddenStripLayerProxy& proxy) const {
    const double hiddenness = hiddenStripLayerProgress(proxy.layer, proxy.monitor);
    const auto   anchor = parseWorkspaceStripAnchor(workspaceStripAnchor());
    const double scaleTarget = 1.0 / hideBarAnimationScaleDivisor();
    const double scale = 1.0 - (1.0 - scaleTarget) * hiddenness;
    const Rect   stripBand = workspaceStripBandRectForMonitor(proxy.monitor, m_state);
    const double moveMultiplier = hideBarAnimationMoveMultiplier();

    // Layer surfaces can include a large transparent popup area. Scale about
    // the reserved bar's center, independently of the strip's slide direction.
    std::optional<Direction> barEdge;
    double exclusive = 0.0;
    if (const auto resource = proxy.layer ? proxy.layer->m_layerSurface.lock() : nullptr) {
        const auto& state = resource->m_current;
        exclusive = state.exclusive;
        const auto anchors = state.anchor;
        auto edge = static_cast<uint32_t>(state.exclusiveEdge);
        if (!edge) {
            const auto vertical = anchors & (ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM);
            const auto horizontal = anchors & (ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
            if (vertical == ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP || vertical == ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM)
                edge = vertical;
            else if (horizontal == ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT || horizontal == ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT)
                edge = horizontal;
        }
        switch (edge) {
            case ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP: barEdge = Direction::Up; break;
            case ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM: barEdge = Direction::Down; break;
            case ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT: barEdge = Direction::Left; break;
            case ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT: barEdge = Direction::Right; break;
            default: break;
        }
    }
    Rect rect = scaleBarProxyRect(proxy.proxyRectGlobal, proxy.capturedRectGlobal, barEdge, exclusive, scale);
    switch (anchor) {
        case WorkspaceStripAnchor::Left:
            rect = translateRect(rect, stripBand.width * hiddenness * moveMultiplier, 0.0);
            break;
        case WorkspaceStripAnchor::Right:
            rect = translateRect(rect, -stripBand.width * hiddenness * moveMultiplier, 0.0);
            break;
        case WorkspaceStripAnchor::Top:
        default:
            rect = translateRect(rect, 0.0, stripBand.height * hiddenness * moveMultiplier);
            break;
    }

    return rect;
}

bool OverviewController::shouldRenderHiddenStripLayerProxy(const PHLLS& layer, const PHLMONITOR& monitor) const {
    if (!shouldHideLayerSurface(layer, monitor))
        return false;

    // Closing completion schedules deferred deactivate before the overlay pass
    // is emitted again. Hand rendering back to the real layer immediately so
    // there is no one-frame gap where both the live bar and proxy are absent.
    if (m_deactivatePending)
        return false;

    const auto* proxy = hiddenStripLayerProxyFor(layer, monitor);
    auto*       framebuffer = proxy && proxy->framebuffer ? proxy->framebuffer.get() : nullptr;
    return proxy && framebuffer && framebuffer->isAllocated() && framebuffer->getTexture();
}

void OverviewController::renderHiddenStripLayerProxies() const {
    if (m_hiddenStripLayerProxies.empty() || !Render::GL::gl() || !hideBarAnimationEffectsEnabled())
        return;

    const auto renderMonitor = renderContext().m_data.pMonitor.lock();
    if (!renderMonitor)
        return;

    for (const auto& proxy : m_hiddenStripLayerProxies) {
        if (!proxy.layer || !proxy.monitor || proxy.monitor != renderMonitor)
            continue;
        if (!shouldHideLayerSurface(proxy.layer, renderMonitor))
            continue;

        auto* sourceFramebuffer = proxy.framebuffer ? proxy.framebuffer.get() : nullptr;
        if (!sourceFramebuffer || !sourceFramebuffer->isAllocated() || !sourceFramebuffer->getTexture())
            continue;

        const double hiddenness = hiddenStripLayerProgress(proxy.layer, renderMonitor);
        const double alphaEnd = hideBarAnimationAlphaEnd();
        const float  proxyAlpha = static_cast<float>(std::clamp(1.0 + (alphaEnd - 1.0) * hiddenness, 0.0, 1.0));
        if (proxyAlpha <= 0.001F)
            continue;

        const float blurStrength =
            hideBarAnimationBlurEnabled() ? static_cast<float>(easeOutCubic(clampUnit((hiddenness - 0.12) / 0.38))) : 0.0F;
        const float sharpAlpha = hideBarAnimationBlurEnabled() ? (proxyAlpha * std::pow(std::max(0.0F, 1.0F - blurStrength), 2.0F)) : proxyAlpha;
        const float blurredAlpha = hideBarAnimationBlurEnabled() ? (proxyAlpha * std::clamp(0.2F + 0.8F * blurStrength, 0.0F, 1.0F)) : 0.0F;
        const Rect  targetRect = rectToMonitorRenderLocal(hiddenStripLayerProxyRect(proxy), renderMonitor);
        if (targetRect.width <= 0.0 || targetRect.height <= 0.0)
            continue;

        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] strip-bar render namespace=" << proxy.layer->m_namespace << " monitor=" << renderMonitor->m_name
                << " hiddenness=" << hiddenness << " proxyAlpha=" << proxyAlpha << " blurStrength=" << blurStrength
                << " proxyRect=" << rectToString(proxy.proxyRectGlobal) << " capturedRect=" << rectToString(proxy.capturedRectGlobal)
                << " targetRect=" << rectToString(targetRect);
            debugLog(out.str());
        }

        if (sharpAlpha > 0.002F)
            Render::GL::gl()->renderTexture(renderContext(), sourceFramebuffer->getTexture(), toBox(targetRect), {.a = sharpAlpha});

        if (blurredAlpha <= 0.002F)
            continue;

        constexpr std::size_t blurLevelCount = 4;
        const float           blurLevel = std::clamp(blurStrength * static_cast<float>(blurLevelCount - 1), 0.0F, static_cast<float>(blurLevelCount - 1));
        const auto            lowerIndex = static_cast<std::size_t>(std::floor(blurLevel));
        const auto            upperIndex = std::min(blurLevelCount - 1, lowerIndex + 1);
        const float           upperWeight = std::clamp(blurLevel - static_cast<float>(lowerIndex), 0.0F, 1.0F);
        const float           lowerWeight = 1.0F - upperWeight;

        const auto renderBlurLevel = [&](std::size_t index, float alpha) {
            auto* blurredFramebuffer = index < proxy.blurredFramebuffers.size() && proxy.blurredFramebuffers[index] ? proxy.blurredFramebuffers[index].get() : nullptr;
            if (!blurredFramebuffer || !blurredFramebuffer->isAllocated() || !blurredFramebuffer->getTexture() || alpha <= 0.002F)
                return;
            Render::GL::gl()->renderTexture(renderContext(), blurredFramebuffer->getTexture(), toBox(targetRect), {.a = alpha});
        };

        renderBlurLevel(lowerIndex, blurredAlpha * lowerWeight);
        if (upperIndex != lowerIndex)
            renderBlurLevel(upperIndex, blurredAlpha * upperWeight);
    }
}

bool OverviewController::shouldSuppressSurfaceBlur(void* surfacePassThisptr) const {
    // A strip snapshot is rendered into an arbitrary-size export framebuffer.
    // Hyprland's blur path temporarily binds the monitor blur/main FBs, and
    // CGLFramebuffer::bind() resets the viewport to monitor->m_pixelSize. On a
    // rotated output that swaps the export viewport dimensions mid-pass.
    if (!m_stripPreviewContext.active)
        return false;

    const auto* renderData = surfaceRenderDataMutable(surfacePassThisptr);
    if (!renderData || !renderData->pWindow || renderData->popup || !renderData->blur)
        return false;

    const auto monitor = renderData->pMonitor.lock();
    if (!monitor || !ownsMonitor(monitor) || !shouldApplyOverviewTransform(renderData->pWindow) || previewMonitorForWindow(renderData->pWindow) != monitor)
        return false;

    if (debugSurfaceLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] blur suppress " << debugWindowLabel(renderData->pWindow) << " phase="
            << (m_state.phase == Phase::Opening ? "opening" : m_state.phase == Phase::Closing ? "closing" : "active");
        debugSurfaceLog(out.str());
    }

    return true;
}

bool OverviewController::prepareSurfaceRenderData(void* surfacePassThisptr, const char* context, CSurfacePassElement::SRenderData*& renderData, PHLMONITOR& monitor,
                                                  SurfaceRenderDataSnapshot& snapshot) const {
    renderData = surfaceRenderDataMutable(surfacePassThisptr);
    if (!renderData || !renderData->pWindow)
        return false;

    monitor = renderData->pMonitor.lock();
    if (!monitor || !isVisible() || !ownsMonitor(monitor) || !shouldApplyOverviewTransform(renderData->pWindow) || previewMonitorForWindow(renderData->pWindow) != monitor)
        return false;

    snapshot = {
        .pos = renderData->pos,
        .localPos = renderData->localPos,
        .w = renderData->w,
        .h = renderData->h,
        .rounding = renderData->rounding,
        .dontRound = renderData->dontRound,
        .roundingPower = renderData->roundingPower,
        .alpha = renderData->alpha,
        .fadeAlpha = renderData->fadeAlpha,
        .blur = renderData->blur,
        .blockBlurOptimization = renderData->blockBlurOptimization,
        .clipBox = renderData->clipBox,
    };

    const bool transformed = transformSurfaceRenderDataForWindow(renderData->pWindow, monitor, *renderData);
    if (transformed) {
        // Moving previews need the backdrop at their displayed position. Keep
        // blur planning and drawing on the same live path; the native cached
        // desktop blur is not a substitute for the transformed composition.
        renderData->blockBlurOptimization = true;
        renderData->alpha = managedPreviewAlphaFor(renderData->pWindow, snapshot.alpha);
        if (!isWindowFadingOut(renderData->pWindow))
            renderData->fadeAlpha = 1.0F;
        if (m_stripPreviewContext.active) {
            // needsLiveBlur()/needsPrecomputeBlur() are hooked as well, but the
            // draw path reads this flag again. Keep the entire snapshot pass
            // away from monitor-sized blur framebuffers.
            renderData->blur = false;
            renderData->blockBlurOptimization = true;
        }
    }

    if (transformed && debugSurfaceLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] surface " << (context ? context : "?") << ' ' << debugWindowLabel(renderData->pWindow) << " main=" << renderData->mainSurface
            << " popup=" << renderData->popup << " monitor=" << monitor->m_name << " pos=" << vectorToString(snapshot.pos) << "->" << vectorToString(renderData->pos)
            << " local=" << vectorToString(snapshot.localPos) << "->" << vectorToString(renderData->localPos) << " size=" << snapshot.w << 'x' << snapshot.h << "->"
            << renderData->w << 'x' << renderData->h << " alpha=" << snapshot.alpha << "->" << renderData->alpha << " fadeAlpha=" << snapshot.fadeAlpha << "->"
            << renderData->fadeAlpha << " clip=" << boxToString(snapshot.clipBox) << "->"
            << boxToString(renderData->clipBox);
        debugSurfaceLog(out.str());
    }

    return transformed;
}

void OverviewController::restoreSurfaceRenderData(CSurfacePassElement::SRenderData* renderData, const SurfaceRenderDataSnapshot& snapshot) const {
    if (!renderData)
        return;

    renderData->pos = snapshot.pos;
    renderData->localPos = snapshot.localPos;
    renderData->w = snapshot.w;
    renderData->h = snapshot.h;
    renderData->rounding = snapshot.rounding;
    renderData->dontRound = snapshot.dontRound;
    renderData->roundingPower = snapshot.roundingPower;
    renderData->alpha = snapshot.alpha;
    renderData->fadeAlpha = snapshot.fadeAlpha;
    renderData->blur = snapshot.blur;
    renderData->blockBlurOptimization = snapshot.blockBlurOptimization;
    renderData->clipBox = snapshot.clipBox;
}

std::optional<std::size_t> OverviewController::hitTestTarget(double x, double y) const {
    if (m_state.engine == LayoutEngine::Thumbnail)
        return hitTestPreviewTarget(x, y);

    const auto hitLayer = [&](bool floatingOverlay) -> std::optional<std::size_t> {
        std::optional<std::size_t> bestIndex;
        double                     bestDistance = std::numeric_limits<double>::infinity();

        for (std::size_t index = 0; index < m_state.windows.size(); ++index) {
            const auto& managed = m_state.windows[index];
            if (managed.dragOnly || managed.isNiriFloatingOverlay != floatingOverlay || !pointInWindowTile(managed,x,y))
                continue;

            const Rect rect = currentPreviewRect(managed);
            if (!rectContainsPoint(rect, x, y))
                continue;

            const double distance = rectCenterDistanceSquared(rect, x, y);
            if (!bestIndex || distance < bestDistance) {
                bestIndex = index;
                bestDistance = distance;
            }
        }

        return bestIndex;
    };

    if (const auto floating = hitLayer(true))
        return floating;

    return hitLayer(false);
}

std::optional<std::size_t> OverviewController::hitTestPreviewTarget(double x, double y) const {
    const auto hitLayer = [&](bool floatingOverlay) -> std::optional<std::size_t> {
        std::optional<std::size_t> bestIndex;
        double                     bestDistance = std::numeric_limits<double>::infinity();

        for (std::size_t index = 0; index < m_state.windows.size(); ++index) {
            const auto& managed = m_state.windows[index];
            if (managed.dragOnly || managed.isNiriFloatingOverlay != floatingOverlay || !pointInWindowTile(managed,x,y))
                continue;

            const Rect rect = currentPreviewRect(managed);
            if (!rectContainsPoint(rect, x, y))
                continue;

            const double distance = rectCenterDistanceSquared(rect, x, y);
            if (!bestIndex || distance < bestDistance) {
                bestIndex = index;
                bestDistance = distance;
            }
        }

        return bestIndex;
    };

    if (const auto floating = hitLayer(true))
        return floating;

    return hitLayer(false);
}

std::optional<std::size_t> OverviewController::hitTestThumbnailDropTarget(double x, double y, std::size_t draggedIndex) const {
    if (m_state.engine != LayoutEngine::Thumbnail || draggedIndex >= m_state.windows.size())
        return std::nullopt;

    const auto& dragged = m_state.windows[draggedIndex];
    if (!dragged.window)
        return std::nullopt;

    const auto sourceWorkspace = dragged.window->m_workspace;
    const auto sourceGroup = dragged.slot.rowGroup;
    std::unordered_map<std::size_t, Rect> groupRects;
    for (const auto& managed : m_state.windows) {
        if (managed.dragOnly)
            continue;
        const auto targetGroup = managed.slot.rowGroup;
        if (targetGroup == sourceGroup || targetGroup >= m_state.managedWorkspaces.size())
            continue;

        const auto targetWorkspace = m_state.managedWorkspaces[targetGroup];
        if (!targetWorkspace || targetWorkspace == sourceWorkspace)
            continue;

        const Rect r = currentPreviewRect(managed);
        auto       it = groupRects.find(targetGroup);
        if (it == groupRects.end()) {
            groupRects[targetGroup] = r;
        } else {
            Rect& g = it->second;
            const double oldRight = g.x + g.width;
            const double oldBottom = g.y + g.height;
            g.x = std::min(g.x, r.x);
            g.y = std::min(g.y, r.y);
            g.width = std::max(oldRight, r.x + r.width) - g.x;
            g.height = std::max(oldBottom, r.y + r.height) - g.y;
        }
    }

    std::optional<std::size_t> bestIndex;
    double                     bestDistance = std::numeric_limits<double>::infinity();
    std::unordered_set<std::size_t> visitedGroups;
    for (std::size_t index = 0; index < m_state.windows.size(); ++index) {
        if (m_state.windows[index].dragOnly)
            continue;
        const auto targetGroup = m_state.windows[index].slot.rowGroup;
        if (targetGroup == sourceGroup || visitedGroups.count(targetGroup))
            continue;

        visitedGroups.insert(targetGroup);
        auto it = groupRects.find(targetGroup);
        if (it == groupRects.end() || !rectContainsPoint(it->second, x, y))
            continue;

        const double distance = rectCenterDistanceSquared(it->second, x, y);
        if (!bestIndex || distance < bestDistance) {
            bestIndex = index;
            bestDistance = distance;
        }
    }

    return bestIndex;
}

std::optional<OverviewController::DragPreviewTarget> OverviewController::draggedPreviewTargetFor(const PHLWINDOW& window) const {
    if (!window || !m_draggedWindowIndex || *m_draggedWindowIndex >= m_state.windows.size())
        return std::nullopt;

    const auto& dragged = m_state.windows[*m_draggedWindowIndex];
    if (dragged.window != window)
        return std::nullopt;

    const auto monitor = dragged.targetMonitor;
    if (!monitor || monitor->m_size.x <= 0.0 || monitor->m_size.y <= 0.0)
        return std::nullopt;

    const Vector2D pointer = Input::mgr()->getMouseCoordsInternal();
    const Rect actual = surfaceRenderGlobalRectForWindow(window);
    const auto previewForArea = [&](const Rect& area, std::optional<Rect> predictedPreview = std::nullopt) -> std::optional<DragPreviewTarget> {
        if (area.width <= 1.0 || area.height <= 1.0 || !rectContainsPoint(area, pointer.x, pointer.y))
            return std::nullopt;

        const double scaleX = area.width / std::max(1.0, static_cast<double>(monitor->m_size.x));
        const double scaleY = area.height / std::max(1.0, static_cast<double>(monitor->m_size.y));
        Rect mapped = predictedPreview.value_or(
            makeRect(area.x + (actual.x - monitor->m_position.x) * scaleX, area.y + (actual.y - monitor->m_position.y) * scaleY,
                     actual.width * scaleX, actual.height * scaleY));
        mapped.width = std::clamp(mapped.width, 1.0, area.width);
        mapped.height = std::clamp(mapped.height, 1.0, area.height);
        mapped.x = std::clamp(mapped.x, area.x, area.x + area.width - mapped.width);
        mapped.y = std::clamp(mapped.y, area.y, area.y + area.height - mapped.height);

        return DragPreviewTarget{.area = area, .preview = mapped, .blend = 1.0};
    };

    if (m_state.hoveredStripIndex && *m_state.hoveredStripIndex < m_state.stripEntries.size()) {
        const auto& entry = m_state.stripEntries[*m_state.hoveredStripIndex];
        if (entry.monitor == monitor && (!entry.workspace || entry.workspace != window->m_workspace)) {
            const Rect animatedArea = animatedWorkspaceStripRect(entry.rect, monitor);
            std::optional<Rect> predictedPreview;
            if (entry.snapshot && entry.snapshot->dropPreview) {
                if (entry.snapshot->dropPreviewRect && entry.rect.width > 0.0 && entry.rect.height > 0.0) {
                    const auto& stored = *entry.snapshot->dropPreviewRect;
                    const double animatedScaleX = animatedArea.width / entry.rect.width;
                    const double animatedScaleY = animatedArea.height / entry.rect.height;
                    predictedPreview = makeRect(animatedArea.x + (stored.x - entry.rect.x) * animatedScaleX,
                                                animatedArea.y + (stored.y - entry.rect.y) * animatedScaleY,
                                                stored.width * animatedScaleX, stored.height * animatedScaleY);
                }
            }

            if (const auto target = previewForArea(animatedArea, predictedPreview); target)
                return target;
        }
    }

    const auto targetIndex = hitTestThumbnailDropTarget(pointer.x, pointer.y, *m_draggedWindowIndex);
    if (!targetIndex || *targetIndex >= m_state.windows.size()) {
        // Empty tiles have no thumbnail hit target. Keep the overview drag
        // owner and offer the destination desktop as a workspace drop target.
        if (workspaceScoped() && !m_state.hoveredStripIndex)
            if (const auto target=tileDesktopDropTarget(window,monitor,pointer)) {
                const auto& area=target->allocation;
                const double scale=std::min(area.w/monitor->m_size.x,area.h/monitor->m_size.y);
                const Rect predicted=makeRect(pointer.x-actual.width*scale/2,pointer.y-actual.height*scale/2,
                    actual.width*scale,actual.height*scale);
                return previewForArea({area.x,area.y,area.w,area.h},predicted);
            }
        return std::nullopt;
    }

    const auto targetGroup = m_state.windows[*targetIndex].slot.rowGroup;
    if (targetGroup >= m_state.managedWorkspaces.size() || m_state.managedWorkspaces[targetGroup] == window->m_workspace)
        return std::nullopt;

    Rect groupRect{};
    bool first = true;
    for (const auto& managed : m_state.windows) {
        if (managed.targetMonitor != monitor || managed.slot.rowGroup != targetGroup)
            continue;

        const Rect rect = currentPreviewRect(managed);
        if (first) {
            groupRect = rect;
            first = false;
            continue;
        }

        const double right = std::max(groupRect.x + groupRect.width, rect.x + rect.width);
        const double bottom = std::max(groupRect.y + groupRect.height, rect.y + rect.height);
        groupRect.x = std::min(groupRect.x, rect.x);
        groupRect.y = std::min(groupRect.y, rect.y);
        groupRect.width = right - groupRect.x;
        groupRect.height = bottom - groupRect.y;
    }

    return previewForArea(groupRect);
}

std::optional<Rect> OverviewController::draggedPreviewRectFor(const PHLWINDOW& window) const {
    if (!window || !m_draggedWindowIndex || *m_draggedWindowIndex >= m_state.windows.size())
        return std::nullopt;

    if (m_groupDragSession && m_groupDragSession->group && window->grouping().group() == m_groupDragSession->group) {
        std::optional<std::size_t> memberIndex;
        for (std::size_t index = 0; index < m_groupDragSession->members.size(); ++index) {
            if (m_groupDragSession->members[index].lock() == window) {
                memberIndex = index;
                break;
            }
        }
        if (!memberIndex)
            return std::nullopt;

        if (m_groupDragSession->settling && *memberIndex < m_groupDragSession->settleFrom.size() && *memberIndex < m_groupDragSession->settleTo.size()) {
            const auto elapsed = std::chrono::steady_clock::now() - m_groupDragSession->settleStart;
            const auto duration = m_groupDragSession->commitDrop ? STRIP_DROP_ANIMATION_DURATION : DRAG_RETURN_ANIMATION_DURATION;
            const double raw = clampUnit(static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()) /
                                         static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(duration).count()));
            return lerpRect(m_groupDragSession->settleFrom[*memberIndex], m_groupDragSession->settleTo[*memberIndex], easeOutCubic(raw));
        }

        const Vector2D pointer = Input::mgr()->getMouseCoordsInternal();
        const auto stack = stackedGroupPreviewRects(m_groupDragSession->sourceRects, m_groupDragSession->frontMember, pointer.x, pointer.y,
                                                    m_groupDragSession->grabRatioX, m_groupDragSession->grabRatioY, draggedPreviewScale());
        if (*memberIndex < stack.size())
            return stack[*memberIndex];
        return std::nullopt;
    }

    const auto& dragged = m_state.windows[*m_draggedWindowIndex];
    if (dragged.window != window)
        return std::nullopt;

    const Rect sourcePreview = currentPreviewRect(dragged);
    if (sourcePreview.width <= 0.0 || sourcePreview.height <= 0.0)
        return std::nullopt;

    const Vector2D pointer = Input::mgr()->getMouseCoordsInternal();
    const double scale = draggedPreviewScale();
    const double offsetX = std::clamp(m_draggedWindowPointerOffset.x / sourcePreview.width, 0.0, 1.0) * sourcePreview.width * scale;
    const double offsetY = std::clamp(m_draggedWindowPointerOffset.y / sourcePreview.height, 0.0, 1.0) * sourcePreview.height * scale;
    const Rect following = makeRect(pointer.x - offsetX, pointer.y - offsetY, sourcePreview.width * scale, sourcePreview.height * scale);

    return following;
}

void OverviewController::latchDraggedPreviewRenderFrame() {
    m_draggedWindowRenderFrameWindow.reset();
    m_draggedWindowRenderFrameRect.reset();
    if (!m_draggedWindowIndex || *m_draggedWindowIndex >= m_state.windows.size())
        return;

    const auto window = m_state.windows[*m_draggedWindowIndex].window;
    if (!window || (m_groupDragSession && m_groupDragSession->group))
        return;

    m_draggedWindowRenderFrameWindow = window;
    m_draggedWindowRenderFrameRect = draggedPreviewRectFor(window);
}

std::optional<Rect> OverviewController::draggedPreviewRenderRectFor(const PHLWINDOW& window) const {
    if (window && m_draggedWindowRenderFrameWindow == window && m_draggedWindowRenderFrameRect)
        return m_draggedWindowRenderFrameRect;

    return draggedPreviewRectFor(window);
}

double OverviewController::draggedPreviewTargetScaleForHover() const {
    if (!m_draggedWindowIndex || *m_draggedWindowIndex >= m_state.windows.size())
        return DRAG_PREVIEW_SCALE;

    const auto& dragged = m_state.windows[*m_draggedWindowIndex];
    const Rect sourcePreview = currentPreviewRect(dragged);
    if (!dragged.targetMonitor || sourcePreview.width <= 1.0)
        return DRAG_PREVIEW_SCALE;

    const Vector2D pointer = Input::mgr()->getMouseCoordsInternal();
    const Rect stripBand = workspaceStripBandRectForMonitor(dragged.targetMonitor, m_state);
    if (!rectContainsPoint(stripBand, pointer.x, pointer.y))
        return DRAG_PREVIEW_SCALE;

    const WorkspaceStripEntry* referenceEntry = nullptr;
    if (m_state.hoveredStripIndex && *m_state.hoveredStripIndex < m_state.stripEntries.size()) {
        const auto& hovered = m_state.stripEntries[*m_state.hoveredStripIndex];
        if (hovered.monitor == dragged.targetMonitor)
            referenceEntry = &hovered;
    }
    if (!referenceEntry) {
        const auto it = std::find_if(m_state.stripEntries.begin(), m_state.stripEntries.end(),
                                     [&](const WorkspaceStripEntry& entry) { return entry.monitor == dragged.targetMonitor && entry.rect.width > 1.0; });
        if (it != m_state.stripEntries.end())
            referenceEntry = &*it;
    }
    if (!referenceEntry)
        return DRAG_PREVIEW_SCALE;

    const Rect thumbnail = animatedWorkspaceStripRect(referenceEntry->rect, dragged.targetMonitor);
    if (thumbnail.width <= 1.0)
        return DRAG_PREVIEW_SCALE;

    return std::clamp(thumbnail.width * DRAG_PREVIEW_STRIP_WIDTH_RATIO / sourcePreview.width, 0.05, 1.0);
}

double OverviewController::draggedPreviewScale() const {
    if (!m_draggedWindowIndex || m_draggedWindowStart == std::chrono::steady_clock::time_point{})
        return m_draggedWindowTargetScale;

    const auto elapsed = std::chrono::steady_clock::now() - m_draggedWindowStart;
    const double t = clampUnit(static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()) /
                               static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(DRAG_PREVIEW_SHRINK_DURATION).count()));
    const double eased = t * t * (3.0 - 2.0 * t);
    return m_draggedWindowScaleFrom + (m_draggedWindowTargetScale - m_draggedWindowScaleFrom) * eased;
}

double OverviewController::dropAnimationProgress() const {
    if (!m_dropAnimation || m_dropAnimation->start == std::chrono::steady_clock::time_point{})
        return 1.0;

    const auto elapsed = std::chrono::steady_clock::now() - m_dropAnimation->start;
    const auto duration = m_dropAnimation->returning ? DRAG_RETURN_ANIMATION_DURATION : STRIP_DROP_ANIMATION_DURATION;
    return clampUnit(static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()) /
                     static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(duration).count()));
}

bool OverviewController::dropAnimationMatchesEntry(const WorkspaceStripEntry& entry) const {
    return m_dropAnimation && !m_dropAnimation->returning && entry.monitor && m_dropAnimation->monitor == entry.monitor &&
        entry.workspaceId == m_dropAnimation->workspaceId;
}

void OverviewController::updateDropAnimation() {
    if (!m_dropAnimation)
        return;

    if (!m_dropAnimation->window || (!m_dropAnimation->returning && !m_dropAnimation->texture) || dropAnimationProgress() >= 1.0)
        m_dropAnimation.reset();
}

void OverviewController::updateGroupDragSettlement() {
    if (sessionLocked())
        return;

    if (!m_groupDragSession || !m_groupDragSession->settling || m_groupDragSession->completionScheduled)
        return;

    const auto duration = m_groupDragSession->commitDrop ? STRIP_DROP_ANIMATION_DURATION : DRAG_RETURN_ANIMATION_DURATION;
    if (std::chrono::steady_clock::now() - m_groupDragSession->settleStart < duration)
        return;

    if (!EventLoop::mgr())
        return;

    m_groupDragSession->completionScheduled = true;
    const bool commitDrop = m_groupDragSession->commitDrop;
    const auto targetWorkspace = m_groupDragSession->targetWorkspace;
    const auto targetTile=m_groupDragSession->targetTile;
    const auto frontWindow = m_groupDragSession->frontMember < m_groupDragSession->members.size() ?
        m_groupDragSession->members[m_groupDragSession->frontMember].lock() : PHLWINDOW{};
    const auto generation = inputGeneration;
    m_idleTasks.post([this, generation, commitDrop, targetWorkspace, targetTile, frontWindow] {
        if (g_controller != this || sessionLocked() || generation != inputGeneration || !m_groupDragSession)
            return;

        const auto sourceWorkspace = frontWindow ? frontWindow->m_workspace : PHLWORKSPACE{};
        clearStripWindowDragState();
        if (commitDrop && frontWindow && targetWorkspace && sourceWorkspace != targetWorkspace) {
            moveWindowToWorkspaceForThumbnailDrop(frontWindow, targetWorkspace,targetTile);
            refreshWorkspaceLayoutSnapshot(sourceWorkspace, true);
            refreshWorkspaceLayoutSnapshot(targetWorkspace, true);
        }
        if (frontWindow && isVisible())
            rebuildVisibleState(frontWindow, true);
        else
            damageOwnedMonitors();
    });
}

PHLWORKSPACE OverviewController::thumbnailWorkspaceAtPoint(double x, double y) const {
    if (m_state.engine != LayoutEngine::Thumbnail)
        return {};

    std::unordered_map<std::size_t, Rect> groupRects;
    for (const auto& managed : m_state.windows) {
        const auto group = managed.slot.rowGroup;
        if (group >= m_state.managedWorkspaces.size())
            continue;

        const Rect r = currentPreviewRect(managed);
        auto       it = groupRects.find(group);
        if (it == groupRects.end()) {
            groupRects[group] = r;
        } else {
            Rect& g = it->second;
            const double oldRight = g.x + g.width;
            const double oldBottom = g.y + g.height;
            g.x = std::min(g.x, r.x);
            g.y = std::min(g.y, r.y);
            g.width = std::max(oldRight, r.x + r.width) - g.x;
            g.height = std::max(oldBottom, r.y + r.height) - g.y;
        }
    }

    std::optional<std::size_t> bestGroup;
    double                     bestDistance = std::numeric_limits<double>::infinity();
    for (const auto& [group, rect] : groupRects) {
        if (!rectContainsPoint(rect, x, y))
            continue;

        const double distance = rectCenterDistanceSquared(rect, x, y);
        if (!bestGroup || distance < bestDistance) {
            bestGroup = group;
            bestDistance = distance;
        }
    }

    if (!bestGroup || *bestGroup >= m_state.managedWorkspaces.size())
        return {};

    return m_state.managedWorkspaces[*bestGroup];
}

bool OverviewController::placeNewWindowInHoveredThumbnailWorkspace(const PHLWINDOW& window) {
    if (!window || m_applyingThumbnailNewWindowPlacement || m_state.engine != LayoutEngine::Thumbnail || m_workspaceTransition.active || static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED) ||
        !window->m_workspace)
        return false;

    if (m_state.phase != Phase::Opening && m_state.phase != Phase::Active)
        return false;

    const Vector2D pointer = Input::mgr()->getMouseCoordsInternal();
    const auto     targetWorkspace = thumbnailWorkspaceAtPoint(pointer.x, pointer.y);
    if (!targetWorkspace || targetWorkspace == window->m_workspace || (targetWorkspace->type() == Workspace::eWorkspaceType::SPECIAL))
        return false;

    const auto sourceWorkspace = window->m_workspace;
    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] place new thumbnail window target=" << debugWindowLabel(window)
            << " pointer=" << vectorToString(pointer)
            << " sourceWorkspace=" << debugWorkspaceLabel(sourceWorkspace)
            << " targetWorkspace=" << debugWorkspaceLabel(targetWorkspace);
        debugLog(out.str());
    }

    ScopedFlag placing(m_applyingThumbnailNewWindowPlacement);
    moveWindowToWorkspaceForThumbnailDrop(window, targetWorkspace);
    refreshWorkspaceLayoutSnapshot(sourceWorkspace, true);
    refreshWorkspaceLayoutSnapshot(targetWorkspace, true);
    if (Animation::mgr())
        Animation::mgr()->frameTick();

    return window->m_workspace == targetWorkspace;
}

std::optional<std::size_t> OverviewController::hitTestStripTarget(double x, double y) const {
    return hitTestWorkspaceStrip(stripRects(), x, y);
}

std::optional<Rect> OverviewController::workspaceTransitionRectForWindow(const PHLWINDOW& window) const {
    if (!m_workspaceTransition.active)
        return std::nullopt;

    const auto* sourceManaged = managedWindowFor(m_workspaceTransition.sourceState, window, true);
    const auto* targetManaged = managedWindowFor(m_workspaceTransition.targetState, window, true);
    if (!sourceManaged && !targetManaged)
        return std::nullopt;
    if (m_workspaceTransition.tileId) {
        const auto* managed=sourceManaged?sourceManaged:targetManaged;
        auto* tiles=TilesController::get();
        if (managed->targetMonitor!=m_workspaceTransition.monitor || !tiles ||
            tiles->preferredTile(window->m_workspace,managed->targetMonitor)!=m_workspaceTransition.tileId)
            return managed->targetGlobal;
    }

    const double clampedDelta = std::clamp(m_workspaceTransition.delta, -m_workspaceTransition.distance, m_workspaceTransition.distance);
    const double sourceOffset = -clampedDelta;
    const int    targetDirection = clampedDelta < -0.0001 ? -1 : clampedDelta > 0.0001 ? 1 : (m_workspaceTransition.step < 0 ? -1 : 1);
    const double targetOffset = sourceOffset + static_cast<double>(targetDirection) * m_workspaceTransition.distance;
    const double t = m_workspaceTransition.distance > 0.0 ? clampUnit(std::abs(clampedDelta) / m_workspaceTransition.distance) : 1.0;

    if ((sourceManaged && sourceManaged->isPinned) || (targetManaged && targetManaged->isPinned)) {
        if (sourceManaged && targetManaged)
            return lerpRect(sourceManaged->targetGlobal, targetManaged->targetGlobal, t);

        return sourceManaged ? sourceManaged->targetGlobal : targetManaged->targetGlobal;
    }

    double sourceDx = 0.0;
    double sourceDy = 0.0;
    double targetDx = 0.0;
    double targetDy = 0.0;
    if (m_workspaceTransition.axis == WorkspaceTransitionAxis::Vertical) {
        sourceDy = sourceOffset;
        targetDy = targetOffset;
    } else {
        sourceDx = sourceOffset;
        targetDx = targetOffset;
    }

    if (sourceManaged && targetManaged) {
        const Rect sourceRect = translateRect(sourceManaged->targetGlobal, sourceDx, sourceDy);
        const Rect targetRect = translateRect(targetManaged->targetGlobal, targetDx, targetDy);
        return lerpRect(sourceRect, targetRect, t);
    }

    if (sourceManaged)
        return translateRect(sourceManaged->targetGlobal, sourceDx, sourceDy);

    return translateRect(targetManaged->targetGlobal, targetDx, targetDy);
}

Rect OverviewController::currentPreviewRect(const ManagedWindow& window) const {
    if (m_workspaceTransition.active) {
        if (const auto rect = workspaceTransitionRectForWindow(window.window); rect)
            return *rect;
    }

    const bool opening = m_gestureSession.active ? m_gestureSession.opening : m_state.phase == Phase::Opening;
    if (window.stageTransitionStart && opening == window.stageTransitionOpening && m_state.phase != Phase::Active) {
        const double t = m_state.phase == Phase::ClosingSettle ? 0 :
            stage::overviewTransitionProgress(window.stageTransitionStartProgress, visualProgress(), opening);
        return lerpRect(window.stageTransitionStart->window, opening ? window.targetGlobal : window.exitGlobal, t);
    }

    if (m_gestureSession.active) {
        if (m_gestureSession.opening)
            return lerpRect(window.stageOpeningGlobal.value_or(window.naturalGlobal), window.targetGlobal, visualProgress());
        return lerpRect(window.exitGlobal, window.targetGlobal, visualProgress());
    }

    switch (m_state.phase) {
        case Phase::Opening:
            return lerpRect(window.stageOpeningGlobal.value_or(window.naturalGlobal), window.targetGlobal, visualProgress());
        case Phase::Active:
            if (m_state.relayoutActive)
                return lerpRect(window.relayoutFromGlobal, window.targetGlobal, relayoutVisualProgress());
            return window.targetGlobal;
        case Phase::ClosingSettle:
            return lerpRect(window.exitGlobal, window.targetGlobal, visualProgress());
        case Phase::Closing:
            return lerpRect(window.exitGlobal, window.targetGlobal, visualProgress());
        case Phase::Inactive:
            return window.naturalGlobal;
    }

    return window.targetGlobal;
}

Rect OverviewController::thumbnailGroupRect(const PHLMONITOR& renderMonitor, std::size_t rowGroup) const {
    Rect g{};
    bool first = true;
    for (const auto& w : m_state.windows) {
        if (w.targetMonitor != renderMonitor || w.slot.rowGroup != rowGroup)
            continue;
        const Rect r = currentPreviewRect(w);
        if (first) {
            g = r;
            first = false;
        } else {
            const double oldRight = g.x + g.width;
            const double oldBottom = g.y + g.height;
            g.x = std::min(g.x, r.x);
            g.y = std::min(g.y, r.y);
            g.width = std::max(oldRight, r.x + r.width) - g.x;
            g.height = std::max(oldBottom, r.y + r.height) - g.y;
        }
    }
    return g;
}

Rect OverviewController::closeButtonRectFor(const ManagedWindow& window) const {
    const double size = closeButtonSize();
    Rect tile;

    if (m_state.engine == LayoutEngine::Thumbnail) {
        const auto renderMonitor = renderContext().m_data.pMonitor.lock();
        if (!renderMonitor)
            return {};
        tile = thumbnailGroupRect(renderMonitor, window.slot.rowGroup);
    } else {
        tile = currentPreviewRect(window);
    }

    if (tile.width < size * 4.0 || tile.height < size * 4.0)
        return {};

    const double offset = size * 0.5 + closeButtonInset();
    return makeRect(tile.x - offset, tile.y - offset, size, size);
}

std::optional<std::size_t> OverviewController::hitTestCloseButton(double x, double y) const {
    if (!closeButtonsEnabled() || !isVisible() || m_state.phase != Phase::Active)
        return std::nullopt;

    std::unordered_set<std::size_t> checkedGroups;
    for (std::size_t index = 0; index < m_state.windows.size(); ++index) {
        if (m_state.engine == LayoutEngine::Thumbnail) {
            const std::size_t group = m_state.windows[index].slot.rowGroup;
            if (checkedGroups.count(group))
                continue;
            checkedGroups.insert(group);
        }
        if (!pointInWindowTile(m_state.windows[index],x,y)) continue;
        const Rect rect = closeButtonRectFor(m_state.windows[index]);
        if (rect.width <= 0.0 || rect.height <= 0.0)
            continue;
        if (rectContainsPoint(rect, x, y))
            return index;
    }
    return std::nullopt;
}

void OverviewController::requestCloseHoveredWindow() {
    if (!m_state.hoveredCloseIndex || *m_state.hoveredCloseIndex >= m_state.windows.size())
        return;

    if (m_state.engine == LayoutEngine::Thumbnail) {
        const std::size_t targetGroup = m_state.windows[*m_state.hoveredCloseIndex].slot.rowGroup;
        for (const auto& managed : m_state.windows) {
            if (managed.slot.rowGroup != targetGroup)
                continue;
            if (managed.window && Core::compositor())
                managed.window->sendClose();
        }
    } else {
        auto window = m_state.windows[*m_state.hoveredCloseIndex].window;
        if (!window || !Core::compositor())
            return;
        window->sendClose();
    }
}

stage::OverviewPhase OverviewController::stageOverviewPhase(const PHLMONITOR& monitor) const {
    if (!isVisible() || !ownsMonitor(monitor))
        return stage::OverviewPhase::Inactive;
    return m_deactivatePending ? stage::OverviewPhase::Releasing : stage::OverviewPhase::Active;
}

std::optional<double> OverviewController::stageSidebarProgress(const PHLMONITOR& monitor) const {
    if (rawWindowRenderActive() || captureInputSuppressed() || m_stripPreviewContext.active ||
        !stage::overviewSidebarSlides(m_state.collectionPolicy.onlyActiveWorkspace, stageOverviewPhase(monitor)))
        return std::nullopt;
    return visualProgress();
}

std::optional<stage::EdgeFrame> OverviewController::stageTransitionFrame(const PHLWINDOW& window, const PHLMONITOR& monitor) const {
    if (nativeWindowRenderActive() || m_stripPreviewContext.active || !window || !monitor || !isVisible() || !ownsMonitor(monitor) ||
        !shouldApplyOverviewTransform(window) || m_workspaceTransition.active)
        return std::nullopt;
    const auto* managed = managedWindowFor(window);
    if (!managed || managed->targetMonitor != monitor || draggedPreviewRenderRectFor(window) ||
        (m_dropAnimation && m_dropAnimation->window == window))
        return std::nullopt;
    const bool opening = m_gestureSession.active ? m_gestureSession.opening : m_state.phase == Phase::Opening;
    const auto& endpoint = opening ? managed->stageOpeningEndpoint : managed->stageClosingEndpoint;
    const double progress = visualProgress();
    if (progress >= 1.0)
        return std::nullopt;
    const Rect output{monitor->m_position.x, monitor->m_position.y, monitor->m_size.x, monitor->m_size.y};
    const auto transform = windowTransformFor(window, monitor);
    const Rect current = transform ? transform->targetGlobal : currentPreviewRect(*managed);
    const auto constrain = [&](stage::EdgeFrame frame) {
        auto* tiles=TilesController::get();
        if (!frame.viewport.revealDecorations || !workspaceScoped() || !tiles || !tiles->enabled(monitor)) return frame;
        const auto id=tiles->preferredTile(window->m_workspace,monitor);
        for (const auto& view:tiles->views(monitor)) if (view.id==id) {
            const auto desktop=StageController::tilePresentation(monitor,view.allocation).value_or(view.allocation);
            const Rect owner=lerpRect({desktop.x,desktop.y,desktop.w,desktop.h},
                                     {view.allocation.x,view.allocation.y,view.allocation.w,view.allocation.h},progress);
            auto& v=frame.viewport.box;
            const double right=std::min(v.x+v.width,owner.x+owner.width);
            v.x=std::max(v.x,owner.x); v.width=std::max(0.0,right-v.x);
            const auto clipped=toBox(frame.clip).intersection(toBox(owner));
            frame.clip={clipped.x,clipped.y,clipped.w,clipped.h};
            break;
        }
        return frame;
    };
    if (managed->stageTransitionStart && opening == managed->stageTransitionOpening) {
        const double t = m_state.phase == Phase::ClosingSettle ? 0 :
            stage::overviewTransitionProgress(managed->stageTransitionStartProgress, progress, opening);
        const auto from = stage::overviewRevealFrame(*managed->stageTransitionStart, current, output, 0);
        const auto to = !opening && endpoint ? stage::overviewRevealFrame(*endpoint, current, output, 0) :
            stage::EdgeFrame{stage::edgeViewport(output, 0, 0), output};
        return constrain(stage::interpolateEdgeFrame(from, to, t));
    }
    return endpoint ? std::optional{constrain(stage::overviewRevealFrame(*endpoint, current, output, progress))} : std::nullopt;
}

double OverviewController::visualProgress() const {
    if (m_gestureSession.active)
        return clampUnit(m_gestureSession.openness);

    switch (m_state.phase) {
        case Phase::Opening:
            return std::clamp(m_state.animationFromVisual + (m_state.animationToVisual - m_state.animationFromVisual) * easeOutCubic(m_state.animationProgress), 0.0, 1.0);
        case Phase::ClosingSettle:
            return clampUnit(m_state.animationFromVisual);
        case Phase::Closing:
            return std::clamp(m_state.animationFromVisual + (m_state.animationToVisual - m_state.animationFromVisual) * easeInCubic(m_state.animationProgress), 0.0, 1.0);
        case Phase::Active:
            return 1.0;
        case Phase::Inactive:
            return 0.0;
    }

    return 0.0;
}

double OverviewController::workspaceStripEnterProgress() const {
    return visualProgress();
}

Vector2D OverviewController::workspaceStripEnterOffset(const PHLMONITOR& monitor) const {
    if (!monitor || !workspaceStripEnabled(m_state))
        return {};

    const double progress = workspaceStripEnterProgress();
    if (progress >= 1.0)
        return {};

    const Rect band = workspaceStripBandRectForMonitor(monitor, m_state);
    const double hiddenFraction = 1.0 - progress;

    if (auto* tiles=TilesController::get();tiles && tiles->enabled(monitor))
        return Vector2D{-band.width*hiddenFraction,0.0};
    switch (parseWorkspaceStripAnchor(workspaceStripAnchor())) {
        case WorkspaceStripAnchor::Left:
            return Vector2D{-band.width * hiddenFraction, 0.0};
        case WorkspaceStripAnchor::Right:
            return Vector2D{band.width * hiddenFraction, 0.0};
        case WorkspaceStripAnchor::Top:
        default:
            return Vector2D{0.0, -band.height * hiddenFraction};
    }
}

Rect OverviewController::animatedWorkspaceStripRect(const Rect& rect, const PHLMONITOR& monitor) const {
    const auto offset = workspaceStripEnterOffset(monitor);
    if (offset.x == 0.0 && offset.y == 0.0)
        return rect;

    return translateRect(rect, offset.x, offset.y);
}

double OverviewController::relayoutVisualProgress() const {
    if (!m_state.relayoutActive)
        return 1.0;

    if (m_relayoutProgressAnimation)
        return clampUnit(m_relayoutProgressAnimation->value());

    const std::string curveName = trimCopy(getConfigString(m_handle, "plugin:hymission:hover_relayout_curve", "ease_out_cubic"));
    if (Animation::mgr() && !curveName.empty() && Animation::mgr()->bezierExists(curveName)) {
        if (const auto curve = Animation::mgr()->getBezier(curveName); curve)
            return clampUnit(curve->getYForPoint(static_cast<float>(std::clamp(m_state.relayoutProgress, 0.0, 1.0))));
    }

    return applyHoverRelayoutCurve(hoverRelayoutCurve(), m_state.relayoutProgress);
}

void OverviewController::clearRelayoutProgressAnimation() {
    m_relayoutProgressAnimation.reset();
}

void OverviewController::setRelayoutInactive() {
    clearRelayoutProgressAnimation();
    m_state.relayoutActive = false;
    m_state.relayoutProgress = 1.0;
    m_state.relayoutStart = {};
}

void OverviewController::completeRelayoutAnimation(const char* debugMessage) {
    setRelayoutInactive();
    latchHoverSelectionAnchor(Input::mgr()->getMouseCoordsInternal());
    if (debugMessage && debugLogsEnabled())
        debugLog(debugMessage);
}

void OverviewController::beginRelayoutAnimation() {
    clearRelayoutProgressAnimation();
    m_state.relayoutActive = true;
    m_state.relayoutProgress = 0.0;
    m_state.relayoutStart = {};
    damageOwnedMonitors();
}

bool OverviewController::startNativeRelayoutAnimation() {
    const std::string leaf = hoverRelayoutAnimationConfig();
    if (leaf.empty())
        return false;

    if (!Animation::mgr() || !Config::animationTree() || !Config::animationTree()->nodeExists(leaf)) {
        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] hover relayout animation leaf unavailable leaf=" << leaf << " fallback=compat";
            debugLog(out.str());
        }
        return false;
    }

    const auto config = Config::animationTree()->getAnimationPropertyConfig(leaf);
    if (!config) {
        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] hover relayout animation config unavailable leaf=" << leaf << " fallback=compat";
            debugLog(out.str());
        }
        return false;
    }

    Animation::mgr()->createAnimation(0.F, m_relayoutProgressAnimation, config, AVARDAMAGE_NONE);
    if (!m_relayoutProgressAnimation)
        return false;

    *m_relayoutProgressAnimation = 1.F;
    m_state.relayoutProgress = clampUnit(m_relayoutProgressAnimation->value());

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] relayout native anim start leaf=" << leaf;
        debugLog(out.str());
    }

    return true;
}

bool OverviewController::updateNativeRelayoutAnimation() {
    if (!m_relayoutProgressAnimation)
        return false;

    m_state.relayoutProgress = clampUnit(m_relayoutProgressAnimation->value());
    if (!m_relayoutProgressAnimation->isBeingAnimated() && m_state.relayoutProgress >= 0.999) {
        completeRelayoutAnimation("[hymission] relayout native anim complete");
    } else if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] relayout native anim t=" << m_state.relayoutProgress;
        debugLog(out.str());
    }

    return true;
}

PHLWINDOW OverviewController::resolveGestureCloseFocus() const {
    return resolveGestureExitFocus(m_state.focusBeforeOpen, preferredOverviewExitFocus(), gestureCloseRestoresFocus(),
                                   m_state.focusBeforeOpen && m_state.focusBeforeOpen->mapped());
}

PHLWINDOW OverviewController::resolveExitFocus(CloseMode mode) const {
    if (mode == CloseMode::Abort)
        return {};

    return resolveConfirmedExitFocus(selectedWindow(), preferredOverviewExitFocus(), m_state.focusBeforeOpen, mode == CloseMode::ActivateSelection);
}

bool OverviewController::exitFocusChangedWorkspace(const PHLWINDOW& window) const {
    if (!window || !window->m_workspace || (window->m_workspace->type() == Workspace::eWorkspaceType::SPECIAL))
        return false;

    if (!m_state.focusBeforeOpen || !m_state.focusBeforeOpen->m_workspace || (m_state.focusBeforeOpen->m_workspace->type() == Workspace::eWorkspaceType::SPECIAL))
        return false;

    return window->m_workspace != m_state.focusBeforeOpen->m_workspace;
}

bool OverviewController::shouldPreferGoalExitGeometry(const PHLWINDOW& window) const {
    return window && window->m_workspace && (isScrollingWorkspace(window->m_workspace) || exitFocusChangedWorkspace(window));
}

std::optional<Vector2D> OverviewController::visiblePointForWindowOnMonitor(const PHLWINDOW& window, const PHLMONITOR& monitor, bool preferGoal) const {
    if (!window || !monitor || !window->mapped())
        return std::nullopt;

    if (preferGoal) {
        const auto goalPoint = visiblePointForRectOnMonitor(goalGlobalRectForWindow(window), monitor);
        if (goalPoint)
            return goalPoint;
    }

    return visiblePointForRectOnMonitor(liveGlobalRectForWindow(window), monitor);
}

bool OverviewController::shouldClearWorkspaceFullscreenForExitTarget(const PHLWINDOW& window) const {
    if (!window || !window->mapped())
        return false;

    const auto* backup = fullscreenBackupForWorkspace(window->m_workspace);
    if (!backup || !backup->workspace || !backup->hadFullscreenWindow)
        return false;

    if (window->m_workspace != backup->workspace || Fullscreen::controller()->getFullscreenModes(window).internal != FSMODE_NONE)
        return false;

    PHLWINDOW fullscreenWindow;
    for (const auto& candidate : Desktop::viewState()->windows()) {
        if (!candidate || !candidate->mapped() || candidate->m_workspace != backup->workspace)
            continue;

        if (Fullscreen::controller()->getFullscreenModes(candidate).internal != FSMODE_NONE) {
            fullscreenWindow = candidate;
            break;
        }
    }

    return fullscreenWindow && fullscreenWindow != window;
}

bool OverviewController::clearWorkspaceFullscreenForExitTarget(const PHLWINDOW& window) {
    if (!shouldClearWorkspaceFullscreenForExitTarget(window))
        return false;

    auto backupIt = std::find_if(m_state.fullscreenBackups.begin(), m_state.fullscreenBackups.end(),
                                 [&](const FullscreenWorkspaceBackup& backup) { return backup.workspace == window->m_workspace; });
    if (backupIt == m_state.fullscreenBackups.end() || !backupIt->workspace)
        return false;

    PHLWINDOW fullscreenWindow;
    for (const auto& candidate : Desktop::viewState()->windows()) {
        if (!candidate || !candidate->mapped() || candidate->m_workspace != backupIt->workspace)
            continue;

        if (Fullscreen::controller()->getFullscreenModes(candidate).internal != FSMODE_NONE) {
            fullscreenWindow = candidate;
            break;
        }
    }

    if (!fullscreenWindow || fullscreenWindow == window)
        return false;

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] clear workspace fullscreen source=" << debugWindowLabel(fullscreenWindow) << " target=" << debugWindowLabel(window);
        debugLog(out.str());
    }

    Fullscreen::controller()->setFullscreenMode(fullscreenWindow, FSMODE_NONE);

    if (const auto workspaceMonitor = backupIt->workspace->m_monitor.lock())
        workspaceMonitor->m_solitaryClient.reset();

    backupIt->hadFullscreenWindow = false;
    backupIt->fullscreenMode = FSMODE_NONE;

    return true;
}

bool OverviewController::activateWindowWorkspaceForFocus(const PHLWINDOW& window) const {
    if (!window || !window->mapped() || static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED) || !window->m_workspace)
        return false;

    const auto workspace = window->m_workspace;
    auto       monitor = workspace->m_monitor.lock();
    if (!monitor)
        monitor = window->m_monitor.lock();
    if (!monitor)
        return false;

    if ((workspace->type() == Workspace::eWorkspaceType::SPECIAL)) {
        if (monitor->m_activeSpecialWorkspace == workspace)
            return false;

        workspace->rememberFocusedWindow(window);
        monitor->changeWorkspace(workspace, static_cast<Monitor::eWorkspaceChangeProps>(Monitor::WORKSPACE_CHANGE_INTERNAL | Monitor::WORKSPACE_CHANGE_NO_MOUSE_MOVE | Monitor::WORKSPACE_CHANGE_NO_FOCUS));
        return true;
    }

    if (monitor->m_activeWorkspace == workspace)
        return false;

    workspace->rememberFocusedWindow(window);
    monitor->changeWorkspace(workspace, static_cast<Monitor::eWorkspaceChangeProps>(Monitor::WORKSPACE_CHANGE_INTERNAL | Monitor::WORKSPACE_CHANGE_NO_MOUSE_MOVE | Monitor::WORKSPACE_CHANGE_NO_FOCUS));
    return true;
}

void OverviewController::commitOverviewExitFocus(const PHLWINDOW& window) {
    if (sessionLocked())
        return;

    if (!window || !window->mapped())
        return;

    const bool alreadyFocused = Desktop::focusState()->window() == window;
    const bool activatedWorkspace = activateWindowWorkspaceForFocus(window);

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] commit exit focus target=" << debugWindowLabel(window);
        const auto activeBefore = Desktop::focusState()->window();
        if (activeBefore)
            out << " activeBefore=" << debugWindowLabel(activeBefore);
        else
            out << " activeBefore=<null>";
        out << " alreadyFocused=" << (alreadyFocused ? 1 : 0);
        out << " activatedWorkspace=" << (activatedWorkspace ? 1 : 0);
        debugLog(out.str());
    }

    if (!alreadyFocused || activatedWorkspace)
        focusWindowCompat(window, false, Desktop::FOCUS_REASON_DESKTOP_STATE_CHANGE);

    // fullWindowFocus can refuse focus (for example while an exclusive layer
    // still owns the keyboard). Do not record success or move another column
    // under the old focus. Deactivation retries after overview teardown.
    if (Desktop::focusState()->window() != window) {
        if (debugLogsEnabled())
            debugLog("[hymission] commit exit focus not accepted target=" + debugWindowLabel(window));
        return;
    }

    if (window->isFloating())
        Desktop::windowState()->raise(window);

    recordWindowActivation(window, true);
    (void)syncScrollingWorkspaceSpotOnWindow(window);
    if (activatedWorkspace)
        emitWorkspaceActiveEvents(window->m_workspace);

    if (m_animationsEnabledOverridden && Animation::mgr()) {
        // Live focus can switch the real workspace before close starts. Even when the
        // target is already active, force one animation tick so Hyprland flushes the
        // workspace scene that overview was previously masking.
        Animation::mgr()->frameTick();
        if (debugLogsEnabled())
            debugLog("[hymission] commit exit focus forced animation frameTick");
    }

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] commit exit focus result=";
        const auto activeAfter = Desktop::focusState()->window();
        if (activeAfter)
            out << debugWindowLabel(activeAfter);
        else
            out << "<null>";
        debugLog(out.str());
    }
}

bool OverviewController::syncScrollingWorkspaceSpotOnWindow(const PHLWINDOW& window) const {
    if (!window || !window->mapped() || !window->m_workspace || !isScrollingWorkspace(window->m_workspace))
        return false;

    const auto target = window->layoutTarget();
    if (!target || target->floating())
        return false;

    auto* scrolling = scrollingAlgorithmForWorkspace(window->m_workspace);
    if (!scrolling || !scrolling->m_scrollingData || !scrolling->m_scrollingData->controller)
        return false;

    const auto targetData = scrolling->dataFor(target);
    if (!targetData)
        return false;

    const auto column = targetData->column.lock();
    if (!column)
        return false;

    const auto controller = scrolling->m_scrollingData->controller.get();
    const auto columnIndex = scrolling->m_scrollingData->idx(column);
    const auto offsetBefore = controller->getOffset();

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] sync scrolling workspace spot target=" << debugWindowLabel(window)
            << " workspace=" << debugWorkspaceLabel(window->m_workspace)
            << " live=" << rectToString(liveGlobalRectForWindow(window))
            << " goal=" << rectToString(goalGlobalRectForWindow(window))
            << " col=" << columnIndex
            << " offsetBefore=" << offsetBefore;
        debugLog(out.str());
        logScrollingWorkspaceSpotState("before centerOrFitCol", window->m_workspace, window);
    }

    column->lastFocusedTarget = targetData;
    scrolling->m_scrollingData->centerOrFitCol(column);
    scrolling->m_scrollingData->recalculate(true);

    if (const auto monitor = window->m_workspace->m_monitor.lock())
        Layout::mgr()->recalculateMonitor(monitor);

    if (Animation::mgr())
        Animation::mgr()->frameTick();

    const auto offsetAfter = controller->getOffset();

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] sync scrolling workspace spot result=" << debugWindowLabel(window)
            << " workspace=" << debugWorkspaceLabel(window->m_workspace)
            << " live=" << rectToString(liveGlobalRectForWindow(window))
            << " goal=" << rectToString(goalGlobalRectForWindow(window))
            << " col=" << columnIndex
            << " offsetAfter=" << offsetAfter;
        debugLog(out.str());
        logScrollingWorkspaceSpotState("after centerOrFitCol", window->m_workspace, window);
    }

    return true;
}

void OverviewController::refreshExitLayoutForFocus(const PHLWINDOW& window) const {
    if (!window || !window->mapped())
        return;

    std::vector<PHLMONITOR> monitors;
    const auto addMonitor = [&](const PHLMONITOR& monitor) {
        if (!monitor)
            return;
        if (std::ranges::find(monitors, monitor) == monitors.end())
            monitors.push_back(monitor);
    };

    for (const auto& monitor : m_state.participatingMonitors)
        addMonitor(monitor);
    addMonitor(window->m_monitor.lock());
    addMonitor(previewMonitorForWindow(window));

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] refresh exit layout target=" << debugWindowLabel(window);
        if (monitors.empty()) {
            out << " monitors=<none>";
        } else {
            out << " monitors=";
            for (std::size_t i = 0; i < monitors.size(); ++i) {
                out << (i == 0 ? "" : ",") << monitors[i]->m_name;
            }
        }
        debugLog(out.str());
    }

    (void)syncScrollingWorkspaceSpotOnWindow(window);

    for (const auto& monitor : monitors)
        Layout::mgr()->recalculateMonitor(monitor);
}

void OverviewController::syncRealFocusDuringOverview(const PHLWINDOW& window, bool syncScrollingSpot) {
    if (!shouldSyncRealFocusDuringOverview() || !window || !window->mapped() || !hasManagedWindow(window))
        return;

    if (Desktop::focusState()->window() == window) {
        if (syncScrollingSpot)
            (void)syncScrollingWorkspaceSpotOnWindow(window);
        return;
    }

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] sync real focus during overview target=" << debugWindowLabel(window);
        const auto activeBefore = Desktop::focusState()->window();
        if (activeBefore)
            out << " activeBefore=" << debugWindowLabel(activeBefore);
        else
            out << " activeBefore=<null>";
        if (window->m_workspace)
            out << " targetWorkspace=" << debugWorkspaceLabel(window->m_workspace);
        if (activeBefore && activeBefore->m_workspace)
            out << " activeWorkspaceBefore=" << debugWorkspaceLabel(activeBefore->m_workspace);
        debugLog(out.str());
        if (window->m_workspace && isScrollingWorkspace(window->m_workspace))
            logScrollingWorkspaceSpotState("before live focus", window->m_workspace, window);
    }

    const bool temporarilyDisabledAnimations = !m_animationsEnabledOverridden;
    if (temporarilyDisabledAnimations)
        setAnimationsEnabledOverride(true);

    m_pendingLiveFocusWorkspaceChangeTarget = window;
    focusWindowCompat(window, false, Desktop::FOCUS_REASON_DESKTOP_STATE_CHANGE);
    if (debugLogsEnabled() && window->m_workspace && isScrollingWorkspace(window->m_workspace))
        logScrollingWorkspaceSpotState("after focus before explicit spot sync", window->m_workspace, window);
    if (syncScrollingSpot)
        (void)syncScrollingWorkspaceSpotOnWindow(window);
    if (Animation::mgr())
        Animation::mgr()->frameTick();
    if (m_pendingLiveFocusWorkspaceChangeTarget.lock() == window)
        m_pendingLiveFocusWorkspaceChangeTarget.reset();

    if (temporarilyDisabledAnimations)
        setAnimationsEnabledOverride(false);

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] sync real focus result=";
        const auto activeAfter = Desktop::focusState()->window();
        if (activeAfter)
            out << debugWindowLabel(activeAfter);
        else
            out << "<null>";
        if (activeAfter && activeAfter->m_workspace)
            out << " workspace=" << debugWorkspaceLabel(activeAfter->m_workspace);
        if (const auto monitor = Desktop::focusState()->monitor(); monitor)
            out << " activeWorkspaceOnFocusMonitor=" << debugWorkspaceLabel(monitor->m_activeWorkspace);
        debugLog(out.str());
    }
}

void OverviewController::syncFocusDuringOverviewFromSelection(bool syncScrollingSpot, const char* source) {
    const auto selected = selectedWindow();
    if (!selected)
        return;

    const auto previousSelected = m_state.focusDuringOverview;
    if (m_state.focusDuringOverview != selected && debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] overview target " << debugWindowLabel(selected) << " source=" << (source ? source : "?");
        if (m_state.selectedIndex && *m_state.selectedIndex < m_state.windows.size())
            out << " selected=" << *m_state.selectedIndex << ":" << debugWindowLabel(m_state.windows[*m_state.selectedIndex].window);
        else
            out << " selected=<null>";
        if (m_state.hoveredIndex && *m_state.hoveredIndex < m_state.windows.size())
            out << " hovered=" << *m_state.hoveredIndex << ":" << debugWindowLabel(m_state.windows[*m_state.hoveredIndex].window);
        else
            out << " hovered=<null>";
        out << " pointer=" << vectorToString(Input::mgr()->getMouseCoordsInternal());
        debugLog(out.str());
    }

    m_state.focusDuringOverview = selected;
    latchHoverSelectionAnchor(Input::mgr()->getMouseCoordsInternal());
    m_queuedOverviewSelectionTarget.reset();
    m_queuedOverviewSelectionSyncScrollingSpot = false;
    m_queuedOverviewLiveFocusTarget.reset();
    m_queuedOverviewLiveFocusSyncScrollingSpot = false;
    syncRealFocusDuringOverview(selected, syncScrollingSpot);
    updateSelectedWindowLayout(previousSelected);
}

void OverviewController::queueSelectionRetargetDuringOverview(const PHLWINDOW& window, bool syncScrollingSpot, const char* source) {
    if (!window || !window->mapped() || !hasManagedWindow(window))
        return;

    m_queuedOverviewSelectionTarget = window;
    m_queuedOverviewSelectionSyncScrollingSpot = syncScrollingSpot;

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] queue selection retarget during overview target=" << debugWindowLabel(window)
            << " source=" << (source ? source : "?")
            << " syncScrollingSpot=" << (syncScrollingSpot ? 1 : 0);
        debugLog(out.str());
    }
}

void OverviewController::flushQueuedSelectionRetargetDuringOverview() {
    if (sessionLocked())
        return;

    const auto queuedTarget = m_queuedOverviewSelectionTarget.lock();
    if (!queuedTarget)
        return;

    if (!isVisible() || m_state.phase != Phase::Active || m_gestureSession.active || m_workspaceTransition.active || m_beginCloseInProgress)
        return;

    m_queuedOverviewSelectionTarget.reset();
    const bool syncScrollingSpot = m_queuedOverviewSelectionSyncScrollingSpot;
    m_queuedOverviewSelectionSyncScrollingSpot = false;

    if (!queuedTarget->mapped() || !hasManagedWindow(queuedTarget))
        return;

    const auto queuedIt =
        std::find_if(m_state.windows.begin(), m_state.windows.end(), [&](const ManagedWindow& managed) { return managed.window == queuedTarget; });
    if (queuedIt == m_state.windows.end())
        return;

    const auto previousSelectedWindow = m_lastLayoutSelectedWindow.lock();
    m_state.selectedIndex = static_cast<std::size_t>(std::distance(m_state.windows.begin(), queuedIt));
    m_state.focusDuringOverview = queuedTarget;

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] flush queued selection retarget during overview target=" << debugWindowLabel(queuedTarget)
            << " syncScrollingSpot=" << (syncScrollingSpot ? 1 : 0)
            << " previousLayoutSelected=" << debugWindowLabel(previousSelectedWindow);
        debugLog(out.str());
    }

    updateSelectedWindowLayout(previousSelectedWindow);
    queueRealFocusDuringOverview(queuedTarget, syncScrollingSpot, "frame-coalesced");
}

void OverviewController::queueRealFocusDuringOverview(const PHLWINDOW& window, bool syncScrollingSpot, const char* source) {
    if (!window || !window->mapped() || !hasManagedWindow(window))
        return;

    m_queuedOverviewLiveFocusTarget = window;
    m_queuedOverviewLiveFocusSyncScrollingSpot = syncScrollingSpot;

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] queue real focus during overview target=" << debugWindowLabel(window)
            << " source=" << (source ? source : "?")
            << " syncScrollingSpot=" << (syncScrollingSpot ? 1 : 0);
        debugLog(out.str());
    }
}

void OverviewController::flushQueuedRealFocusDuringOverview() {
    if (sessionLocked())
        return;

    const auto queuedTarget = m_queuedOverviewLiveFocusTarget.lock();
    if (!queuedTarget)
        return;

    if (!isVisible() || m_state.phase != Phase::Active || m_gestureSession.active || m_workspaceTransition.active || m_beginCloseInProgress)
        return;

    const bool syncScrollingSpot = m_queuedOverviewLiveFocusSyncScrollingSpot;
    m_queuedOverviewLiveFocusTarget.reset();
    m_queuedOverviewLiveFocusSyncScrollingSpot = false;

    if (!queuedTarget->mapped() || !hasManagedWindow(queuedTarget))
        return;

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] flush queued real focus during overview target=" << debugWindowLabel(queuedTarget)
            << " syncScrollingSpot=" << (syncScrollingSpot ? 1 : 0);
        debugLog(out.str());
    }

    syncRealFocusDuringOverview(queuedTarget, syncScrollingSpot);
}

void OverviewController::updateSelectedWindowLayout(const PHLWINDOW& previousSelectedWindow, PHLWINDOW expansionTarget,
                                                    std::optional<double> expansionScale, bool preserveBaseTargets) {
    if (!expandSelectedWindowEnabled() || !isVisible() || m_state.phase != Phase::Active || m_gestureSession.active || m_workspaceTransition.active)
        return;

    if (!expansionTarget) {
        const auto currentSelection = selectedWindow();
        const auto currentSelectedWindow = currentSelection ? currentSelection : Desktop::focusState()->window();
        const auto currentHoveredWindow = !focusFollowsMouseEnabled() && m_state.hoveredIndex && *m_state.hoveredIndex < m_state.windows.size() ?
            m_state.windows[*m_state.hoveredIndex].window : PHLWINDOW{};
        const auto previousLayoutSelectedWindow = m_lastLayoutSelectedWindow.lock();
        const auto previousLayoutHoveredWindow = m_lastLayoutHoveredWindow.lock();
        if (currentSelectedWindow == previousLayoutSelectedWindow && currentHoveredWindow == previousLayoutHoveredWindow)
            return;

        m_lastLayoutSelectedWindow = currentSelectedWindow;
        m_lastLayoutHoveredWindow = currentHoveredWindow;

        const auto expansionTargets = resolveWindowExpansionTargets(m_state.selectedIndex, m_state.hoveredIndex, focusFollowsMouseEnabled(),
                                                                     selectedExpandScale(), hoverExpandScale());
        bool preserveTargets = false;
        for (const auto& target : expansionTargets) {
            if (target.index >= m_state.windows.size())
                continue;
            updateSelectedWindowLayout(previousSelectedWindow, m_state.windows[target.index].window, target.scale, preserveTargets);
            preserveTargets = true;
        }
        return;
    }

    const auto currentSelectedWindow = expansionTarget;

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] expand-target relayout previousSelected=" << debugWindowLabel(previousSelectedWindow)
            << " target=" << debugWindowLabel(currentSelectedWindow)
            << " requestedScale=" << expansionScale.value_or(selectedExpandScale());
        if (m_state.hoveredIndex && *m_state.hoveredIndex < m_state.windows.size())
            out << " hovered=" << *m_state.hoveredIndex << ":" << debugWindowLabel(m_state.windows[*m_state.hoveredIndex].window);
        else
            out << " hovered=<null>";
        if (m_state.selectedIndex && *m_state.selectedIndex < m_state.windows.size())
            out << " selected=" << *m_state.selectedIndex << ":" << debugWindowLabel(m_state.windows[*m_state.selectedIndex].window);
        else
            out << " selected=<null>";
        debugLog(out.str());
        logOverviewLayoutState("before expand-target relayout", m_state);
    }

    m_hoverSelectionRetargetBlockedUntil =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(static_cast<int>(std::round(hoverRelayoutDurationMs() + 48.0)));
    m_hoverSelectionRetargetCandidateIndex.reset();
    m_hoverSelectionRetargetCandidateSince = {};
    m_hoverSelectionRetargetCandidatePrimed = false;

    const auto managedForWindow = [&](const PHLWINDOW& window) -> ManagedWindow* {
        const auto it = std::find_if(m_state.windows.begin(), m_state.windows.end(), [&](const ManagedWindow& managed) { return managed.window == window; });
        return it == m_state.windows.end() ? nullptr : &*it;
    };

    auto* currentManaged = managedForWindow(currentSelectedWindow);
    if (!currentManaged) {
        rebuildVisibleState(currentSelectedWindow, true);
        return;
    }

    const std::size_t currentManagedIndex = static_cast<std::size_t>(currentManaged - m_state.windows.data());
    bool              shouldAnimateRelayout = false;
    std::vector<Rect> baseTargets;
    baseTargets.reserve(m_state.windows.size());
    for (auto& managed : m_state.windows) {
        managed.relayoutFromGlobal = currentPreviewRect(managed);
        // A second independent expansion starts from the first expansion's
        // final targets, keeping selected and hovered previews enlarged.
        if (!preserveBaseTargets && managed.targetMonitor) {
            managed.targetGlobal = overviewContentTargetForSlot(managed.window, managed.targetMonitor, managed.slot);
        } else if (!preserveBaseTargets) {
            managed.targetGlobal = managed.relayoutFromGlobal;
        }
        baseTargets.push_back(managed.targetGlobal);
    }

    if (!currentManaged->targetMonitor) {
        rebuildVisibleState(currentSelectedWindow, true);
        return;
    }

    auto boundsLocal = overviewContentRectForMonitor(currentManaged->targetMonitor, m_state);
    auto* tiles=TilesController::get();
    const auto expansionTile=workspaceScoped() && tiles && tiles->enabled(currentManaged->targetMonitor)?tiles->preferredTile(currentManaged->window->m_workspace,currentManaged->targetMonitor):0;
    if (expansionTile) boundsLocal=tileContentRect(currentManaged->targetMonitor,expansionTile,m_state);
    const Rect boundsGlobal =
        makeRect(currentManaged->targetMonitor->m_position.x + boundsLocal.x, currentManaged->targetMonitor->m_position.y + boundsLocal.y, boundsLocal.width, boundsLocal.height);
    if (boundsGlobal.width <= 1.0 || boundsGlobal.height <= 1.0) {
        rebuildVisibleState(currentSelectedWindow, true);
        return;
    }

    std::vector<std::size_t> peers;
    std::vector<Rect> orderTargets;
    orderTargets.reserve(m_state.windows.size());
    for (std::size_t index = 0; index < m_state.windows.size(); ++index) {
        const auto& managed = m_state.windows[index];
        orderTargets.push_back(managed.targetMonitor ? overviewContentTargetForSlot(managed.window, managed.targetMonitor, managed.slot) : baseTargets[index]);
        if (index != currentManagedIndex && managed.targetMonitor == currentManaged->targetMonitor &&
            (!expansionTile || tiles->preferredTile(managed.window->m_workspace, managed.targetMonitor) == expansionTile))
            peers.push_back(index);
    }
    const auto result = expansion::compute(baseTargets, orderTargets, currentManagedIndex, peers, boundsGlobal, loadLayoutConfig(),
                                           m_state.windows.size() <= 1 ? 1.0 : expansionScale.value_or(selectedExpandScale()));
    for (std::size_t index = 0; index < m_state.windows.size(); ++index)
        m_state.windows[index].targetGlobal = result.targets[index];

    for (auto& managed : m_state.windows) {
        if (!rectApproxEqual(managed.relayoutFromGlobal, managed.targetGlobal, 0.5))
            shouldAnimateRelayout = true;
    }

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] expand-target ripple push target=" << debugWindowLabel(currentSelectedWindow)
            << " peers=" << peers.size()
            << " radius=" << result.rippleRadius
            << " scale=" << result.appliedScale
            << " scaleCap=" << result.scaleCap
            << " growthCap=" << result.scaleCapByGrowth
            << " boundsCap=" << result.scaleCapByBounds
            << " minGap=" << result.minGapX << 'x' << result.minGapY
            << " maxShift=" << result.maxShift
            << " selectedTarget=" << rectToString(m_state.windows[currentManagedIndex].targetGlobal);
        debugLog(out.str());
    }

    if (!shouldAnimateRelayout) {
        if (debugLogsEnabled())
            debugLog("[hymission] expand-target relayout skipped (in-place target unchanged)");
        return;
    }

    beginRelayoutAnimation();
}

void OverviewController::clearPendingWindowGeometryRetry() {
    m_pendingWindowGeometryRetryTarget.reset();
    m_pendingWindowGeometryRetryRemaining = 0;
    m_pendingWindowGeometryRetryScheduled = false;
    ++m_pendingWindowGeometryRetryGeneration;
}

void OverviewController::scheduleVisibleStateRebuild() {
    if (m_visibleStateRebuildScheduled)
        return;

    if (!EventLoop::mgr()) {
        rebuildVisibleState();
        return;
    }

    m_visibleStateRebuildScheduled = true;
    const auto generation = ++m_visibleStateRebuildGeneration;
    m_idleTasks.post([this, generation] {
        if (g_controller != this || sessionLocked() || generation != m_visibleStateRebuildGeneration)
            return;

        m_visibleStateRebuildScheduled = false;
        if (!isVisible() || m_state.phase == Phase::Closing || m_state.phase == Phase::ClosingSettle)
            return;

        rebuildVisibleState();
    });
}

void OverviewController::scheduleWorkspaceChangeHandling(const PHLWORKSPACE& workspace, OverviewWorkspaceChangeAction action, bool allowExternalTransition) {
    m_pendingWorkspaceChange = workspace;
    m_pendingWorkspaceChangeAction = action;
    m_pendingWorkspaceChangeAllowExternalTransition = allowExternalTransition;

    if (m_workspaceChangeHandlingScheduled)
        return;

    if (!EventLoop::mgr()) {
        if (!insideRenderLifecycle()) {
            if (action == OverviewWorkspaceChangeAction::Rebuild) {
                if (allowExternalTransition && beginExternalOverviewWorkspaceTransition(workspace)) {
                    m_pendingWorkspaceChange.reset();
                    m_pendingWorkspaceChangeAction.reset();
                    m_pendingWorkspaceChangeAllowExternalTransition = false;
                    return;
                }

                if (m_workspaceTransition.active)
                    clearOverviewWorkspaceTransition();
                rebuildVisibleState();
            } else {
                beginClose(CloseMode::Abort);
            }
            m_pendingWorkspaceChange.reset();
            m_pendingWorkspaceChangeAction.reset();
            m_pendingWorkspaceChangeAllowExternalTransition = false;
        }
        return;
    }

    m_workspaceChangeHandlingScheduled = true;
    const auto generation = ++m_workspaceChangeHandlingGeneration;
    m_idleTasks.post([this, generation] {
        if (g_controller != this || sessionLocked() || generation != m_workspaceChangeHandlingGeneration)
            return;

        m_workspaceChangeHandlingScheduled = false;
        const auto workspace = m_pendingWorkspaceChange.lock();
        if (!workspace || !m_pendingWorkspaceChangeAction.has_value()) {
            m_pendingWorkspaceChangeAction.reset();
            m_pendingWorkspaceChangeAllowExternalTransition = false;
            return;
        }
        const auto action = *m_pendingWorkspaceChangeAction;
        const bool allowExternalTransition = m_pendingWorkspaceChangeAllowExternalTransition;
        m_pendingWorkspaceChangeAction.reset();
        m_pendingWorkspaceChangeAllowExternalTransition = false;

        if (insideRenderLifecycle()) {
            scheduleWorkspaceChangeHandling(workspace, action, allowExternalTransition);
            return;
        }

        if (action == OverviewWorkspaceChangeAction::Rebuild) {
            if (allowExternalTransition && beginExternalOverviewWorkspaceTransition(workspace))
                return;

            if (m_workspaceTransition.active)
                clearOverviewWorkspaceTransition();
            rebuildVisibleState();
            return;
        }

        beginClose(CloseMode::Abort);
    });
}

void OverviewController::schedulePendingWindowGeometryRetry(const PHLWINDOW& window) {
    if (!window || !EventLoop::mgr() || !isVisible() || m_state.phase == Phase::Closing || m_state.phase == Phase::ClosingSettle)
        return;

    const auto pendingTarget = m_pendingWindowGeometryRetryTarget.lock();
    if (pendingTarget != window)
        m_pendingWindowGeometryRetryRemaining = 2;
    m_pendingWindowGeometryRetryTarget = window;

    if (m_pendingWindowGeometryRetryScheduled)
        return;

    m_pendingWindowGeometryRetryScheduled = true;
    const auto generation = ++m_pendingWindowGeometryRetryGeneration;
    m_idleTasks.post([this, generation] {
        if (g_controller != this || sessionLocked() || generation != m_pendingWindowGeometryRetryGeneration)
            return;

        m_pendingWindowGeometryRetryScheduled = false;

        if (!isVisible() || m_state.phase == Phase::Closing || m_state.phase == Phase::ClosingSettle) {
            clearPendingWindowGeometryRetry();
            return;
        }

        const auto window = m_pendingWindowGeometryRetryTarget.lock();
        if (!window || !windowMatchesOverviewScope(window, m_state, false)) {
            clearPendingWindowGeometryRetry();
            return;
        }

        if (hasManagedWindow(window)) {
            clearPendingWindowGeometryRetry();
            return;
        }

        if (m_pendingWindowGeometryRetryRemaining == 0) {
            clearPendingWindowGeometryRetry();
            return;
        }

        --m_pendingWindowGeometryRetryRemaining;
        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] retry overview rebuild for pending window geometry target=" << debugWindowLabel(window)
                << " retriesLeft=" << m_pendingWindowGeometryRetryRemaining;
            debugLog(out.str());
        }

        rebuildVisibleState();
        if (!isVisible()) {
            clearPendingWindowGeometryRetry();
            return;
        }

        if (!windowMatchesOverviewScope(window, m_state, false) || hasManagedWindow(window) || windowHasUsableStateGeometry(window) ||
            m_pendingWindowGeometryRetryRemaining == 0) {
            clearPendingWindowGeometryRetry();
            return;
        }

        schedulePendingWindowGeometryRetry(window);
    });
}

void OverviewController::updatePendingWindowGeometryRetry(const PHLWINDOW& window) {
    if (!window)
        return;

    const auto pendingTarget = m_pendingWindowGeometryRetryTarget.lock();
    if (!isVisible() || m_state.phase == Phase::Closing || m_state.phase == Phase::ClosingSettle) {
        if (pendingTarget == window)
            clearPendingWindowGeometryRetry();
        return;
    }

    if (!windowMatchesOverviewScope(window, m_state, false) || hasManagedWindow(window) || windowHasUsableStateGeometry(window)) {
        if (pendingTarget == window)
            clearPendingWindowGeometryRetry();
        return;
    }

    schedulePendingWindowGeometryRetry(window);
}

bool OverviewController::matchesPendingLiveFocusWorkspaceChange(const PHLWORKSPACE& workspace) const {
    if (!workspace)
        return false;

    const auto pendingTarget = m_pendingLiveFocusWorkspaceChangeTarget.lock();
    return pendingTarget && pendingTarget->m_workspace && pendingTarget->m_workspace == workspace;
}

void OverviewController::clearPendingStripWorkspaceChange() {
    m_pendingStripWorkspaceChangeTarget.reset();
}

bool OverviewController::matchesPendingStripWorkspaceChange(const PHLWORKSPACE& workspace) const {
    if (!workspace)
        return false;

    const auto pendingTarget = m_pendingStripWorkspaceChangeTarget.lock();
    return pendingTarget && pendingTarget == workspace;
}

void OverviewController::clearPostCloseForcedFocus() {
    const auto forcedTarget = m_postCloseForcedFocus.lock();
    if (forcedTarget && Input::mgr()->m_forcedFocus.lock() == forcedTarget)
        Input::mgr()->m_forcedFocus.reset();

    m_postCloseForcedFocus.reset();
    m_postCloseForcedFocusLatched = false;
    m_ignorePostCloseMouseMoveCount = 0;
}

void OverviewController::clearPostCloseDispatcher() {
    m_postCloseNativeAction = nullptr;
    m_postCloseDispatcher = PostCloseDispatcher::None;
    m_postCloseDispatcherArgs.clear();
}

void OverviewController::queuePostCloseDispatcher(PostCloseDispatcher dispatcher, std::string args) {
    m_postCloseDispatcher = dispatcher;
    m_postCloseDispatcherArgs = std::move(args);
}

std::optional<Actions::ActionResult> OverviewController::queueNativeFullscreenAction(std::function<Actions::ActionResult()> action) {
    if (sessionLocked() || !isVisible())
        return std::nullopt;
    if (m_state.phase == Phase::Closing || m_state.phase == Phase::ClosingSettle)
        return Actions::ActionResult{};
    if (!selectedWindow())
        return Actions::actionError("no selected window in overview");
    clearPostCloseDispatcher();
    m_postCloseNativeAction = std::move(action);
    beginClose(CloseMode::ActivateSelection);
    return Actions::ActionResult{};
}

SDispatchResult OverviewController::runHookedDispatcher(PostCloseDispatcher dispatcher, std::string args) {
    DispatcherHandler original;
    const char*       label = nullptr;
    switch (dispatcher) {
        case PostCloseDispatcher::Fullscreen:
            original = m_fullscreenActiveOriginal;
            label = "fullscreen";
            break;
        case PostCloseDispatcher::FullscreenState:
            original = m_fullscreenStateActiveOriginal;
            label = "fullscreenstate";
            break;
        case PostCloseDispatcher::None:
            return {};
    }

    if (!original)
        return {.success = false, .error = "fullscreen dispatcher hook unavailable"};

    if (sessionLocked() || !isVisible())
        return original(std::move(args));

    if (m_state.phase == Phase::Closing || m_state.phase == Phase::ClosingSettle)
        return {};

    if (!selectedWindow())
        return {.success = false, .error = "no selected window in overview"};

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] queue post-close dispatcher " << label << " args=" << args;
        debugLog(out.str());
    }

    queuePostCloseDispatcher(dispatcher, std::move(args));
    beginClose(CloseMode::ActivateSelection);
    return {};
}

void OverviewController::setFullscreenRenderOverride(bool suppress) {
    if (suppress) {
        m_state.fullscreenOverrideActive = true;

        for (const auto& backup : m_state.fullscreenBackups) {
            if (!backup.workspace || !backup.originalFullscreenWindow || backup.originalFullscreenMode == FSMODE_NONE)
                continue;
            if (const auto workspaceMonitor = backup.workspace->m_monitor.lock())
                workspaceMonitor->m_solitaryClient.reset();
        }

        const auto exposeWindow = [&](const PHLWINDOW& window) {
            if (!window || !window->mapped() || isWindowClosePending(window))
                return;

            auto& alpha = window->presentation().alpha(Desktop::View::WINDOW_ALPHA_FULLSCREEN);
            const auto existing = std::find_if(m_fullscreenAlphaBackups.begin(), m_fullscreenAlphaBackups.end(),
                                               [&](const FullscreenAlphaBackup& backup) { return backup.window == window; });
            const bool alreadyBackedUp = existing != m_fullscreenAlphaBackups.end();
            const bool needsOverride = std::abs(alpha->value() - 1.0F) > 0.0001F || std::abs(alpha->goal() - 1.0F) > 0.0001F;
            if (!alreadyBackedUp && needsOverride) {
                m_fullscreenAlphaBackups.push_back({.window = window, .value = alpha->value(), .goal = alpha->goal(),
                                                   .wasCovered = window->m_workspace && coveredByFullscreen(window)});
            }

            if (needsOverride) {
                alpha->setValueAndWarp(1.0F);
                *alpha = 1.0F;
            }
        };

        for (const auto& managed : m_state.windows)
            exposeWindow(managed.window);
        for (const auto& managed : m_state.transientClosingWindows)
            exposeWindow(managed.window);

        return;
    }

    for (const auto& backup : m_state.fullscreenBackups) {
        if (!backup.workspace || !backup.originalFullscreenWindow || backup.originalFullscreenMode == FSMODE_NONE)
            continue;
        if (const auto workspaceMonitor = backup.workspace->m_monitor.lock())
            workspaceMonitor->m_solitaryClient.reset();
    }

    for (const auto& backup : m_fullscreenAlphaBackups) {
        if (!backup.window)
            continue;

        // Fullscreen can change before teardown, even if the close is aborted.
        const bool hasMappedWorkspace = backup.window->mapped() && backup.window->m_workspace;
        const bool covered = hasMappedWorkspace && coveredByFullscreen(backup.window);
        const auto restoreGoal = fullscreenAlphaRestoreGoal(backup.wasCovered, hasMappedWorkspace, covered, backup.goal);
        if (!restoreGoal && !covered)
            continue;

        auto& alpha = backup.window->presentation().alpha(Desktop::View::WINDOW_ALPHA_FULLSCREEN);
        if (restoreGoal)
            alpha->setValueAndWarp(backup.value);
        // Newly covered windows fade from their current value.
        const float goal = restoreGoal.value_or(0.0F);
        if (covered || std::abs(goal - alpha->goal()) > 0.0001F)
            *alpha = goal;
    }
    m_fullscreenAlphaBackups.clear();

    m_state.fullscreenOverrideActive = false;
}

bool OverviewController::transformBoxForWindow(const PHLWINDOW& window, const PHLMONITOR& monitor, CBox& box, bool scaled) const {
    const auto transform = windowTransformFor(window, monitor);
    if (!transform)
        return false;

    const double monitorScale = scaled ? monitor->m_scale : 1.0;
    const Rect actual = scaled ? makeRect((transform->actualGlobal.x - monitor->m_position.x) * monitorScale, (transform->actualGlobal.y - monitor->m_position.y) * monitorScale,
                                          transform->actualGlobal.width * monitorScale, transform->actualGlobal.height * monitorScale)
                               : transform->actualGlobal;
    const Rect target = scaled ? makeRect((transform->targetGlobal.x - monitor->m_position.x) * monitorScale, (transform->targetGlobal.y - monitor->m_position.y) * monitorScale,
                                          transform->targetGlobal.width * monitorScale, transform->targetGlobal.height * monitorScale)
                               : transform->targetGlobal;

    box.x = target.x + (box.x - actual.x) * transform->scaleX;
    box.y = target.y + (box.y - actual.y) * transform->scaleY;
    box.width = std::max(1.0, box.width * transform->scaleX);
    box.height = std::max(1.0, box.height * transform->scaleY);
    return true;
}

CRegion OverviewController::transformRegionForWindow(const PHLWINDOW& window, const PHLMONITOR& monitor, const CRegion& region, bool scaled) const {
    CRegion transformed;
    bool    changed = false;

    region.forEachRect([&](const pixman_box32_t& rect) {
        CBox box{
            static_cast<double>(rect.x1),
            static_cast<double>(rect.y1),
            static_cast<double>(rect.x2 - rect.x1),
            static_cast<double>(rect.y2 - rect.y1),
        };

        if (transformBoxForWindow(window, monitor, box, scaled))
            changed = true;

        transformed.add(box);
    });

    return changed ? transformed : region.copy();
}

void OverviewController::beginOpen(const PHLMONITOR& monitor, ScopeOverride requestedScope, PHLWINDOW preferredSelectedWindow,
                                   const std::vector<WorkspaceOverride>& workspaceOverrides) {
    if (sessionLocked())
        return;

    StageController::cancelTileTransfer();

    setAnimationsEnabledOverride(false);
    clearToggleSwitchSession();

    const auto buildStart = std::chrono::steady_clock::now();
    const bool wasVisible = isVisible();
    const auto previousFocusBeforeOpen = wasVisible ? m_state.focusBeforeOpen : PHLWINDOW{};
    const double fromVisual = isVisible() ? visualProgress() : 0.0;
    clearOverviewWorkspaceTransition();
    m_workspaceSwipeGesture = {};
    recordWindowActivation(Desktop::focusState()->window());
    const auto layoutSelectedWindow =
        preferredSelectedWindow && preferredSelectedWindow->mapped() ? preferredSelectedWindow :
        (expandSelectedWindowEnabled() ? Desktop::focusState()->window() : PHLWINDOW{});
    State next = buildState(monitor, requestedScope, workspaceOverrides, false, false, layoutSelectedWindow, wasVisible ? &m_state : nullptr);
    // An empty overview is a normal no-op, including when opened by a gesture.
    if (next.windows.empty() && next.stripEntries.empty())
        return;

    if (!wasVisible) {
        for (auto& window : next.windows) {
            const auto origin = StageController::overviewOrigin(window.window);
            if (!origin)
                continue;
            if (stage::overviewEndpointVisible(*origin) || origin->viewport.revealDecorations) {
                window.stageOpeningGlobal = origin->window;
                window.stageOpeningEndpoint = origin;
            } else
                window.stageOpeningGlobal = offscreenAnimationEndpointFor(window, origin->window);
        }
    } else {
        // Reversing a close must reuse the same Stage scene. Querying live Stage
        // here would sample its suspended/old workspace instead of the exit.
        for (auto& window : next.windows) {
            const auto* previous = managedWindowFor(window.window);
            if (!previous)
                continue;
            const bool closing = m_state.phase == Phase::Closing || m_state.phase == Phase::ClosingSettle ||
                (m_gestureSession.active && !m_gestureSession.opening);
            window.stageOpeningGlobal = closing ? std::optional{previous->exitGlobal} : previous->stageOpeningGlobal;
            window.stageOpeningEndpoint = closing ? previous->stageClosingEndpoint : previous->stageOpeningEndpoint;
            if (previous->stageOpeningEndpoint || previous->stageClosingEndpoint || previous->stageTransitionStart) {
                const Rect output{window.targetMonitor->m_position.x, window.targetMonitor->m_position.y,
                                  window.targetMonitor->m_size.x, window.targetMonitor->m_size.y};
                const auto frame = stageTransitionFrame(window.window, previous->targetMonitor).value_or(
                    stage::EdgeFrame{stage::edgeViewport(output, 0, 0), output});
                window.stageTransitionStart = stage::OverviewEndpoint{currentPreviewRect(*previous), frame.viewport, frame.clip};
                window.stageTransitionStartProgress = fromVisual;
                window.stageTransitionOpening = true;
            }
        }
    }

    if (previousFocusBeforeOpen)
        next.focusBeforeOpen = previousFocusBeforeOpen;
    for (const auto& override : workspaceOverrides) {
        if (override.monitorId == monitor->m_id && override.workspace) {
            next.ownerWorkspace = override.workspace;
            break;
        }
    }

    if (!activateHooks())
        return;

    if (!wasVisible)
        m_overviewHasProtectedContent = false;

    setDamageTrackingOverride(true);
    restoreOverviewRenderState();
    clearPendingWindowGeometryRetry();
    m_visibleStateRebuildScheduled = false;
    ++m_visibleStateRebuildGeneration;
    clearPostCloseForcedFocus();
    clearPostCloseDispatcher();
    m_lastLayoutSelectedWindow.reset();
    m_lastLayoutHoveredWindow.reset();
    m_queuedOverviewSelectionTarget.reset();
    m_queuedOverviewSelectionSyncScrollingSpot = false;
    m_queuedOverviewLiveFocusTarget.reset();
    m_queuedOverviewLiveFocusSyncScrollingSpot = false;
    m_pendingLiveFocusWorkspaceChangeTarget.reset();
    m_pendingWorkspaceChange.reset();
    m_pendingWorkspaceChangeAction.reset();
    m_workspaceChangeHandlingScheduled = false;
    ++m_workspaceChangeHandlingGeneration;
    clearPendingStripWorkspaceChange();
    m_dropAnimation.reset();
    clearStripWindowDragState();
    clearPickLabelPrefixState();
    clearSpatialPickCache();
    m_primaryButtonPressed = false;
    next.phase = Phase::Opening;
    next.animationProgress = 0.0;
    next.animationFromVisual = fromVisual;
    next.animationToVisual = 1.0;
    next.animationStart = {};
    m_deactivatePending = false;
    carryOverWorkspaceStripSnapshots(next, m_state);
    m_state = std::move(next);
    sendSearchResultCount();
    warnAboutVimLabels();
    if (!pickLabelsEnabled() && !vimKeysEnabled())
        (void)startSearchInput();
    armOverviewRenderState(m_state);
    m_hoverSelectionAnchorValid = false;
    m_hoverSelectionRetargetBlockedUntil = {};
    m_hoverSelectionRetargetCandidateIndex.reset();
    m_hoverSelectionRetargetCandidateSince = {};
    m_hoverSelectionRetargetCandidatePrimed = false;
    if (m_state.selectedIndex && *m_state.selectedIndex < m_state.windows.size())
        latchHoverSelectionAnchor(Input::mgr()->getMouseCoordsInternal());
    applyWorkspaceNameOverrides(m_state);
    syncHiddenStripLayerProxies();
    setInputFollowMouseOverride(true);
    setScrollingFollowFocusOverride(true);
    setFullscreenRenderOverride(true);
    refreshWorkspaceStripSnapshots();
    for (const auto& output : ownedMonitors())
        output->m_solitaryClient.reset();
    m_postOpenRefreshFrames = 3;
    if (!m_suppressInitialHoverUpdate)
        updateHoveredFromPointer(false, false, false, false, "opening-complete");

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] beginOpen monitor=" << m_state.ownerMonitor->m_name << " windows=" << m_state.windows.size() << " fromVisual=" << fromVisual
            << " buildMs=" << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - buildStart).count()
            << " scope=";
        switch (m_state.collectionPolicy.requestedScope) {
            case ScopeOverride::Default:
                out << "default";
                break;
            case ScopeOverride::OnlyCurrentWorkspace:
                out << "onlycurrentworkspace";
                break;
            case ScopeOverride::ForceAll:
                out << "forceall";
                break;
        }
        out << " monitors=" << m_state.participatingMonitors.size() << " workspaces=" << m_state.managedWorkspaces.size() << " fullscreenBackups="
            << m_state.fullscreenBackups.size();
        debugLog(out.str());
        logOverviewLayoutState("beginOpen", m_state);
        if (const auto selected = selectedWindow(); selected && selected->m_workspace && isScrollingWorkspace(selected->m_workspace))
            logScrollingWorkspaceSpotState("beginOpen", selected->m_workspace, selected);
    }

    damageOwnedMonitors();
}

bool OverviewController::retargetGestureScope(ScopeOverride requestedScope) {
    auto preferredWindow = preferredOverviewExitFocus();
    if (!preferredWindow)
        preferredWindow = selectedWindow();
    PHLMONITOR monitor = m_state.ownerMonitor;
    std::vector<WorkspaceOverride> workspaceOverrides;

    const auto targetPolicy = loadCollectionPolicy(requestedScope);
    if (targetPolicy.onlyActiveWorkspace && preferredWindow && preferredWindow->mapped() && preferredWindow->m_workspace &&
        !(preferredWindow->m_workspace->type() == Workspace::eWorkspaceType::SPECIAL)) {
        const auto workspace = preferredWindow->m_workspace;
        if (const auto workspaceMonitor = workspace->m_monitor.lock()) {
            monitor = workspaceMonitor;
            workspaceOverrides.push_back({
                .monitorId = workspaceMonitor->m_id,
                .workspace = workspace,
                .workspaceId = workspaceKey(workspace),
                .workspaceName = workspace->displayName(),
                .syntheticEmpty = false,
            });
        }

        const bool temporarilyDisabledAnimations = !m_animationsEnabledOverridden;
        if (temporarilyDisabledAnimations)
            setAnimationsEnabledOverride(true);

        m_pendingLiveFocusWorkspaceChangeTarget = preferredWindow;
        const bool alreadyFocused = Desktop::focusState()->window() == preferredWindow;
        const bool activatedWorkspace = activateWindowWorkspaceForFocus(preferredWindow);
        if (!alreadyFocused || activatedWorkspace)
            focusWindowCompat(preferredWindow, false, Desktop::FOCUS_REASON_DESKTOP_STATE_CHANGE);
        recordWindowActivation(preferredWindow, true);
        (void)syncScrollingWorkspaceSpotOnWindow(preferredWindow);
        if (Animation::mgr())
            Animation::mgr()->frameTick();
        if (m_pendingLiveFocusWorkspaceChangeTarget.lock() == preferredWindow)
            m_pendingLiveFocusWorkspaceChangeTarget.reset();

        if (temporarilyDisabledAnimations)
            setAnimationsEnabledOverride(false);
    }

    if (!monitor)
        monitor = ::State::monitorState()->query().vec(Pointer::mgr()->position()).run();
    if (!monitor)
        return false;

    // The pointer still belongs to the previous scope's geometry. Do not let
    // the initial hover pass replace the window that this gesture targets.
    const ScopedFlag suppressInitialHover(m_suppressInitialHoverUpdate);
    beginOpen(monitor, requestedScope, preferredWindow, workspaceOverrides);
    const bool retargeted = isVisible() && m_state.collectionPolicy.requestedScope == requestedScope;
    if (retargeted && !workspaceOverrides.empty()) {
        // We crossed the desktop and activated the selected workspace. The
        // compact side is now opening from that desktop, not the one where the
        // all-workspace overview began. Releasing below its open threshold (or
        // cancelling it) must not focus the old workspace while the compact
        // state still contains only windows from the target workspace.
        m_state.focusBeforeOpen = preferredWindow;
    }
    return retargeted;
}

void OverviewController::beginClose(CloseMode mode, std::optional<double> fromVisualOverride, bool deferFullscreenMutations) {
    // All closing paths (selection, Escape, gesture, abort) relinquish input
    // before their early exits; no ghost/settlement may retain the drag owner.
    clearStripWindowDragState();
    if (sessionLocked())
        return;

    if (!isVisible())
        return;

    if (mode != CloseMode::Abort && (m_state.phase == Phase::Closing || m_state.phase == Phase::ClosingSettle))
        return;

    if (mode == CloseMode::Abort && m_state.phase == Phase::Closing)
        return;

    cancelAndClearTimer(m_stripRefreshTimer);
    const ScopedFlag beginCloseGuard(m_beginCloseInProgress);
    stopSearchInput(false);
    clearToggleSwitchSession();

    clearPendingWindowGeometryRetry();
    m_visibleStateRebuildScheduled = false;
    ++m_visibleStateRebuildGeneration;

    if (mode == CloseMode::Abort)
        clearPostCloseDispatcher();

    m_queuedOverviewSelectionTarget.reset();
    m_queuedOverviewSelectionSyncScrollingSpot = false;
    m_queuedOverviewLiveFocusTarget.reset();
    m_queuedOverviewLiveFocusSyncScrollingSpot = false;

    if (m_state.phase == Phase::Active && m_state.relayoutActive) {
        for (auto& managed : m_state.windows) {
            managed.targetGlobal = currentPreviewRect(managed);
            managed.relayoutFromGlobal = managed.targetGlobal;
        }
        setRelayoutInactive();
    }

    const double fromVisual = fromVisualOverride.value_or(visualProgress());
    std::vector<std::pair<PHLWINDOW, stage::OverviewEndpoint>> stageStarts;
    if (fromVisual < 1) {
        for (const auto& managed : m_state.windows) {
            if (!managed.targetMonitor)
                continue;
            const auto mon = managed.targetMonitor;
            const Rect output{mon->m_position.x, mon->m_position.y, mon->m_size.x, mon->m_size.y};
            const auto frame = stageTransitionFrame(managed.window, mon).value_or(stage::EdgeFrame{stage::edgeViewport(output, 0, 0), output});
            stageStarts.emplace_back(managed.window, stage::OverviewEndpoint{currentPreviewRect(managed), frame.viewport, frame.clip});
        }
    }
    // Keep the gesture alive until position, crop and edge widths have all
    // been sampled. Clearing it at the swipe-end call site exposes the old
    // phase's progress (often 1), making the first closing frame jump.
    m_gestureSession = {};
    // Predict and commit the same gesture target, including the legacy fallback.
    // deferFullscreenMutations is only ever set by the two trackpad gesture commit sites.
    const bool gestureClose = mode == CloseMode::Normal && deferFullscreenMutations;
    m_state.pendingExitFocus = gestureClose ? resolveGestureCloseFocus() : resolveExitFocus(mode);
    m_state.closeMode = mode;
    m_state.settleStableFrames = 0;
    m_state.settleHasSample = false;
    m_state.settleStart = {};
    m_state.exitFullscreenReapplied = false;
    m_state.deferredFullscreenWorkspaceClear = false;
    m_state.deferredHiddenFullscreenReapply = false;
    m_deactivatePending = false;
    syncHiddenStripLayerProxies();

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] beginClose monitor=" << (m_state.ownerMonitor ? m_state.ownerMonitor->m_name : "?") << " fromVisual=" << fromVisual << " mode=";
        switch (mode) {
            case CloseMode::Normal:
                out << "normal";
                break;
            case CloseMode::ActivateSelection:
                out << "activate";
                break;
            case CloseMode::Abort:
                out << "abort";
                break;
        }
        if (m_state.pendingExitFocus)
            out << " pendingExitFocus=" << debugWindowLabel(m_state.pendingExitFocus);
        else
            out << " pendingExitFocus=<null>";
        if (m_state.focusDuringOverview)
            out << " focusDuringOverview=" << debugWindowLabel(m_state.focusDuringOverview);
        else
            out << " focusDuringOverview=<null>";
        if (m_state.focusBeforeOpen)
            out << " focusBeforeOpen=" << debugWindowLabel(m_state.focusBeforeOpen);
        else
            out << " focusBeforeOpen=<null>";
        if (m_state.hoveredIndex && *m_state.hoveredIndex < m_state.windows.size())
            out << " hovered=" << *m_state.hoveredIndex << ":" << debugWindowLabel(m_state.windows[*m_state.hoveredIndex].window);
        else
            out << " hovered=<null>";
        if (m_state.selectedIndex && *m_state.selectedIndex < m_state.windows.size())
            out << " selected=" << *m_state.selectedIndex << ":" << debugWindowLabel(m_state.windows[*m_state.selectedIndex].window);
        else
            out << " selected=<null>";
        const auto activeWindow = Desktop::focusState()->window();
        if (activeWindow)
            out << " activeBeforeClose=" << debugWindowLabel(activeWindow);
        else
            out << " activeBeforeClose=<null>";
        if (m_state.pendingExitFocus && m_state.pendingExitFocus->m_workspace)
            out << " pendingExitWorkspace=" << debugWorkspaceLabel(m_state.pendingExitFocus->m_workspace);
        else
            out << " pendingExitWorkspace=<null>";
        if (m_state.focusBeforeOpen && m_state.focusBeforeOpen->m_workspace)
            out << " focusBeforeOpenWorkspace=" << debugWorkspaceLabel(m_state.focusBeforeOpen->m_workspace);
        else
            out << " focusBeforeOpenWorkspace=<null>";
        out << " ownerWorkspace=" << debugWorkspaceLabel(m_state.ownerWorkspace);
        debugLog(out.str());
    }

    if (mode != CloseMode::Abort)
        setAnimationsEnabledOverride(true);
    else
        setAnimationsEnabledOverride(false);

    const bool needsDeferredFullscreenClear =
        mode != CloseMode::Abort && deferFullscreenMutations && shouldClearWorkspaceFullscreenForExitTarget(m_state.pendingExitFocus);
    const bool clearedFullscreen =
        mode != CloseMode::Abort && !deferFullscreenMutations && clearWorkspaceFullscreenForExitTarget(m_state.pendingExitFocus);
    const auto* pendingFullscreenBackup = fullscreenBackupForWindow(m_state.pendingExitFocus);
    const bool shouldReapplyOriginalFullscreen = mode != CloseMode::Abort && m_state.pendingExitFocus && pendingFullscreenBackup &&
        m_state.pendingExitFocus == pendingFullscreenBackup->originalFullscreenWindow && pendingFullscreenBackup->originalFullscreenMode != FSMODE_NONE;
    const bool needsDeferredFullscreenReapply = shouldReapplyOriginalFullscreen && deferFullscreenMutations;
    if (needsDeferredFullscreenClear)
        m_state.deferredFullscreenWorkspaceClear = true;
    if (needsDeferredFullscreenReapply)
        m_state.deferredHiddenFullscreenReapply = true;
    if (shouldReapplyOriginalFullscreen && !deferFullscreenMutations) {
        commitOverviewExitFocus(m_state.pendingExitFocus);
        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] beginClose hidden fullscreen reapply " << debugWindowLabel(m_state.pendingExitFocus) << " mode="
                << static_cast<int>(pendingFullscreenBackup->originalFullscreenMode);
            debugLog(out.str());
        }
        if (Fullscreen::controller()->getFullscreenModes(m_state.pendingExitFocus).internal != FSMODE_NONE)
            Fullscreen::controller()->setFullscreenMode(m_state.pendingExitFocus, FSMODE_NONE);
        Fullscreen::controller()->setFullscreenMode(m_state.pendingExitFocus, pendingFullscreenBackup->originalFullscreenMode);
        m_state.exitFullscreenReapplied = true;
    } else if ((needsDeferredFullscreenClear || needsDeferredFullscreenReapply) && debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] beginClose defer fullscreen mutation clear=" << (needsDeferredFullscreenClear ? 1 : 0)
            << " reapply=" << (needsDeferredFullscreenReapply ? 1 : 0);
        debugLog(out.str());
    }
    const bool preferGoalGeometry = shouldPreferGoalExitGeometry(m_state.pendingExitFocus);
    const bool shouldSettle = mode != CloseMode::Abort && m_state.pendingExitFocus &&
        (preferGoalGeometry || clearedFullscreen || m_state.exitFullscreenReapplied || m_state.deferredFullscreenWorkspaceClear ||
         m_state.deferredHiddenFullscreenReapply);
    if (debugLogsEnabled() && m_state.pendingExitFocus) {
        std::ostringstream out;
        out << "[hymission] beginClose geometry preferGoal=" << (preferGoalGeometry ? 1 : 0) << " shouldSettle=" << (shouldSettle ? 1 : 0)
            << " exitFocusChangedWorkspace=" << (exitFocusChangedWorkspace(m_state.pendingExitFocus) ? 1 : 0);
        if (const auto exitMonitor = m_state.pendingExitFocus->m_monitor.lock(); exitMonitor) {
            out << " exitMonitor=" << exitMonitor->m_name;
            out << " activeWorkspaceOnExitMonitor=" << debugWorkspaceLabel(exitMonitor->m_activeWorkspace);
        } else {
            out << " exitMonitor=<null>";
        }
        out << " live=" << rectToString(liveGlobalRectForWindow(m_state.pendingExitFocus));
        out << " goal=" << rectToString(goalGlobalRectForWindow(m_state.pendingExitFocus));
        if (const auto* pendingManaged = managedWindowFor(m_state.pendingExitFocus); pendingManaged)
            out << " preview=" << rectToString(currentPreviewRect(*pendingManaged));
        debugLog(out.str());
    }
    if (shouldSettle) {
        setScrollingFollowFocusOverride(false);
        if (!m_state.exitFullscreenReapplied)
            commitOverviewExitFocus(m_state.pendingExitFocus);
        if (preferGoalGeometry)
            refreshExitLayoutForFocus(m_state.pendingExitFocus);
        for (auto& managed : m_state.windows) {
            if (!managed.window || !managed.window->mapped())
                continue;

            managed.exitGlobal = preferGoalGeometry ? goalGlobalRectForWindow(managed.window) : liveGlobalRectForWindow(managed.window);
        }
        if (debugLogsEnabled() && m_state.pendingExitFocus) {
            if (const auto* pendingManaged = managedWindowFor(m_state.pendingExitFocus)) {
                std::ostringstream out;
                out << "[hymission] beginClose settle target=" << debugWindowLabel(m_state.pendingExitFocus)
                    << " exitGlobal=" << rectToString(pendingManaged->exitGlobal)
                    << " preview=" << rectToString(currentPreviewRect(*pendingManaged));
                debugLog(out.str());
            }
        }
        m_state.phase = Phase::ClosingSettle;
        m_state.animationProgress = 0.0;
        m_state.animationFromVisual = fromVisual;
        m_state.animationToVisual = 0.0;
        m_state.animationStart = {};
        if (debugLogsEnabled())
            debugLog("[hymission] beginClose settle start");
    } else {
        if (mode != CloseMode::Abort)
            commitOverviewExitFocus(m_state.pendingExitFocus);
        m_state.phase = Phase::Closing;
        m_state.animationProgress = 0.0;
        m_state.animationFromVisual = fromVisual;
        m_state.animationToVisual = 0.0;
        m_state.animationStart = {};
        for (auto& managed : m_state.windows)
            managed.exitGlobal = liveGlobalRectForWindow(managed.window);
        applyOffscreenExitAnimationEndpoints(m_state, m_state.pendingExitFocus ? m_state.pendingExitFocus->m_workspace : PHLWORKSPACE{});
        if (debugLogsEnabled() && m_state.pendingExitFocus) {
            if (const auto* pendingManaged = managedWindowFor(m_state.pendingExitFocus)) {
                std::ostringstream out;
                out << "[hymission] beginClose immediate target=" << debugWindowLabel(m_state.pendingExitFocus)
                    << " exitGlobal=" << rectToString(pendingManaged->exitGlobal)
                    << " preview=" << rectToString(currentPreviewRect(*pendingManaged));
                debugLog(out.str());
            }
        }
    }

    for (auto& managed : m_state.windows) {
        managed.stageTransitionStart.reset();
        for (const auto& [window, start] : stageStarts) {
            if (window != managed.window)
                continue;
            managed.stageTransitionStart = start;
            managed.stageTransitionStartProgress = fromVisual;
            managed.stageTransitionOpening = false;
            break;
        }
    }
    damageOwnedMonitors();
}

void OverviewController::handleSessionLock() {
    ++inputGeneration;
    m_consumedMouseButtons.clear();
    // Discard ownership without calling any gesture completion/commit path.
    m_gestureSession = {};
    m_scrollGestureSession = {};
    m_workspaceSwipeGesture = {};
    clearToggleSwitchSession();
    clearOverviewWorkspaceTransition();
    clearRelayoutProgressAnimation();
    m_restoreScrollingFollowFocusAfterScrollMouseMove = false;
    m_closeButtonPressLatched = false;
    m_groupLabelPressLatched = false;
    m_ignorePostCloseMouseMoveCount = 0;
    m_state.closeMode = CloseMode::Abort;
    m_state.pendingExitFocus.reset();
    clearPostCloseDispatcher();
    deactivate();
}

void OverviewController::deactivate() {
    clearStripWindowDragState();
    cancelAndClearTimer(m_stripRefreshTimer);
    stopSearchInput();
    setDamageTrackingOverride(false);
    releaseCloseCursorOverride();
    const auto monitor = m_state.ownerMonitor;
    const auto ownedMonitors = m_state.participatingMonitors;
    const auto fullscreenActiveOriginal = m_fullscreenActiveOriginal;
    const auto fullscreenStateActiveOriginal = m_fullscreenStateActiveOriginal;
    const auto* desiredFullscreenBackup = fullscreenBackupForWindow(m_state.pendingExitFocus);
    const auto originalFullscreenWindow = desiredFullscreenBackup ? desiredFullscreenBackup->originalFullscreenWindow : PHLWINDOW{};
    const auto originalFullscreenMode = desiredFullscreenBackup ? desiredFullscreenBackup->originalFullscreenMode : FSMODE_NONE;
    const auto desiredFocus = !sessionLocked() && m_state.closeMode != CloseMode::Abort && m_state.pendingExitFocus && m_state.pendingExitFocus->mapped() ? m_state.pendingExitFocus : PHLWINDOW{};
    const auto postCloseNativeAction = desiredFocus ? m_postCloseNativeAction : decltype(m_postCloseNativeAction){};
    const auto postCloseDispatcher = desiredFocus ? m_postCloseDispatcher : PostCloseDispatcher::None;
    const auto postCloseDispatcherArgs = desiredFocus ? m_postCloseDispatcherArgs : std::string{};
    const bool shouldDelayRestoreNativeAnimations = m_animationsEnabledOverridden && m_state.closeMode != CloseMode::Abort;
    const bool shouldPreserveExitFocus = desiredFocus && m_inputFollowMouseOverridden && m_inputFollowMouseBackup != 0;
    const bool preferGoalVisiblePoint = shouldPreserveExitFocus && shouldPreferGoalExitGeometry(desiredFocus);
    const auto focusMonitor = desiredFocus ? (previewMonitorForWindow(desiredFocus) ? previewMonitorForWindow(desiredFocus) : desiredFocus->m_monitor.lock()) : PHLMONITOR{};
    clearToggleSwitchSession();
    m_primaryButtonPressed = false;
    m_hoverSelectionAnchorValid = false;
    m_hoverSelectionRetargetBlockedUntil = {};
    m_hoverSelectionRetargetCandidateIndex.reset();
    m_hoverSelectionRetargetCandidateSince = {};
    m_hoverSelectionRetargetCandidatePrimed = false;
    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] deactivate monitor=" << (monitor ? monitor->m_name : "?");
        if (m_state.pendingExitFocus)
            out << " pendingExitFocus=" << debugWindowLabel(m_state.pendingExitFocus);
        else
            out << " pendingExitFocus=<null>";
        out << " closeMode=";
        switch (m_state.closeMode) {
            case CloseMode::Normal:
                out << "normal";
                break;
            case CloseMode::ActivateSelection:
                out << "activate";
                break;
            case CloseMode::Abort:
                out << "abort";
                break;
        }
        if (desiredFocus)
            out << " desiredFocus=" << debugWindowLabel(desiredFocus);
        else
            out << " desiredFocus=<null>";
        if (desiredFocus && desiredFocus->m_workspace)
            out << " desiredWorkspace=" << debugWorkspaceLabel(desiredFocus->m_workspace);
        else
            out << " desiredWorkspace=<null>";
        if (originalFullscreenWindow)
            out << " originalFullscreen=" << debugWindowLabel(originalFullscreenWindow) << " mode=" << static_cast<int>(originalFullscreenMode);
        else
            out << " originalFullscreen=<null>";
        out << " exitFullscreenReapplied=" << (m_state.exitFullscreenReapplied ? 1 : 0);
        out << " shouldPreserveFocus=" << (shouldPreserveExitFocus ? 1 : 0);
        out << " preferGoalVisiblePoint=" << (preferGoalVisiblePoint ? 1 : 0);
        if (desiredFocus) {
            out << " desiredLive=" << rectToString(liveGlobalRectForWindow(desiredFocus));
            out << " desiredGoal=" << rectToString(goalGlobalRectForWindow(desiredFocus));
        }
        const auto activeBefore = Desktop::focusState()->window();
        if (activeBefore)
            out << " activeBeforeDeactivate=" << debugWindowLabel(activeBefore);
        else
            out << " activeBeforeDeactivate=<null>";
        debugLog(out.str());
    }

    clearPostCloseForcedFocus();
    m_lastLayoutSelectedWindow.reset();
    m_lastLayoutHoveredWindow.reset();
    m_queuedOverviewSelectionTarget.reset();
    m_queuedOverviewSelectionSyncScrollingSpot = false;
    m_queuedOverviewLiveFocusTarget.reset();
    m_queuedOverviewLiveFocusSyncScrollingSpot = false;
    m_pendingLiveFocusWorkspaceChangeTarget.reset();
    m_pendingWorkspaceChange.reset();
    m_pendingWorkspaceChangeAction.reset();
    m_workspaceChangeHandlingScheduled = false;
    ++m_workspaceChangeHandlingGeneration;
    clearPendingStripWorkspaceChange();
    m_dropAnimation.reset();
    clearStripWindowDragState();
    clearPickLabelPrefixState();
    clearSpatialPickCache();
    clearHiddenStripLayerProxies();
    restoreOverviewRenderState();
    deactivateHooks();
    setFullscreenRenderOverride(false);
    restoreWorkspaceNameOverrides();
    setScrollingFollowFocusOverride(false);


    // Recommit after restoring native render/input hooks. The initial close
    // focus may have been refused or superseded during the closing animation.
    // Also fit the scrolling column again when the window is already focused;
    // in that case no focus event will repair a changed viewport for us.
    if (desiredFocus)
        commitOverviewExitFocus(desiredFocus);
    const auto visiblePoint = shouldPreserveExitFocus ? visiblePointForWindowOnMonitor(desiredFocus, focusMonitor, preferGoalVisiblePoint) : std::nullopt;
    const bool shouldWarpCursorForExitFocus = visiblePoint && desiredFocus != m_state.focusBeforeOpen;

    if (shouldPreserveExitFocus) {
        Input::mgr()->m_forcedFocus = desiredFocus;
        m_postCloseForcedFocus = desiredFocus;
        m_postCloseForcedFocusLatched = true;
        if (shouldWarpCursorForExitFocus) {
            if (debugLogsEnabled()) {
                std::ostringstream out;
                out << "[hymission] warp cursor to visible exit focus " << debugWindowLabel(desiredFocus) << " point=" << vectorToString(*visiblePoint);
                debugLog(out.str());
            }
            Pointer::mgr()->warpTo(*visiblePoint);
        }
    }

    if (!shouldPreserveExitFocus) {
        setInputFollowMouseOverride(false);
        m_restoreInputFollowMouseAfterPostClose = false;
    } else {
        m_restoreInputFollowMouseAfterPostClose = true;
    }
    if (desiredFocus && desiredFocus->m_workspace)
        emitWorkspaceActiveEvents(desiredFocus->m_workspace);
    if (!m_state.exitFullscreenReapplied && desiredFocus && desiredFocus == originalFullscreenWindow && originalFullscreenMode != FSMODE_NONE && desiredFocus->mapped()) {
        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] fullscreen restore check " << debugWindowLabel(desiredFocus) << " mode=" << static_cast<int>(originalFullscreenMode)
                << " internal=" << static_cast<int>(Fullscreen::controller()->getFullscreenModes(desiredFocus).internal) << " needsRestore=1";
            debugLog(out.str());
        }
        if (Fullscreen::controller()->getFullscreenModes(desiredFocus).internal != FSMODE_NONE)
            Fullscreen::controller()->setFullscreenMode(desiredFocus, FSMODE_NONE);
        Fullscreen::controller()->setFullscreenMode(desiredFocus, originalFullscreenMode);
    }
    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] deactivate result active=";
        const auto activeAfter = Desktop::focusState()->window();
        if (activeAfter)
            out << debugWindowLabel(activeAfter);
        else
            out << "<null>";
        switch (postCloseDispatcher) {
            case PostCloseDispatcher::None:
                out << " postCloseDispatcher=<none>";
                break;
            case PostCloseDispatcher::Fullscreen:
                out << " postCloseDispatcher=fullscreen";
                break;
            case PostCloseDispatcher::FullscreenState:
                out << " postCloseDispatcher=fullscreenstate";
                break;
        }
        debugLog(out.str());
    }
    clearPostCloseDispatcher();
    m_deactivatePending = false;
    m_deactivateScheduled = false;
    m_visibleStateRebuildScheduled = false;
    ++m_visibleStateRebuildGeneration;
    m_postOpenRefreshFrames = 0;
    clearPendingWindowGeometryRetry();
    clearOverviewWorkspaceTransition();
    m_workspaceSwipeGesture = {};
    m_stripSnapshotsDirty = false;
    m_stripSnapshotRefreshScheduled = false;
    m_state = {};
    StageController::finishOverview();
    for (const auto& ownedMonitor : ownedMonitors) {
        if (!ownedMonitor->enabled())
            continue;
        Monitor::Damage::monitor(ownedMonitor);
        ownedMonitor->scheduleFrame();
    }
    if (monitor && monitor->enabled()) {
        Monitor::Damage::monitor(monitor);
        monitor->scheduleFrame();
    }

    if (postCloseNativeAction)
        (void)postCloseNativeAction();

    switch (postCloseDispatcher) {
        case PostCloseDispatcher::Fullscreen:
            if (fullscreenActiveOriginal)
                fullscreenActiveOriginal(postCloseDispatcherArgs);
            break;
        case PostCloseDispatcher::FullscreenState:
            if (fullscreenStateActiveOriginal)
                fullscreenStateActiveOriginal(postCloseDispatcherArgs);
            break;
        case PostCloseDispatcher::None:
            break;
    }

    if (shouldDelayRestoreNativeAnimations)
        setAnimationsEnabledOverride(true, NATIVE_ANIMATION_DISABLE_DURATION);
    else
        setAnimationsEnabledOverride(false);
}

void OverviewController::scheduleDeactivate() {
    if (m_deactivateScheduled || !EventLoop::mgr())
        return;

    m_deactivateScheduled = true;
    const auto generation = inputGeneration;
    m_idleTasks.post([this, generation] {
        if (g_controller != this || sessionLocked() || generation != inputGeneration)
            return;

        m_deactivateScheduled = false;
        if (!m_deactivatePending || !isVisible())
            return;

        if (Render::GL::gl() && renderContext().m_data.pMonitor) {
            scheduleDeactivate();
            return;
        }

        if (debugLogsEnabled())
            debugLog("[hymission] deferred deactivate");
        deactivate();
    });
}

void OverviewController::damageOwnedMonitors() const {
    for (const auto& monitor : ownedMonitors()) {
        if (!monitor->enabled())
            continue;
        Monitor::Damage::monitor(monitor);
        monitor->scheduleFrame();
    }
}

void OverviewController::updateAnimation() {
    if (sessionLocked())
        return;

    if (m_state.phase == Phase::ClosingSettle) {
        const auto now = std::chrono::steady_clock::now();
        if (m_state.settleStart == std::chrono::steady_clock::time_point{}) {
            m_state.settleStart = now;
            if (debugLogsEnabled())
                debugLog("[hymission] close settle start");
        }

        if (m_state.deferredFullscreenWorkspaceClear || m_state.deferredHiddenFullscreenReapply) {
            bool appliedDeferredFullscreenMutation = false;

            if (m_state.deferredFullscreenWorkspaceClear) {
                m_state.deferredFullscreenWorkspaceClear = false;
                if (clearWorkspaceFullscreenForExitTarget(m_state.pendingExitFocus)) {
                    appliedDeferredFullscreenMutation = true;
                    if (debugLogsEnabled())
                        debugLog("[hymission] close settle applied deferred fullscreen clear");
                }
            }

            if (m_state.deferredHiddenFullscreenReapply) {
                m_state.deferredHiddenFullscreenReapply = false;
                const auto* pendingFullscreenBackup = fullscreenBackupForWindow(m_state.pendingExitFocus);
                const bool shouldReapplyOriginalFullscreen = m_state.pendingExitFocus && m_state.pendingExitFocus->mapped() && pendingFullscreenBackup &&
                    m_state.pendingExitFocus == pendingFullscreenBackup->originalFullscreenWindow && pendingFullscreenBackup->originalFullscreenMode != FSMODE_NONE;
                if (shouldReapplyOriginalFullscreen) {
                    if (debugLogsEnabled()) {
                        std::ostringstream out;
                        out << "[hymission] close settle apply deferred fullscreen reapply " << debugWindowLabel(m_state.pendingExitFocus) << " mode="
                            << static_cast<int>(pendingFullscreenBackup->originalFullscreenMode);
                        debugLog(out.str());
                    }
                    if (Fullscreen::controller()->getFullscreenModes(m_state.pendingExitFocus).internal != FSMODE_NONE)
                        Fullscreen::controller()->setFullscreenMode(m_state.pendingExitFocus, FSMODE_NONE);
                    Fullscreen::controller()->setFullscreenMode(m_state.pendingExitFocus, pendingFullscreenBackup->originalFullscreenMode);
                    m_state.exitFullscreenReapplied = true;
                    appliedDeferredFullscreenMutation = true;
                }
            }

            if (appliedDeferredFullscreenMutation) {
                m_state.settleHasSample = false;
                m_state.settleStableFrames = 0;
                damageOwnedMonitors();
                return;
            }
        }

        const bool preferGoalGeometry = shouldPreferGoalExitGeometry(m_state.pendingExitFocus);
        bool stable = m_state.settleHasSample;
        for (auto& managed : m_state.windows) {
            if (!managed.window || !managed.window->mapped()) {
                beginClose(CloseMode::Abort);
                return;
            }

            const Rect sampledGlobal = preferGoalGeometry ? goalGlobalRectForWindow(managed.window) : liveGlobalRectForWindow(managed.window);
            if (m_state.settleHasSample && !rectApproxEqual(managed.exitGlobal, sampledGlobal, CLOSE_SETTLE_EPSILON))
                stable = false;
            managed.exitGlobal = sampledGlobal;
        }

        if (debugLogsEnabled() && m_state.pendingExitFocus) {
            const auto* pendingManaged = managedWindowFor(m_state.pendingExitFocus);
            std::ostringstream out;
            out << "[hymission] close settle sample preferGoal=" << (preferGoalGeometry ? 1 : 0);
            if (pendingManaged) {
                const Rect sampledGlobal = preferGoalGeometry ? goalGlobalRectForWindow(m_state.pendingExitFocus) : liveGlobalRectForWindow(m_state.pendingExitFocus);
                out << " target=" << debugWindowLabel(m_state.pendingExitFocus)
                    << " storedExit=" << rectToString(pendingManaged->exitGlobal)
                    << " sampled=" << rectToString(sampledGlobal)
                    << " preview=" << rectToString(currentPreviewRect(*pendingManaged));
            }
            if (m_state.pendingExitFocus->m_workspace) {
                out << " pendingWorkspace=" << debugWorkspaceLabel(m_state.pendingExitFocus->m_workspace)
                    << " wsRender=" << vectorToString(m_state.pendingExitFocus->m_workspace->m_renderOffset->value())
                    << " wsGoal=" << vectorToString(m_state.pendingExitFocus->m_workspace->m_renderOffset->goal());
            }
            if (const auto monitor = m_state.pendingExitFocus->m_monitor.lock(); monitor)
                out << " activeWorkspaceOnMonitor=" << debugWorkspaceLabel(monitor->m_activeWorkspace);
            debugLog(out.str());
        }

        if (!m_state.settleHasSample) {
            m_state.settleHasSample = true;
            m_state.settleStableFrames = 0;
            return;
        }

        m_state.settleStableFrames = stable ? (m_state.settleStableFrames + 1) : 0;
        const double settleElapsedMs = std::chrono::duration<double, std::milli>(now - m_state.settleStart).count();
        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] close settle stable=" << (stable ? 1 : 0) << " frames=" << m_state.settleStableFrames << " elapsedMs=" << settleElapsedMs;
            debugLog(out.str());
        }

        if (m_state.settleStableFrames >= CLOSE_SETTLE_STABLE_FRAMES || settleElapsedMs >= CLOSE_SETTLE_TIMEOUT_MS) {
            applyOffscreenExitAnimationEndpoints(m_state, m_state.pendingExitFocus ? m_state.pendingExitFocus->m_workspace : PHLWORKSPACE{});
            m_state.phase = Phase::Closing;
            m_state.animationProgress = 0.0;
            m_state.animationFromVisual = clampUnit(m_state.animationFromVisual);
            m_state.animationToVisual = 0.0;
            m_state.animationStart = {};
            if (debugLogsEnabled()) {
                std::ostringstream out;
                out << "[hymission] close settle complete frames=" << m_state.settleStableFrames << " elapsedMs=" << settleElapsedMs;
                debugLog(out.str());
            }
        }
        return;
    }

    if (m_gestureSession.active)
        return;

    if (m_state.phase == Phase::Active && m_state.relayoutActive) {
        if (updateNativeRelayoutAnimation())
            return;

        const auto now = std::chrono::steady_clock::now();
        if (m_state.relayoutStart == std::chrono::steady_clock::time_point{}) {
            if (startNativeRelayoutAnimation())
                return;

            m_state.relayoutStart = now;
            m_state.relayoutProgress = 0.0;
            if (hoverRelayoutDurationMs() <= 0.0) {
                completeRelayoutAnimation("[hymission] relayout anim complete immediate");
                return;
            }
            if (debugLogsEnabled())
                debugLog("[hymission] relayout anim start");
            return;
        }

        const double durationMs = hoverRelayoutDurationMs();
        const auto elapsed = std::chrono::duration<double, std::milli>(now - m_state.relayoutStart).count();
        m_state.relayoutProgress = durationMs <= 0.0 ? 1.0 : clampUnit(elapsed / durationMs);
        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] relayout anim t=" << m_state.relayoutProgress << " durationMs=" << durationMs;
            debugLog(out.str());
        }

        if (m_state.relayoutProgress >= 1.0) {
            completeRelayoutAnimation("[hymission] relayout anim complete");
        }
        return;
    }

    if (!isAnimating())
        return;

    const auto now = std::chrono::steady_clock::now();
    if (m_state.animationStart == std::chrono::steady_clock::time_point{}) {
        m_state.animationStart = now;
        m_state.animationProgress = 0.0;
        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] anim start phase=" << (m_state.phase == Phase::Opening ? "opening" : "closing") << " visual=" << visualProgress();
            debugLog(out.str());
        }
        return;
    }

    const auto elapsed = std::chrono::duration<double, std::milli>(now - m_state.animationStart).count();
    const double duration = m_state.phase == Phase::Opening ? OPEN_DURATION_MS : CLOSE_DURATION_MS;

    m_state.animationProgress = clampUnit(elapsed / duration);
    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] anim phase=" << (m_state.phase == Phase::Opening ? "opening" : "closing") << " t=" << m_state.animationProgress
            << " visual=" << visualProgress();
        debugLog(out.str());
    }

    if (m_state.animationProgress < 1.0)
        return;

    if (m_state.phase == Phase::Opening) {
        m_state.phase = Phase::Active;
        m_state.animationProgress = 1.0;
        m_state.animationFromVisual = 1.0;
        m_state.animationToVisual = 1.0;
        m_postOpenRefreshFrames = std::max<std::size_t>(m_postOpenRefreshFrames, 3);
        if (debugLogsEnabled())
            debugLog("[hymission] anim opening complete");
        updateSelectedWindowLayout({});
        updateHoveredFromPointer(false, false, false, false, "begin-open");
        damageOwnedMonitors();
    } else if (m_state.phase == Phase::Closing) {
        m_state.animationProgress = 1.0;
        m_state.animationFromVisual = 0.0;
        m_state.animationToVisual = 0.0;
        if (!m_deactivatePending) {
            if (debugLogsEnabled())
                debugLog("[hymission] anim closing complete, queue deferred deactivate");
            StageController::prepareOverviewExit(m_state.participatingMonitors,
                m_state.pendingExitFocus ? m_state.pendingExitFocus->m_workspace : PHLWORKSPACE{});
            m_deactivatePending = true;
            scheduleDeactivate();
        }
    }
}

void OverviewController::updateHoveredFromPointer(bool syncSelection, bool syncRealFocus, bool syncScrollingSpot, bool allowSelectionRetarget, const char* source) {
    if (!isVisible())
        return;

    const Vector2D pointer = Input::mgr()->getMouseCoordsInternal();
    const bool draggingWindow = m_draggedWindowIndex.has_value();
    const auto previousHoveredStrip = m_state.hoveredStripIndex;
    const auto previousHovered = m_state.hoveredIndex;
    const auto previousSelected = m_state.selectedIndex;
    const auto previousFocus = m_state.focusDuringOverview;
    const auto now = std::chrono::steady_clock::now();

    m_state.hoveredStripIndex = hitTestStripTarget(pointer.x, pointer.y);
    m_state.hoveredCloseIndex = draggingWindow ? std::optional<std::size_t>{} : hitTestCloseButton(pointer.x, pointer.y);
    if (draggingWindow) {
        m_state.hoveredIndex.reset();
        if (!m_state.hoveredStripIndex && m_draggedWindowIndex)
            m_state.hoveredIndex = hitTestThumbnailDropTarget(pointer.x, pointer.y, *m_draggedWindowIndex);
    } else {
        m_state.hoveredIndex = m_state.hoveredStripIndex ? std::optional<std::size_t>{} : hitTestTarget(pointer.x, pointer.y);
    }

    if (draggingWindow) {
        const double nextScale = draggedPreviewTargetScaleForHover();
        if (std::abs(nextScale - m_draggedWindowTargetScale) > 0.0001) {
            m_draggedWindowScaleFrom = draggedPreviewScale();
            m_draggedWindowTargetScale = nextScale;
            m_draggedWindowStart = now;
        }
        if (m_dragDimStripIndex != m_state.hoveredStripIndex) {
            m_dragDimStripIndex = m_state.hoveredStripIndex;
            m_dragDimStart = m_dragDimStripIndex ? now : std::chrono::steady_clock::time_point{};
        }
    } else {
        m_dragDimStripIndex.reset();
        m_dragDimStart = {};
    }

    // Hold a cursor shape override while a close button is hovered: client
    // cursor requests cannot replace it, and clearing it lets Hyprland restore
    // the client's own cursor (shape, surface or hidden state).
    if (m_state.hoveredCloseIndex && !m_closeCursorOverride) {
        if (Pointer::Cursor::overrideController())
            Pointer::Cursor::overrideController()->setOverride("pointer", Pointer::Cursor::CURSOR_OVERRIDE_UNKNOWN);
        m_closeCursorOverride = true;
    } else if (!m_state.hoveredCloseIndex)
        releaseCloseCursorOverride();

    const bool wantsSelectionRetarget =
        !draggingWindow && syncSelection && m_state.hoveredIndex && focusFollowsMouseEnabled() && allowSelectionRetarget &&
        (!m_state.selectedIndex || *m_state.hoveredIndex != *m_state.selectedIndex);
    const bool immediateRetarget = wantsSelectionRetarget && syncRealFocus;
    const bool retargetBlockedByRelayout = expandSelectedWindowEnabled() && m_state.relayoutActive && !immediateRetarget;
    const bool retargetBlockedByCooldown = expandSelectedWindowEnabled() && now < m_hoverSelectionRetargetBlockedUntil && !immediateRetarget;
    bool retargetLocked = false;
    if (wantsSelectionRetarget && !immediateRetarget && !retargetBlockedByRelayout && !retargetBlockedByCooldown)
        retargetLocked = hoverSelectionRetargetLocked(pointer, m_state.hoveredIndex);

    const bool retargetBlocked = retargetBlockedByRelayout || retargetBlockedByCooldown || retargetLocked;
    const bool canRetargetSelection = wantsSelectionRetarget && !retargetBlocked;

    if (!wantsSelectionRetarget || immediateRetarget) {
        m_hoverSelectionRetargetCandidateIndex.reset();
        m_hoverSelectionRetargetCandidateSince = {};
        m_hoverSelectionRetargetCandidatePrimed = false;
    } else if (retargetBlocked) {
        m_hoverSelectionRetargetCandidateIndex = m_state.hoveredIndex;
        m_hoverSelectionRetargetCandidateSince = {};
        m_hoverSelectionRetargetCandidatePrimed = false;
    }

    if (immediateRetarget && m_state.hoveredIndex) {
        m_state.selectedIndex = m_state.hoveredIndex;
        const auto nextSelectedWindow = selectedWindow();
        if (nextSelectedWindow) {
            m_state.focusDuringOverview = nextSelectedWindow;
            queueSelectionRetargetDuringOverview(nextSelectedWindow, syncScrollingSpot, source);
            if (debugLogsEnabled()) {
                std::ostringstream out;
                out << "[hymission] hover retarget immediate queued pointer=" << pointer.x << ',' << pointer.y;
                out << " source=" << (source ? source : "?");
                out << " selected=" << *m_state.selectedIndex << ":" << debugWindowLabel(nextSelectedWindow);
                const auto activeWindow = Desktop::focusState()->window();
                if (activeWindow)
                    out << " active=" << debugWindowLabel(activeWindow);
                else
                    out << " active=<null>";
                debugLog(out.str());
            }
        }
    } else if (canRetargetSelection) {
        const bool candidateNeedsPriming = m_hoverSelectionRetargetCandidateIndex != m_state.hoveredIndex || !m_hoverSelectionRetargetCandidatePrimed ||
            m_hoverSelectionRetargetCandidateSince == std::chrono::steady_clock::time_point{};
        if (candidateNeedsPriming) {
            m_hoverSelectionRetargetCandidateIndex = m_state.hoveredIndex;
            m_hoverSelectionRetargetCandidateSince = now;
            m_hoverSelectionRetargetCandidatePrimed = true;
            if (debugLogsEnabled()) {
                std::ostringstream out;
                out << "[hymission] hover retarget dwell start pointer=" << pointer.x << ',' << pointer.y;
                out << " source=" << (source ? source : "?");
                out << " candidate=" << *m_state.hoveredIndex << ":" << debugWindowLabel(m_state.windows[*m_state.hoveredIndex].window);
                if (m_state.selectedIndex && *m_state.selectedIndex < m_state.windows.size())
                    out << " selected=" << *m_state.selectedIndex << ":" << debugWindowLabel(m_state.windows[*m_state.selectedIndex].window);
                else
                    out << " selected=<null>";
                out << " dwellMs=" << HOVER_SELECTION_RETARGET_DWELL.count();
                debugLog(out.str());
            }
        } else if (now - m_hoverSelectionRetargetCandidateSince >= HOVER_SELECTION_RETARGET_DWELL) {
            const bool selectionChanged = m_state.selectedIndex != m_state.hoveredIndex;
            m_state.selectedIndex = m_state.hoveredIndex;
            m_hoverSelectionRetargetCandidateIndex.reset();
            m_hoverSelectionRetargetCandidateSince = {};
            m_hoverSelectionRetargetCandidatePrimed = false;
            if (syncRealFocus)
                syncFocusDuringOverviewFromSelection(syncScrollingSpot, source);
            else
                m_state.focusDuringOverview = m_state.windows[*m_state.hoveredIndex].window;
            if (selectionChanged && !syncRealFocus)
                latchHoverSelectionAnchor(pointer);
        } else if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] hover retarget dwelling pointer=" << pointer.x << ',' << pointer.y;
            out << " source=" << (source ? source : "?");
            out << " candidate=" << *m_state.hoveredIndex << ":" << debugWindowLabel(m_state.windows[*m_state.hoveredIndex].window);
            if (m_state.selectedIndex && *m_state.selectedIndex < m_state.windows.size())
                out << " selected=" << *m_state.selectedIndex << ":" << debugWindowLabel(m_state.windows[*m_state.selectedIndex].window);
            else
                out << " selected=<null>";
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - m_hoverSelectionRetargetCandidateSince).count();
            out << " elapsedMs=" << elapsed;
            out << " dwellMs=" << HOVER_SELECTION_RETARGET_DWELL.count();
            debugLog(out.str());
        }
    } else if (retargetBlockedByCooldown && allowSelectionRetarget && debugLogsEnabled() && m_state.hoveredIndex && m_state.selectedIndex &&
               *m_state.hoveredIndex != *m_state.selectedIndex) {
        std::ostringstream out;
        out << "[hymission] hover retarget cooling down pointer=" << pointer.x << ',' << pointer.y;
        out << " source=" << (source ? source : "?");
        out << " hovered=" << *m_state.hoveredIndex << ":" << debugWindowLabel(m_state.windows[*m_state.hoveredIndex].window);
        out << " selected=" << *m_state.selectedIndex << ":" << debugWindowLabel(m_state.windows[*m_state.selectedIndex].window);
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(m_hoverSelectionRetargetBlockedUntil - now).count();
        out << " remainingMs=" << std::max<long long>(remaining, 0);
        debugLog(out.str());
    } else if (retargetBlockedByRelayout && allowSelectionRetarget && debugLogsEnabled() && m_state.hoveredIndex && m_state.selectedIndex &&
               *m_state.hoveredIndex != *m_state.selectedIndex) {
        std::ostringstream out;
        out << "[hymission] hover retarget deferred during relayout pointer=" << pointer.x << ',' << pointer.y;
        out << " source=" << (source ? source : "?");
        out << " hovered=" << *m_state.hoveredIndex << ":" << debugWindowLabel(m_state.windows[*m_state.hoveredIndex].window);
        out << " selected=" << *m_state.selectedIndex << ":" << debugWindowLabel(m_state.windows[*m_state.selectedIndex].window);
        out << " relayoutT=" << m_state.relayoutProgress;
        debugLog(out.str());
    } else if (retargetLocked && debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] hover retarget locked pointer=" << pointer.x << ',' << pointer.y
            << " source=" << (source ? source : "?")
            << " anchor=" << vectorToString(m_hoverSelectionAnchorPointer)
            << " threshold=" << HOVER_SELECTION_RETARGET_DISTANCE;
        if (m_state.hoveredIndex && *m_state.hoveredIndex < m_state.windows.size())
            out << " hovered=" << *m_state.hoveredIndex << ":" << debugWindowLabel(m_state.windows[*m_state.hoveredIndex].window);
        else
            out << " hovered=<null>";
        if (m_state.selectedIndex && *m_state.selectedIndex < m_state.windows.size())
            out << " selected=" << *m_state.selectedIndex << ":" << debugWindowLabel(m_state.windows[*m_state.selectedIndex].window);
        else
            out << " selected=<null>";
        debugLog(out.str());
    }

    if (previousHoveredStrip != m_state.hoveredStripIndex || previousHovered != m_state.hoveredIndex || previousSelected != m_state.selectedIndex ||
        previousFocus != m_state.focusDuringOverview) {
        if (!draggingWindow && (previousHovered != m_state.hoveredIndex || previousSelected != m_state.selectedIndex))
            updateSelectedWindowLayout({});
        if (draggingWindow && previousHoveredStrip != m_state.hoveredStripIndex) {
            m_stripSnapshotsDirty = true;
            scheduleWorkspaceStripSnapshotRefresh();
        }
        if (debugLogsEnabled()) {
            std::ostringstream out;
            out << "[hymission] hover pointer=" << pointer.x << ',' << pointer.y;
            out << " source=" << (source ? source : "?");
            if (m_state.hoveredStripIndex && *m_state.hoveredStripIndex < m_state.stripEntries.size()) {
                const auto& entry = m_state.stripEntries[*m_state.hoveredStripIndex];
                out << " strip=" << *m_state.hoveredStripIndex << ':' << entry.workspaceId;
                if (entry.workspace)
                    out << ':' << entry.workspace->displayName();
                else if (!entry.workspaceName.empty())
                    out << ':' << entry.workspaceName;
                if (entry.newWorkspaceSlot)
                    out << ":new";
            } else {
                out << " strip=<null>";
            }
            if (m_state.hoveredIndex && *m_state.hoveredIndex < m_state.windows.size())
                out << " hovered=" << *m_state.hoveredIndex << ":" << debugWindowLabel(m_state.windows[*m_state.hoveredIndex].window);
            else
                out << " hovered=<null>";
            if (m_state.selectedIndex && *m_state.selectedIndex < m_state.windows.size())
                out << " selected=" << *m_state.selectedIndex << ":" << debugWindowLabel(m_state.windows[*m_state.selectedIndex].window);
            else
                out << " selected=<null>";
            if (m_state.focusDuringOverview)
                out << " focusDuringOverview=" << debugWindowLabel(m_state.focusDuringOverview);
            else
                out << " focusDuringOverview=<null>";
            const auto activeWindow = Desktop::focusState()->window();
            if (activeWindow)
                out << " active=" << debugWindowLabel(activeWindow);
            else
                out << " active=<null>";
            debugLog(out.str());
        }
        damageOwnedMonitors();
    }
}

void OverviewController::rebuildVisibleState(PHLWINDOW preferredSelectedWindow, bool forceRelayout) {
    if (!isVisible() || !m_state.ownerMonitor || !m_state.ownerWorkspace)
        return;

    if (m_workspaceTransition.active)
        clearOverviewWorkspaceTransition();

    const auto monitor = m_state.ownerMonitor;
    const auto previousOwnerWorkspace = m_state.ownerWorkspace;
    const auto requestedScope = m_state.collectionPolicy.requestedScope;
    const auto previousPhase = m_state.phase;
    const auto previousAnimationProgress = m_state.animationProgress;
    const auto previousAnimationFromVisual = m_state.animationFromVisual;
    const auto previousAnimationToVisual = m_state.animationToVisual;
    const auto previousAnimationStart = m_state.animationStart;
    const auto previousSettleStableFrames = m_state.settleStableFrames;
    const auto previousSettleHasSample = m_state.settleHasSample;
    const auto previousSettleStart = m_state.settleStart;
    const auto previousRelayoutProgress = m_state.relayoutProgress;
    const bool previousRelayoutActive = m_state.relayoutActive;
    const auto previousRelayoutStart = m_state.relayoutStart;
    const auto previousFocusBeforeOpen = m_state.focusBeforeOpen;
    const auto previousPendingExitFocus = m_state.pendingExitFocus;
    const auto previousCloseMode = m_state.closeMode;
    const bool previousExitFullscreenReapplied = m_state.exitFullscreenReapplied;
    const auto previousFullscreenBackups = m_state.fullscreenBackups;
    const bool previousFullscreenOverrideActive = m_state.fullscreenOverrideActive;
    std::vector<std::pair<PHLWINDOW, Rect>> previousPreviewRects;
    previousPreviewRects.reserve(m_state.windows.size() + m_state.transientClosingWindows.size());
    for (const auto& window : m_state.windows)
        previousPreviewRects.emplace_back(window.window, m_dragSettlement && m_dragSettlement->window == window.window ? m_dragSettlement->preview : currentPreviewRect(window));
    for (const auto& window : m_state.transientClosingWindows)
        previousPreviewRects.emplace_back(window.window, m_dragSettlement && m_dragSettlement->window == window.window ? m_dragSettlement->preview : currentPreviewRect(window));

    const auto layoutSelectedWindow =
        expandSelectedWindowEnabled() ? (preferredSelectedWindow ? preferredSelectedWindow : (selectedWindow() ? selectedWindow() : Desktop::focusState()->window())) : PHLWINDOW{};
    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] rebuild request forceRelayout=" << (forceRelayout ? 1 : 0)
            << " preferredSelected=" << debugWindowLabel(preferredSelectedWindow)
            << " layoutSelected=" << debugWindowLabel(layoutSelectedWindow);
        if (const auto activeWindow = Desktop::focusState()->window(); activeWindow)
            out << " active=" << debugWindowLabel(activeWindow);
        else
            out << " active=<null>";
        debugLog(out.str());
    }
    State next = buildState(monitor, requestedScope, {}, m_searchActive, false, layoutSelectedWindow, &m_state);
    if (!m_searchActive && next.windows.empty() && next.stripEntries.empty()) {
        beginClose(CloseMode::Abort);
        return;
    }

    if (!m_state.collectionPolicy.onlyActiveWorkspace && previousOwnerWorkspace)
        next.ownerWorkspace = previousOwnerWorkspace;

    next.phase = previousPhase;
    next.animationProgress = previousAnimationProgress;
    next.animationFromVisual = previousAnimationFromVisual;
    next.animationToVisual = previousAnimationToVisual;
    next.animationStart = previousAnimationStart;
    next.settleStableFrames = previousSettleStableFrames;
    next.settleHasSample = previousSettleHasSample;
    next.settleStart = previousSettleStart;
    next.relayoutProgress = previousRelayoutProgress;
    next.relayoutActive = previousRelayoutActive;
    next.relayoutStart = previousRelayoutStart;
    next.focusBeforeOpen = previousFocusBeforeOpen;
    next.closeMode = previousCloseMode;
    next.exitFullscreenReapplied = previousExitFullscreenReapplied;
    next.fullscreenOverrideActive = previousFullscreenOverrideActive;
    for (auto& backup : next.fullscreenBackups) {
        const auto previousIt = std::find_if(previousFullscreenBackups.begin(), previousFullscreenBackups.end(),
                                             [&](const FullscreenWorkspaceBackup& previous) { return previous.workspace == backup.workspace; });
        if (previousIt == previousFullscreenBackups.end())
            continue;

        backup.hadFullscreenWindow = previousIt->hadFullscreenWindow;
        backup.fullscreenMode = previousIt->fullscreenMode;
        backup.originalFullscreenWindow = previousIt->originalFullscreenWindow;
        backup.originalFullscreenMode = previousIt->originalFullscreenMode;
    }

    auto previousRectForWindow = [&](const PHLWINDOW& window) -> Rect {
        const auto it = std::find_if(previousPreviewRects.begin(), previousPreviewRects.end(), [&](const auto& previous) { return previous.first == window; });
        return it != previousPreviewRects.end() ? it->second : liveGlobalRectForWindow(window);
    };

    const auto previousManagedForItem = [&](const ManagedWindow& candidate) -> const ManagedWindow* {
        const auto it = std::find_if(m_state.windows.begin(), m_state.windows.end(), [&](const ManagedWindow& managed) { return sameOverviewItem(managed, candidate); });
        return it == m_state.windows.end() ? nullptr : &*it;
    };

    if (previousPendingExitFocus && std::any_of(next.windows.begin(), next.windows.end(), [&](const ManagedWindow& managed) { return managed.window == previousPendingExitFocus; }))
        next.pendingExitFocus = previousPendingExitFocus;
    else
        next.pendingExitFocus = {};

    const bool sameWindowSet = next.windows.size() == m_state.windows.size() &&
        std::ranges::all_of(next.windows, [&](const ManagedWindow& managed) { return managed.window && previousManagedForItem(managed) != nullptr; });
    for (auto& window : next.windows) {
        if (const auto* previous = previousManagedForItem(window)) {
            window.stageOpeningGlobal = previous->stageOpeningGlobal;
            window.stageOpeningEndpoint = previous->stageOpeningEndpoint;
            window.stageClosingEndpoint = previous->stageClosingEndpoint;
            window.stageTransitionStart = previous->stageTransitionStart;
            window.stageTransitionStartProgress = previous->stageTransitionStartProgress;
            window.stageTransitionOpening = previous->stageTransitionOpening;
        }
    }
    const bool sameMonitorSet = next.participatingMonitors.size() == m_state.participatingMonitors.size() &&
        std::ranges::all_of(next.participatingMonitors, [&](const PHLMONITOR& monitor) { return containsHandle(m_state.participatingMonitors, monitor); });
    const bool sameRowGroups = sameWindowSet &&
        std::ranges::all_of(next.windows, [&](const ManagedWindow& managed) {
            const auto* previousManaged = previousManagedForItem(managed);
            return previousManaged && previousManaged->slot.rowGroup == managed.slot.rowGroup;
        });
    const bool sameTileLayouts = next.tileLayouts.size() == m_state.tileLayouts.size() &&
        std::ranges::all_of(next.tileLayouts, [&](const State::TileLayout& tile) {
            return std::ranges::any_of(m_state.tileLayouts, [&](const State::TileLayout& previous) {
                return tile.monitor == previous.monitor && tile.id == previous.id && tile.workspace == previous.workspace &&
                    rectApproxEqual(tile.content, previous.content, 0.001);
            });
        });
    const bool sameLayoutShape = sameWindowSet && sameMonitorSet && sameRowGroups && sameTileLayouts;
    const bool naturalGeometryRetained = next.engine == LayoutEngine::Natural && next.layoutSession.allRegionsRetained();
    const bool freezeExistingLayout = sameLayoutShape && next.engine == m_state.engine &&
        (next.engine == LayoutEngine::Natural ? naturalGeometryRetained : !forceRelayout);
    const bool selectionRelayoutForced = forceRelayout && expandSelectedWindowEnabled() && !freezeExistingLayout;

    bool shouldAnimateRelayout = false;
    if (freezeExistingLayout) {
        for (auto& window : next.windows) {
            const auto* previousManaged = previousManagedForItem(window);
            if (!previousManaged)
                continue;

            window.targetMonitor = previousManaged->targetMonitor;
            window.slot = previousManaged->slot;
            window.targetGlobal = previousManaged->targetGlobal;
            window.relayoutFromGlobal = naturalGeometryRetained ? previousManaged->relayoutFromGlobal : previousManaged->targetGlobal;
            window.exitGlobal = previousManaged->exitGlobal;
        }
    } else if (previousPhase == Phase::Active || selectionRelayoutForced) {
        for (auto& window : next.windows) {
            if (const auto* previousManaged = previousManagedForItem(window); previousManaged)
                window.exitGlobal = previousManaged->exitGlobal;

            const auto it = std::find_if(previousPreviewRects.begin(), previousPreviewRects.end(), [&](const auto& previous) { return previous.first == window.window; });
            if (it != previousPreviewRects.end())
                window.relayoutFromGlobal = it->second;
            else
                window.relayoutFromGlobal = window.naturalGlobal;

            if (!rectApproxEqual(window.relayoutFromGlobal, window.targetGlobal, 0.5))
                shouldAnimateRelayout = true;
        }
    }

    auto appendTransientClosingWindow = [&](const ManagedWindow& source) {
        if (!source.window || !source.window->mapped() || !isWindowFadingOut(source.window))
            return;
        if (std::any_of(next.windows.begin(), next.windows.end(), [&](const ManagedWindow& managed) { return managed.window == source.window; }))
            return;
        if (std::any_of(next.transientClosingWindows.begin(), next.transientClosingWindows.end(), [&](const ManagedWindow& managed) { return managed.window == source.window; }))
            return;

        const Rect previewRect = previousRectForWindow(source.window);
        next.transientClosingWindows.push_back({
            .window = source.window,
            .targetMonitor = source.targetMonitor,
            .title = source.title,
            .naturalGlobal = previewRect,
            .exitGlobal = previewRect,
            .relayoutFromGlobal = previewRect,
            .targetGlobal = previewRect,
            .slot = source.slot,
            .previewAlphaWithoutActive = source.previewAlphaWithoutActive,
            .isFloating = source.isFloating,
            .isPinned = source.isPinned,
            .isNiriFloatingOverlay = source.isNiriFloatingOverlay,
        });
    };

    for (const auto& window : m_state.windows)
        appendTransientClosingWindow(window);
    for (const auto& window : m_state.transientClosingWindows)
        appendTransientClosingWindow(window);

    if (freezeExistingLayout && naturalGeometryRetained) {
        // Keep the in-flight ripple and its common animation clock. A passive
        // native geometry notification must not cancel/restart a hover change.
    } else if (freezeExistingLayout) {
        next.relayoutActive = false;
        next.relayoutProgress = 1.0;
        next.relayoutStart = {};
    } else if (shouldAnimateRelayout) {
        next.relayoutActive = true;
        next.relayoutProgress = 0.0;
        next.relayoutStart = {};
    } else {
        next.relayoutActive = false;
        next.relayoutProgress = 1.0;
        next.relayoutStart = {};
        for (auto& window : next.windows)
            window.relayoutFromGlobal = window.targetGlobal;
    }

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] rebuild overview state windows=" << next.windows.size() << " phase=";
        switch (next.phase) {
            case Phase::Inactive:
                out << "inactive";
                break;
            case Phase::Opening:
                out << "opening";
                break;
            case Phase::Active:
                out << "active";
                break;
            case Phase::ClosingSettle:
                out << "closing-settle";
                break;
            case Phase::Closing:
                out << "closing";
                break;
        }
        out << " relayout=" << (shouldAnimateRelayout ? 1 : 0);
        out << " frozenLayout=" << (freezeExistingLayout ? 1 : 0);
        out << " sameRowGroups=" << (sameRowGroups ? 1 : 0);
        out << " forcedSelectionRelayout=" << (selectionRelayoutForced ? 1 : 0);
        debugLog(out.str());
        if (forceRelayout || selectionRelayoutForced) {
            logOverviewLayoutState("rebuild-before", m_state);
            logOverviewLayoutState("rebuild-next", next);
        }
    }

    clearStripWindowDragState();
    carryOverWorkspaceStripSnapshots(next, m_state);
    restoreOverviewRenderState();
    m_state = std::move(next);
    sendSearchResultCount();
    if (!freezeExistingLayout || !naturalGeometryRetained)
        clearRelayoutProgressAnimation();
    armOverviewRenderState(m_state);
    applyWorkspaceNameOverrides(m_state);
    syncHiddenStripLayerProxies();
    refreshWorkspaceStripSnapshots();
    if (selectionRelayoutForced) {
        m_state.hoveredIndex = m_state.selectedIndex;
    } else {
        updateHoveredFromPointer(false, false, false, false, forceRelayout ? "rebuild-forced" : "rebuild-passive");
    }
    if (!selectionRelayoutForced && m_state.phase == Phase::Active && (!sameWindowSet || !sameMonitorSet))
        updateSelectedWindowLayout({});
    if (debugLogsEnabled() && (forceRelayout || selectionRelayoutForced))
        logOverviewLayoutState("rebuild-after-hover-refresh", m_state);
    damageOwnedMonitors();
}

void OverviewController::moveSelection(Direction direction) {
    if (m_state.windows.empty())
        return;

    if (!m_state.selectedIndex) {
        m_state.selectedIndex = 0;
        syncFocusDuringOverviewFromSelection(true, "keyboard-init");
        damageOwnedMonitors();
        return;
    }

    if (const auto next = chooseDirectionalNeighbor(targetRects(), *m_state.selectedIndex, direction)) {
        if (*next == *m_state.selectedIndex)
            return;
        m_state.selectedIndex = *next;
        syncFocusDuringOverviewFromSelection(true, "keyboard-nav");
        damageOwnedMonitors();
    }
}

bool OverviewController::moveSelectionCircular(int step, const char* source) {
    if (m_state.windows.size() < 2)
        return false;

    if (!m_state.selectedIndex || *m_state.selectedIndex >= m_state.windows.size())
        m_state.selectedIndex = 0;

    const auto next = chooseCyclicIndex(m_state.windows.size(), *m_state.selectedIndex, step);
    if (!next || *next == *m_state.selectedIndex)
        return false;

    m_state.selectedIndex = *next;
    syncFocusDuringOverviewFromSelection(true, source);
    damageOwnedMonitors();
    return true;
}

void OverviewController::activateSelection() {
    if (!m_state.selectedIndex || *m_state.selectedIndex >= m_state.windows.size())
        return;

    beginClose(CloseMode::ActivateSelection);
}

void OverviewController::resolvePickSelection(std::size_t orderIndex) {
    const auto order = pickOrderForCurrentState();
    if (orderIndex >= order.size() || order[orderIndex] >= m_state.windows.size())
        return; // no window at that pick order; the key is still swallowed by the caller

    resolvePickWindow(order[orderIndex], "keyboard-pick");
}

void OverviewController::resolvePickWindow(std::size_t windowIndex, const char* source) {
    if (windowIndex >= m_state.windows.size())
        return;

    clearPickLabelPrefixState();
    m_state.selectedIndex = windowIndex;
    syncFocusDuringOverviewFromSelection(true, source);
    if (pickLabelsDirectActivateEnabled())
        activateSelection();
    else
        damageOwnedMonitors();
}

void OverviewController::armPickLabelPrefixTimeout() {
    armOrRescheduleTimer(m_pickLetterPrefixTimer, PICK_LABEL_PREFIX_TIMEOUT, [this](SP<EventLoop::CEventLoopTimer>, void*) {
        m_pendingPickLetterGroup.reset();
        m_pendingSpatialPickKeyIndex.reset();
    });
}

void OverviewController::clearPickLabelPrefixState() {
    m_pendingPickLetterGroup.reset();
    m_pendingSpatialPickKeyIndex.reset();
    cancelAndClearTimer(m_pickLetterPrefixTimer);
}

bool OverviewController::pickLabelsInteractionAllowed() const {
    if (!pickLabelsEnabled() || m_state.windows.size() < 2 || m_state.phase != Phase::Active)
        return false;

    return !m_draggedWindowIndex && !m_pressedWindowIndex && !m_pressedStripIndex;
}

bool OverviewController::handlePickLabelKey(xkb_keysym_t keysym, uint32_t physicalKeycode) {
    if (!pickLabelsInteractionAllowed()) {
        clearPickLabelPrefixState();
        return false;
    }

    if (pickLabelsMode() == PickLabelsMode::Spatial) {
        m_pendingPickLetterGroup.reset();
        const auto label = spatialPickLabelForPhysicalKeycode(physicalKeycode);
        if (!label) {
            clearPickLabelPrefixState();
            return false;
        }

        const auto keyIndex = spatialPickKeyIndex(*label);
        return keyIndex && handleSpatialPickLabelKey(*keyIndex);
    }

    m_pendingSpatialPickKeyIndex.reset();
    return handleSequentialPickLabelKey(keysym);
}

bool OverviewController::handleSequentialPickLabelKey(xkb_keysym_t keysym) {

    std::optional<int> digit;
    if (keysym >= XKB_KEY_1 && keysym <= XKB_KEY_9)
        digit = static_cast<int>(keysym - XKB_KEY_0);
    else if (keysym >= XKB_KEY_KP_1 && keysym <= XKB_KEY_KP_9)
        digit = static_cast<int>(keysym - XKB_KEY_KP_0);

    std::optional<int> letter;
    if (keysym >= XKB_KEY_a && keysym <= XKB_KEY_z)
        letter = static_cast<int>(keysym - XKB_KEY_a);
    else if (keysym >= XKB_KEY_A && keysym <= XKB_KEY_Z)
        letter = static_cast<int>(keysym - XKB_KEY_A);

    if (m_pendingPickLetterGroup) {
        const int group = *m_pendingPickLetterGroup;
        clearPickLabelPrefixState();
        if (!digit)
            return false; // an invalid completion cancels the prefix but leaves the key itself unhandled
        resolvePickSelection(computePickOrderIndex(*digit, group));
        return true;
    }

    if (digit) {
        resolvePickSelection(computePickOrderIndex(*digit, std::nullopt));
        return true;
    }

    if (letter) {
        if (!pickLetterGroupAvailable(m_state.windows.size(), *letter))
            return false;

        m_pendingPickLetterGroup = *letter;
        armPickLabelPrefixTimeout();
        return true;
    }

    return false;
}

bool OverviewController::handleSpatialPickLabelKey(std::size_t keyIndex) {
    const auto& map = spatialPickMapForCurrentState();

    if (m_pendingSpatialPickKeyIndex) {
        const std::size_t primaryKeyIndex = *m_pendingSpatialPickKeyIndex;
        clearPickLabelPrefixState();

        if (const auto windowIndex = resolveSpatialPickChord(map, primaryKeyIndex, keyIndex)) {
            resolvePickWindow(*windowIndex, "keyboard-pick-spatial");
            return true;
        }
        // An invalid completion becomes a fresh primary key below.
    }

    const std::size_t routeCount = spatialPickRouteCount(map, keyIndex);

    if (routeCount > 1) {
        m_pendingSpatialPickKeyIndex = keyIndex;
        armPickLabelPrefixTimeout();
        return true;
    }

    if (const auto windowIndex = resolveSpatialPickPrimary(map, keyIndex)) {
        resolvePickWindow(*windowIndex, "keyboard-pick-spatial");
        return true;
    }

    return false;
}

void OverviewController::clearStripWindowDragState() {
    if (auto* tiles=TilesController::get()) tiles->release(TilesController::Owner::OverviewDrag);
    m_pressedStripIndex.reset();
    m_pressedWindowIndex.reset();
    m_draggedWindowIndex.reset();
    if (m_groupDragSession && m_groupDragSession->injectedCollapsedMembers)
        std::erase_if(m_state.windows, [](const ManagedWindow& managed) { return managed.dragOnly; });
    m_groupDragSession.reset();
    m_dragSettlement.reset();
    m_draggedWindowFramebuffer.reset();
    m_draggedWindowTexture.reset();
    m_draggedWindowCompositeCapture = false;
    m_dragDimStripIndex.reset();
    m_dragDimStart = {};
    m_pressedWindowPointer = {};
    m_draggedWindowPointerOffset = {};
    m_draggedWindowRenderFrameWindow.reset();
    m_draggedWindowRenderFrameRect.reset();
    m_draggedWindowScaleFrom = 1.0;
    m_draggedWindowTargetScale = DRAG_PREVIEW_SCALE;
    m_draggedWindowStart = {};
    m_groupLabelPressLatched = false;
}

void OverviewController::activateStripTarget(std::size_t index) {
    // Force-all keeps the strip as a drag target without switching workspaces on click.
    if (m_state.collectionPolicy.requestedScope == ScopeOverride::ForceAll && (index>=m_state.stripEntries.size() || !m_state.stripEntries[index].tileId))
        return;

    if (index >= m_state.stripEntries.size())
        return;

    clearStripWindowDragState();

    const auto& entry = m_state.stripEntries[index];
    if (!entry.monitor || entry.workspaceId == WORKSPACE_INVALID)
        return;

    auto targetWorkspace = entry.workspace ? entry.workspace : workspaceForKey(entry.workspaceId);
    if (entry.tileId && TilesController::get()) {
        const auto monitor=entry.monitor; const auto id=entry.tileId; const auto key=entry.workspaceId;
        if (!targetWorkspace) targetWorkspace=createWorkspaceForKey(key,monitor->m_id);
        if (targetWorkspace && TilesController::get()->activate(monitor,id,targetWorkspace)) {
            if (isVisible() && m_state.phase==Phase::Active) rebuildVisibleState({},true);
            damageOwnedMonitors();
        }
        return;
    }
    if (targetWorkspace && (targetWorkspace->type() == Workspace::eWorkspaceType::SPECIAL))
        return;

    if (targetWorkspace && entry.monitor->m_activeWorkspace == targetWorkspace) {
        m_state.hoveredStripIndex = index;
        damageOwnedMonitors();
        return;
    }

    const std::string targetName = entry.workspaceName.empty() ? std::to_string(entry.workspaceId) : entry.workspaceName;
    const bool        syntheticTarget = !targetWorkspace && (entry.syntheticEmpty || entry.newWorkspaceSlot);

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] activate strip target monitor=" << entry.monitor->m_name;
        if (targetWorkspace)
            out << " workspace=" << debugWorkspaceLabel(targetWorkspace);
        else
            out << " workspace=<synthetic:" << entry.workspaceId << '>';
        out << " phase=" << static_cast<int>(m_state.phase)
            << " synthetic=" << (entry.syntheticEmpty ? 1 : 0) << " new=" << (entry.newWorkspaceSlot ? 1 : 0);
        debugLog(out.str());
    }

    if (!beginOverviewWorkspaceTransition(entry.monitor, entry.workspaceId, targetName, targetWorkspace, syntheticTarget, WorkspaceTransitionMode::TimedCommit)) {
        if (debugLogsEnabled())
            debugLog("[hymission] strip target transition begin failed");
        damageOwnedMonitors();
    }
}

void OverviewController::notify(const std::string& message, const CHyprColor& color, float durationMs) const {
    HyprlandAPI::addNotification(m_handle, message, color, durationMs);
}

void OverviewController::warnAboutVimLabels() {
    if (!vimKeysEnabled()) {
        m_vimLabelsWarned = false;
        return;
    }
    clearPickLabelPrefixState();
    if (m_vimLabelsWarned)
        return;
    m_vimLabelsWarned = true;
    notify("[hymission] vim_keys is enabled: pick labels are forcibly disabled; press / to search",
           CHyprColor(1.0, 0.7, 0.2, 1.0), 8000);
}

void OverviewController::warnAboutDeprecatedExpansionConfig() {
    if (m_deprecatedExpansionConfigWarned || !Config::mgr())
        return;

    const auto legacy = Config::mgr()->getConfigValue("plugin:hymission:expand_selected_window");
    if (!legacy.setByUser || !*legacy.setByUser)
        return;

    m_deprecatedExpansionConfigWarned = true;
    notify("[hymission] expand_selected_window is ignored; use selected_expand_scale and hover_expand_scale",
           CHyprColor(1.0, 0.7, 0.2, 1.0), 8000);
}

void OverviewController::debugLog(const std::string& message) const {
    if (!debugLogsEnabled())
        return;

    if (Log::logger())
        LOG(Log::DEBUG, escapeLogControls(message));

    appendPrivateDebugLog(message);
}

void OverviewController::debugSurfaceLog(const std::string& message) const {
    if (!debugSurfaceLogsEnabled())
        return;

    if (Log::logger())
        LOG(Log::DEBUG, escapeLogControls(message));

    appendPrivateDebugLog(message);
}

std::string OverviewController::debugWorkspaceLabel(const PHLWORKSPACE& workspace) const {
    if (!workspace)
        return "<null-workspace>";

    std::ostringstream out;
    out << workspaceKey(workspace) << ':' << workspace->displayName();
    if ((workspace->type() == Workspace::eWorkspaceType::SPECIAL))
        out << " special";
    if (const auto monitor = workspace->m_monitor.lock())
        out << "@" << monitor->m_name;
    else
        out << "@<no-monitor>";
    return out.str();
}

std::string OverviewController::overviewWindowAddress(const PHLWINDOW& window) const {
    if (!window)
        return {};

    std::ostringstream out;
    out << "0x" << std::hex << reinterpret_cast<uintptr_t>(window.get());
    return out.str();
}

std::string OverviewController::debugWindowLabel(const PHLWINDOW& window) const {
    if (!window)
        return "<null-window>";

    std::ostringstream out;
    out << window->metadata().appID() << "::" << window->metadata().title() << '@' << std::hex << reinterpret_cast<uintptr_t>(window.get()) << std::dec
        << (window->backend().isX11() ? " x11" : " wayland");
    return out.str();
}

void OverviewController::latchHoverSelectionAnchor(const Vector2D& pointer) {
    m_hoverSelectionAnchorPointer = pointer;
    m_hoverSelectionAnchorValid = true;
}

bool OverviewController::hoverSelectionRetargetLocked(const Vector2D& pointer, const std::optional<std::size_t>& hoveredIndex) const {
    if (!expandSelectedWindowEnabled() || !m_hoverSelectionAnchorValid || !m_state.selectedIndex || !hoveredIndex || *hoveredIndex == *m_state.selectedIndex)
        return false;

    const double distance = std::hypot(pointer.x - m_hoverSelectionAnchorPointer.x, pointer.y - m_hoverSelectionAnchorPointer.y);
    return distance < HOVER_SELECTION_RETARGET_DISTANCE;
}

void OverviewController::logOverviewLayoutState(const char* context, const State& state) const {
    if (!debugLogsEnabled())
        return;

    std::ostringstream summary;
    summary << "[hymission] layout dump context=" << (context ? context : "?") << " phase=";
    switch (state.phase) {
        case Phase::Inactive:
            summary << "inactive";
            break;
        case Phase::Opening:
            summary << "opening";
            break;
        case Phase::Active:
            summary << "active";
            break;
        case Phase::ClosingSettle:
            summary << "closing-settle";
            break;
        case Phase::Closing:
            summary << "closing";
            break;
    }
    summary << " ownerMonitor=" << (state.ownerMonitor ? state.ownerMonitor->m_name : "?")
            << " ownerWorkspace=" << debugWorkspaceLabel(state.ownerWorkspace)
            << " windows=" << state.windows.size();
    if (state.selectedIndex && *state.selectedIndex < state.windows.size())
        summary << " selected=" << *state.selectedIndex << ":" << debugWindowLabel(state.windows[*state.selectedIndex].window);
    else
        summary << " selected=<null>";
    if (state.hoveredIndex && *state.hoveredIndex < state.windows.size())
        summary << " hovered=" << *state.hoveredIndex << ":" << debugWindowLabel(state.windows[*state.hoveredIndex].window);
    else
        summary << " hovered=<null>";
    if (state.focusDuringOverview)
        summary << " focusDuringOverview=" << debugWindowLabel(state.focusDuringOverview);
    else
        summary << " focusDuringOverview=<null>";
    debugLog(summary.str());

    if (state.windows.empty())
        return;

    std::ostringstream stateOrder;
    stateOrder << "[hymission] layout dump state-order context=" << (context ? context : "?");
    for (std::size_t index = 0; index < state.windows.size(); ++index) {
        const auto& managed = state.windows[index];
        stateOrder << " | #" << index << ' ' << debugWindowLabel(managed.window);
        if (managed.window && managed.window->m_workspace)
            stateOrder << " ws=" << debugWorkspaceLabel(managed.window->m_workspace);
        stateOrder << " mon=" << (managed.targetMonitor ? managed.targetMonitor->m_name : "?")
                   << " slot=" << rectToString(managed.slot.target)
                   << " target=" << rectToString(managed.targetGlobal);
    }
    debugLog(stateOrder.str());

    std::vector<std::size_t> visualOrder(state.windows.size());
    std::iota(visualOrder.begin(), visualOrder.end(), 0);
    std::stable_sort(visualOrder.begin(), visualOrder.end(), [&](std::size_t lhs, std::size_t rhs) {
        const auto& left = state.windows[lhs];
        const auto& right = state.windows[rhs];
        const auto leftMonitorId = left.targetMonitor ? left.targetMonitor->m_id : MONITOR_INVALID;
        const auto rightMonitorId = right.targetMonitor ? right.targetMonitor->m_id : MONITOR_INVALID;
        if (leftMonitorId != rightMonitorId)
            return leftMonitorId < rightMonitorId;
        if (std::abs(left.targetGlobal.y - right.targetGlobal.y) > 0.5)
            return left.targetGlobal.y < right.targetGlobal.y;
        if (std::abs(left.targetGlobal.x - right.targetGlobal.x) > 0.5)
            return left.targetGlobal.x < right.targetGlobal.x;
        return lhs < rhs;
    });

    std::ostringstream visual;
    visual << "[hymission] layout dump visual-order context=" << (context ? context : "?");
    for (std::size_t visualIndex = 0; visualIndex < visualOrder.size(); ++visualIndex) {
        const auto stateIndex = visualOrder[visualIndex];
        const auto& managed = state.windows[stateIndex];
        visual << " | @" << visualIndex << " #" << stateIndex << ' ' << debugWindowLabel(managed.window)
               << " target=" << rectToString(managed.targetGlobal);
    }
    debugLog(visual.str());
}

void OverviewController::logScrollingWorkspaceSpotState(const char* context, const PHLWORKSPACE& workspace, const PHLWINDOW& focusWindow) const {
    if (!debugLogsEnabled() || !workspace)
        return;

    auto* scrolling = scrollingAlgorithmForWorkspace(workspace);
    if (!scrolling || !scrolling->m_scrollingData || !scrolling->m_scrollingData->controller) {
        std::ostringstream out;
        out << "[hymission] scrolling spot dump context=" << (context ? context : "?")
            << " workspace=" << debugWorkspaceLabel(workspace) << " unavailable=1";
        debugLog(out.str());
        return;
    }

    const auto& data = scrolling->m_scrollingData;
    std::ostringstream summary;
    summary << "[hymission] scrolling spot dump context=" << (context ? context : "?")
            << " workspace=" << debugWorkspaceLabel(workspace)
            << " visible=" << (workspace->visible() ? 1 : 0)
            << " columns=" << data->columns.size()
            << " offset=" << data->controller->getOffset();
    if (data->lockedCameraOffset)
        summary << " lockedOffset=" << *data->lockedCameraOffset;
    else
        summary << " lockedOffset=<null>";
    if (focusWindow)
        summary << " focus=" << debugWindowLabel(focusWindow);
    const auto activeWindow = Desktop::focusState()->window();
    if (activeWindow)
        summary << " active=" << debugWindowLabel(activeWindow);
    else
        summary << " active=<null>";
    debugLog(summary.str());

    std::ostringstream columns;
    columns << "[hymission] scrolling spot columns context=" << (context ? context : "?");
    for (std::size_t columnIndex = 0; columnIndex < data->columns.size(); ++columnIndex) {
        const auto& column = data->columns[columnIndex];
        if (!column) {
            columns << " | col#" << columnIndex << " <null-column>";
            continue;
        }

        const auto lastFocusedTarget = column->lastFocusedTarget.lock();
        columns << " | col#" << columnIndex << " width=" << column->getColumnWidth() << " targets=" << column->targetDatas.size();
        if (lastFocusedTarget) {
            const auto lastTarget = lastFocusedTarget->target.lock();
            columns << " lastFocused=" << debugWindowLabel(lastTarget ? lastTarget->window() : PHLWINDOW{});
        } else {
            columns << " lastFocused=<null>";
        }

        for (std::size_t targetIndex = 0; targetIndex < column->targetDatas.size(); ++targetIndex) {
            const auto& targetData = column->targetDatas[targetIndex];
            const auto target = targetData ? targetData->target.lock() : SP<Layout::ITarget>{};
            const auto window = target ? target->window() : PHLWINDOW{};

            columns << " [" << targetIndex << ']';
            if (targetData && targetData == lastFocusedTarget)
                columns << '*';
            if (window == focusWindow)
                columns << '!';
            columns << debugWindowLabel(window);
            if (target)
                columns << " pos=" << boxToString(target->position());
            if (targetData)
                columns << " layout=" << boxToString(targetData->layoutBox);
        }
    }
    debugLog(columns.str());
}

bool OverviewController::workspaceStripEntriesMatchForSnapshot(const WorkspaceStripEntry& lhs, const WorkspaceStripEntry& rhs) const {
    const auto lhsMonitorId = lhs.monitor ? lhs.monitor->m_id : MONITOR_INVALID;
    const auto rhsMonitorId = rhs.monitor ? rhs.monitor->m_id : MONITOR_INVALID;
    if (lhsMonitorId != rhsMonitorId || lhs.tileId!=rhs.tileId)
        return false;

    if (lhs.newWorkspaceSlot != rhs.newWorkspaceSlot)
        return false;

    if (lhs.workspaceId != rhs.workspaceId)
        return false;

    if (lhs.newWorkspaceSlot)
        return lhs.workspaceId == rhs.workspaceId;

    if (lhs.workspace && rhs.workspace)
        return lhs.workspace == rhs.workspace;

    return true;
}

void OverviewController::carryOverWorkspaceStripSnapshots(State& next, const State& previous) const {
    if (next.stripEntries.empty() || previous.stripEntries.empty())
        return;

    // Keep the previous strip textures alive until the async refresh repaints
    // the new state. Otherwise workspace commits briefly render only the card
    // background because the replacement snapshot is deferred to doLater().
    for (auto& nextEntry : next.stripEntries) {
        if (nextEntry.snapshot || nextEntry.newWorkspaceSlot)
            continue;

        const auto previousIt = std::find_if(previous.stripEntries.begin(), previous.stripEntries.end(), [&](const WorkspaceStripEntry& previousEntry) {
            return previousEntry.snapshot && workspaceStripEntriesMatchForSnapshot(nextEntry, previousEntry);
        });
        if (previousIt == previous.stripEntries.end())
            continue;

        nextEntry.snapshot = previousIt->snapshot;
    }
}

void OverviewController::renderBackdrop() const {
    const double     progress = visualProgress();
    const bool       blur = backdropBlurEnabled();
    const CHyprColor color = colorWithAlphaMultiplier(backdropColor(), progress);
    if (color.a <= 0.0 && !blur)
        return;

    const auto monitor = renderContext().m_data.pMonitor.lock();
    if (!monitor)
        return;

    CRectPassElement::SRectData data;
    data.box = CBox(
        0.0,
        0.0,
        monitor->m_transformedSize.x,
        monitor->m_transformedSize.y);
    data.color = color;
    data.blur = blur;
    data.blurA = static_cast<float>(std::clamp(progress, 0.0, 1.0));
    renderContext().m_pass.add(makeUnique<CRectPassElement>(data));
}

void OverviewController::renderSelectionChrome() const {
    const double progress = visualProgress();
    if (progress <= 0.0 || m_draggedWindowIndex)
        return;

    const auto renderMonitor = renderContext().m_data.pMonitor.lock();
    if (!renderMonitor)
        return;

    const bool showFocusIndicator = showFocusIndicatorEnabled();
    const bool isThumbnail = m_state.engine == LayoutEngine::Thumbnail;

    const auto thumbnailGroupRect = [&](std::size_t rowGroup) -> Rect {
        Rect g{};
        bool first = true;
        for (const auto& w : m_state.windows) {
            if (w.targetMonitor != renderMonitor || w.slot.rowGroup != rowGroup)
                continue;
            const Rect r = currentPreviewRect(w);
            if (first) {
                g = r;
                first = false;
            } else {
                const double oldRight = g.x + g.width;
                const double oldBottom = g.y + g.height;
                g.x = std::min(g.x, r.x);
                g.y = std::min(g.y, r.y);
                g.width = std::max(oldRight, r.x + r.width) - g.x;
                g.height = std::max(oldBottom, r.y + r.height) - g.y;
            }
        }
        return g;
    };

    if (showFocusIndicator && m_state.hoveredIndex && *m_state.hoveredIndex < m_state.windows.size() &&
        m_state.windows[*m_state.hoveredIndex].targetMonitor == renderMonitor) {
        if (isThumbnail) {
            const Rect groupRect = thumbnailGroupRect(m_state.windows[*m_state.hoveredIndex].slot.rowGroup);
            if (groupRect.width > 0 && groupRect.height > 0)
                renderOutline(groupRect, colorWithAlphaMultiplier(focusHoverColor(), progress), focusHoverThickness());
        } else {
            renderPreviewOutline(m_state.windows[*m_state.hoveredIndex].window, currentPreviewRect(m_state.windows[*m_state.hoveredIndex]), colorWithAlphaMultiplier(focusHoverColor(), progress), focusHoverThickness());
        }
    }

    if (showFocusIndicator && m_state.selectedIndex && *m_state.selectedIndex < m_state.windows.size() &&
        m_state.windows[*m_state.selectedIndex].targetMonitor == renderMonitor) {
        if (isThumbnail) {
            const Rect groupRect = thumbnailGroupRect(m_state.windows[*m_state.selectedIndex].slot.rowGroup);
            if (groupRect.width > 0 && groupRect.height > 0)
                renderOutline(groupRect, colorWithAlphaMultiplier(focusSelectedColor(), progress), focusSelectedThickness());
        } else {
            const auto& window = m_state.windows[*m_state.selectedIndex];
            const Rect  rectGlobal = currentPreviewRect(window);
            const Rect  rect = rectToMonitorRenderLocal(rectGlobal, renderMonitor);
            renderPreviewOutline(window.window, rectGlobal, colorWithAlphaMultiplier(focusSelectedColor(), progress), focusSelectedThickness());
            auto texture =
                Render::renderer()->renderText(window.title, colorWithAlphaMultiplier(focusTitleColor(), progress), scaleFontSizeForRender(renderMonitor, 16), false, "",
                                            static_cast<int>(rect.width));
            if (texture) {
                const Rect titleRect =
                    makeRect(rect.x, std::max(scaleLengthForRender(renderMonitor, 8.0), rect.y - texture->m_size.y - scaleLengthForRender(renderMonitor, TITLE_PADDING)),
                             texture->m_size.x, texture->m_size.y);
                Render::GL::gl()->renderTexture(renderContext(), texture, toBox(titleRect), {});
            }
        }
    }

}

void OverviewController::renderDraggedWindowPreview() const {
    PHLWINDOW            window;
    PHLMONITOR           monitor;
    SP<Render::ITexture> texture;
    Rect                 preview;
    double               alpha = 1.0;
    double               decorationScale = 1.0;

    if (m_draggedWindowIndex && *m_draggedWindowIndex < m_state.windows.size()) {
        const auto& dragged = m_state.windows[*m_draggedWindowIndex];
        window = dragged.window;
        monitor = dragged.targetMonitor;
        texture = m_draggedWindowTexture;
        preview = draggedPreviewRenderRectFor(window).value_or(Rect{});
        decorationScale = draggedPreviewScale();
    } else if (m_dropAnimation && m_dropAnimation->window && m_dropAnimation->monitor && m_dropAnimation->texture) {
        window = m_dropAnimation->window;
        monitor = m_dropAnimation->monitor;
        texture = m_dropAnimation->texture;

        const double raw = dropAnimationProgress();
        const double motion = 1.0 - std::pow(1.0 - raw, 3.0);
        preview = lerpRect(m_dropAnimation->from, m_dropAnimation->to, motion);
        decorationScale = m_dropAnimation->decorationScale;
        if (!m_dropAnimation->returning) {
            const double blend = raw * raw * (3.0 - 2.0 * raw);
            alpha = 1.0 - blend;
            if (m_dropAnimation->from.width > 0.0 && m_dropAnimation->from.height > 0.0) {
                decorationScale *= std::max(0.0, std::min(preview.width / m_dropAnimation->from.width,
                                                         preview.height / m_dropAnimation->from.height));
            }
        } else {
            decorationScale += (1.0 - decorationScale) * motion;
        }
    }

    if (!window || !monitor || !texture || preview.width <= 0.0 || preview.height <= 0.0 || alpha <= 0.001)
        return;

    const auto renderMonitor = renderContext().m_data.pMonitor.lock();
    if (!renderMonitor || renderMonitor != monitor)
        return;

    renderOverviewShadowForRect(window, renderMonitor, preview, static_cast<float>(alpha), decorationScale, true);

    const Rect local = rectToMonitorRenderLocal(preview, renderMonitor);
    const double renderScale = renderScaleForMonitor(renderMonitor);
    const auto rounding = roundPreviewRadii(window->presentation().rounding(), decorationScale * renderScale);
    const float roundingPower = static_cast<float>(window->presentation().roundingPower());
    Render::GL::gl()->renderTexture(renderContext(), texture, toBox(local), {.a = static_cast<float>(alpha), .round = rounding, .roundingPower = roundingPower});

    renderOverviewBorderForRect(window, renderMonitor, preview, static_cast<float>(alpha), decorationScale, true);
}

void OverviewController::captureDraggedWindowTexture() {
    m_draggedWindowFramebuffer.reset();
    m_draggedWindowTexture.reset();
    m_draggedWindowCompositeCapture = false;
    if (!m_draggedWindowIndex || *m_draggedWindowIndex >= m_state.windows.size() || !Render::renderer() || !Render::GL::gl())
        return;

    const auto& dragged = m_state.windows[*m_draggedWindowIndex];
    if (!dragged.window || !dragged.targetMonitor || m_stripSnapshotRenderDepth > 0)
        return;

    const auto surface = dragged.window->resource();
    if (!surface)
        return;

    // Preserve the original zero-copy path for ordinary single-surface
    // windows. It retains the client's texture at native resolution and has
    // none of the renderer-state or cropping risks of an offscreen snapshot.
    // Only multi-surface clients need the composite fallback below.
    if (!surface->hasVisibleSubsurface()) {
        if (!surface->m_current.texture) {
            debugLog("[hymission] unable to retain dragged window surface texture");
            return;
        }

        m_draggedWindowTexture = surface->m_current.texture;
        setTextureLinearFiltering(m_draggedWindowTexture);
        return;
    }

    // Firefox/Zen can place visible browser content in child surfaces, and its
    // transparent chrome needs the already-composited desktop behind it. Keep
    // the real transformed window in the main pass for one frame, then retain
    // that complete image as a rigid drag texture. Re-capturing from the moving
    // destination each frame makes child surfaces drift inside the window.
    m_draggedWindowCompositeCapture = true;
    damageOwnedMonitors();
}

void OverviewController::refreshDraggedWindowCompositeTexture() {
    if (!shouldRefreshDraggedCompositeTexture(m_draggedWindowCompositeCapture, static_cast<bool>(m_draggedWindowTexture)) || !m_draggedWindowIndex ||
        *m_draggedWindowIndex >= m_state.windows.size() || !Render::renderer() ||
        !Render::GL::gl())
        return;

    const auto& dragged = m_state.windows[*m_draggedWindowIndex];
    const auto  renderMonitor = renderContext().m_data.pMonitor.lock();
    const auto  sourceFramebuffer = renderContext().m_data.currentFB;
    if (!dragged.window || !dragged.targetMonitor || !renderMonitor || renderMonitor != dragged.targetMonitor || !sourceFramebuffer ||
        !sourceFramebuffer->isAllocated())
        return;

    const Rect preview = draggedPreviewRenderRectFor(dragged.window).value_or(Rect{});
    const Rect sourceRect = rectToMonitorRenderLocal(preview, renderMonitor);
    if (sourceRect.width <= 1.0 || sourceRect.height <= 1.0)
        return;

    const int fbWidth = std::max(1, static_cast<int>(std::ceil(sourceRect.width)));
    const int fbHeight = std::max(1, static_cast<int>(std::ceil(sourceRect.height)));
    if (!m_draggedWindowFramebuffer || !m_draggedWindowFramebuffer->isAllocated() ||
        std::abs(m_draggedWindowFramebuffer->m_size.x - fbWidth) > 0.5 || std::abs(m_draggedWindowFramebuffer->m_size.y - fbHeight) > 0.5) {
        auto framebuffer = createFramebuffer("hymission composited dragged window");
        if (!framebuffer || !framebuffer->alloc(fbWidth, fbHeight)) {
            debugLog("[hymission] unable to allocate composited dragged window capture");
            return;
        }

        framebuffer->setImageDescription(renderMonitor->workBufferImageDescription());
        setFramebufferLinearFiltering(*framebuffer);
        m_draggedWindowFramebuffer = std::move(framebuffer);
    }

    if (!blitFramebufferRegion(*sourceFramebuffer, *m_draggedWindowFramebuffer, sourceRect, makeRect(0.0, 0.0, fbWidth, fbHeight))) {
        debugLog("[hymission] unable to capture composited dragged window pixels");
        return;
    }

    m_draggedWindowTexture = m_draggedWindowFramebuffer->getTexture();
    setTextureLinearFiltering(m_draggedWindowTexture);
}

Rect OverviewController::collapsedGroupLabelBarRect(const ManagedWindow& managed) const {
    if (!managed.collapsedGroup || !managed.group || managed.groupMembers.size() < 2)
        return {};

    const Rect preview = currentPreviewRect(managed);
    const double height = std::clamp(preview.height * 0.06, 20.0, 26.0);
    return floatingSegmentBarRect(preview, managed.groupMembers.size(), height);
}

std::optional<std::pair<std::size_t, std::size_t>> OverviewController::hitTestCollapsedGroupLabel(double x, double y) const {
    if (!collapsedGroupLabelsEnabled() || m_draggedWindowIndex || m_state.phase != Phase::Active)
        return std::nullopt;

    for (std::size_t index = 0; index < m_state.windows.size(); ++index) {
        const auto& managed = m_state.windows[index];
        if (!managed.collapsedGroup || managed.dragOnly || managed.groupMembers.size() < 2)
            continue;
        if (const auto member = hitTestEqualSegments(collapsedGroupLabelBarRect(managed), managed.groupMembers.size(), x, y))
            return std::pair{index, *member};
    }
    return std::nullopt;
}

bool OverviewController::switchCollapsedGroupMember(std::size_t windowIndex, std::size_t memberIndex, const char* source) {
    if (windowIndex >= m_state.windows.size())
        return false;

    auto& managed = m_state.windows[windowIndex];
    if (!managed.collapsedGroup || !managed.group || memberIndex >= managed.group->size())
        return false;

    const auto group = managed.group;
    const auto member = group->fromIndex(memberIndex);
    if (!member || !member->mapped())
        return false;

    if (managed.window == member && group->current() == member)
        return true;

    // Bind the overview item before changing Hyprland's real group current.
    // setCurrent() damages windows, flips WINDOW_ALPHA_LAYOUT, refreshes
    // decorations, and may change focus synchronously. With the target already
    // bound, those callbacks can only render it at the existing overview slot.
    const ManagedWindow previous = managed;
    managed.window = member;
    managed.title = member->metadata().title();
    managed.groupMembers = group->windows();
    managed.groupCurrentIndex = memberIndex;
    managed.previewAlphaWithoutActive = overviewPreviewAlphaForWindow(member, true, true);
    managed.isFloating = member->isFloating();
    managed.isPinned = static_cast<bool>(member->m_state & Desktop::View::WINDOW_STATE_PINNED);

    group->setCurrent(memberIndex);
    if (group->current() != member) {
        managed = previous;
        return false;
    }
    managed.groupCurrentIndex = group->getCurrentIdx();

    if (m_state.selectedIndex && *m_state.selectedIndex == windowIndex)
        m_state.focusDuringOverview = member;
    if (m_state.pendingExitFocus && managed.group->has(m_state.pendingExitFocus))
        m_state.pendingExitFocus = member;

    clearSpatialPickCache();
    m_stripSnapshotsDirty = true;
    scheduleWorkspaceStripSnapshotRefresh();
    damageOwnedMonitors();
    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] collapsed group current source=" << (source ? source : "?") << " index=" << memberIndex
            << " window=" << debugWindowLabel(member);
        debugLog(out.str());
    }
    return true;
}

void OverviewController::renderCollapsedGroupLabels() const {
    if (!collapsedGroupLabelsEnabled() || m_draggedWindowIndex)
        return;

    const double progress = visualProgress();
    const auto monitor = renderContext().m_data.pMonitor.lock();
    if (!monitor || progress <= 0.0)
        return;

    for (const auto& managed : m_state.windows) {
        if (!managed.collapsedGroup || managed.dragOnly || managed.targetMonitor != monitor || managed.groupMembers.size() < 2)
            continue;

        const Rect barGlobal = collapsedGroupLabelBarRect(managed);
        const Rect bar = rectToMonitorRenderLocal(barGlobal, monitor);
        const double segmentWidth = bar.width / static_cast<double>(managed.groupMembers.size());
        if (segmentWidth < 2.0)
            continue;

        const int outerRound = std::max(4, static_cast<int>(std::lround(scaleLengthForRender(monitor, 8.0))));
        Render::GL::gl()->renderRect(renderContext(), toBox(bar), colorWithAlphaMultiplier(closeButtonColor(), progress * 0.94), {.round = outerRound});

        const std::size_t current = managed.group ? managed.group->getCurrentIdx() : managed.groupCurrentIndex;
        for (std::size_t memberIndex = 0; memberIndex < managed.groupMembers.size(); ++memberIndex) {
            const auto member = managed.groupMembers[memberIndex].lock();
            const Rect segment = makeRect(bar.x + segmentWidth * static_cast<double>(memberIndex), bar.y, segmentWidth, bar.height);
            if (memberIndex == current) {
                const Rect active = makeRect(segment.x + 2.0, segment.y + 2.0, std::max(1.0, segment.width - 4.0), std::max(1.0, segment.height - 4.0));
                Render::GL::gl()->renderRect(renderContext(), toBox(active), colorWithAlphaMultiplier(focusSelectedColor(), progress * 0.24), {.round = std::max(3, outerRound - 2)});
            } else if (memberIndex > 0) {
                const Rect divider = makeRect(segment.x, segment.y + 6.0, 1.0, std::max(1.0, segment.height - 12.0));
                Render::GL::gl()->renderRect(renderContext(), toBox(divider), colorWithAlphaMultiplier(focusTitleColor(), progress * 0.14), {});
            }

            const std::string title = member && !member->metadata().title().empty() ? member->metadata().title() : std::to_string(memberIndex + 1);
            const double pad = scaleLengthForRender(monitor, 8.0);
            const int maxWidth = std::max(1, static_cast<int>(std::floor(segment.width - pad * 2.0)));
            auto texture = Render::renderer()->renderText(title, colorWithAlphaMultiplier(focusTitleColor(), progress * (memberIndex == current ? 1.0 : 0.66)),
                                                       scaleFontSizeForRender(monitor, std::clamp(barGlobal.height * 0.44, 9.0, 11.5)), false, "", maxWidth);
            if (!texture)
                continue;
            const Rect textRect = makeRect(segment.x + pad, segment.y + (segment.height - texture->m_size.y) * 0.5,
                                           std::min<double>(texture->m_size.x, maxWidth), texture->m_size.y);
            Render::GL::gl()->renderTexture(renderContext(), texture, toBox(textRect), {});
        }
    }
}

void OverviewController::renderPickLabels() const {
    if (m_searchActive || !pickLabelsShown() || !pickLabelsInteractionAllowed())
        return;

    const double progress = visualProgress();
    if (progress <= 0.0)
        return;

    const auto renderMonitor = renderContext().m_data.pMonitor.lock();
    if (!renderMonitor)
        return;

    const CHyprColor textColor = colorWithAlphaMultiplier(closeButtonGlyphColor(), progress);
    const CHyprColor chipColor = colorWithAlphaMultiplier(closeButtonColor(), progress);
    const double     fontSize = std::max(10.0, closeButtonSize() * 0.7);
    std::vector<std::string> labels(m_state.windows.size());

    if (pickLabelsMode() == PickLabelsMode::Spatial) {
        const auto& map = spatialPickMapForCurrentState();
        const auto& keys = spatialPickKeys();
        const auto keyboard = inputKeyboardWithState();
        for (const auto& route : map.routes) {
            if (route.windowIndex >= labels.size() || route.primaryKeyIndex >= keys.size())
                continue;

            const std::size_t groupSize = spatialPickRouteCount(map, route.primaryKeyIndex);
            std::string label = spatialPickDisplayLabel(keyboard, keys[route.primaryKeyIndex].label);
            if (groupSize > 1 && route.canonicalSecondaryKeyIndex < keys.size())
                label += spatialPickDisplayLabel(keyboard, keys[route.canonicalSecondaryKeyIndex].label);
            labels[route.windowIndex] = std::move(label);
        }
    } else {
        const auto order = pickOrderForCurrentState();
        for (std::size_t orderIndex = 0; orderIndex < order.size(); ++orderIndex) {
            if (order[orderIndex] < labels.size())
                labels[order[orderIndex]] = computePickLabel(orderIndex);
        }
    }

    for (std::size_t windowIndex = 0; windowIndex < m_state.windows.size(); ++windowIndex) {
        const std::string& label = labels[windowIndex];
        if (label.empty())
            continue;

        const auto& managed = m_state.windows[windowIndex];
        if (managed.targetMonitor != renderMonitor)
            continue;

        const Rect rectGlobal = currentPreviewRect(managed);
        const Rect rectLocal  = rectToMonitorRenderLocal(rectGlobal, renderMonitor);

        // Same eligibility ratio as closeButtonRectFor(): skip badges on previews too
        // small to hold them without spilling onto a neighboring preview. This also
        // keeps densely packed Thumbnail-engine cards from turning into label clutter.
        if (rectLocal.width < fontSize * 4.0 || rectLocal.height < fontSize * 4.0)
            continue;

        auto texture = Render::renderer()->renderText(label, textColor, scaleFontSizeForRender(renderMonitor, fontSize), false, "", static_cast<int>(rectLocal.width));
        if (!texture)
            continue;

        // Top-right corner: closeButtonRectFor() anchors on the top-left, so this
        // side stays free of collision regardless of close_button_enabled.
        const double pad = scaleLengthForRender(renderMonitor, 4.0);
        const double chipW = texture->m_size.x + pad * 2.0;
        const double chipH = texture->m_size.y + pad * 2.0;
        const Rect   chipLocal = makeRect(rectLocal.x + rectLocal.width - chipW - pad, rectLocal.y + pad, chipW, chipH);

        Render::GL::gl()->renderRect(renderContext(), toBox(chipLocal), chipColor, {.round = static_cast<int>(pad)});

        const Rect textLocal = makeRect(chipLocal.x + pad, chipLocal.y + pad, texture->m_size.x, texture->m_size.y);
        Render::GL::gl()->renderTexture(renderContext(), texture, toBox(textLocal), {});
    }
}

void OverviewController::renderCloseButtons() const {
    if (!closeButtonsEnabled() || m_draggedWindowIndex)
        return;

    const double progress = visualProgress();
    if (progress <= 0.0 || m_state.phase != Phase::Active)
        return;

    const auto renderMonitor = renderContext().m_data.pMonitor.lock();
    if (!renderMonitor)
        return;

    // macOS-style close button: filled circle (gray idle / red on hover)
    // with a white "x" drawn as two diagonal stroke rectangles. Drawing the
    // X as primitives instead of as a glyph keeps it perfectly centered
    // inside the disk regardless of font metrics.
    const CHyprColor idleFill = colorWithAlphaMultiplier(closeButtonColor(), progress);
    const CHyprColor hoverFill = colorWithAlphaMultiplier(closeButtonHoverColor(), progress);
    const CHyprColor glyphCol = colorWithAlphaMultiplier(closeButtonGlyphColor(), progress);

    std::unordered_set<std::size_t> renderedGroups;
    for (std::size_t index = 0; index < m_state.windows.size(); ++index) {
        const auto& managed = m_state.windows[index];
        if (managed.targetMonitor != renderMonitor)
            continue;

        if (m_state.engine == LayoutEngine::Thumbnail) {
            const std::size_t group = managed.slot.rowGroup;
            if (renderedGroups.count(group))
                continue;
            renderedGroups.insert(group);
        }

        const Rect rectGlobal = closeButtonRectFor(managed);
        if (rectGlobal.width <= 0.0 || rectGlobal.height <= 0.0)
            continue;

        const Rect rectLocal = rectToMonitorRenderLocal(rectGlobal, renderMonitor);
        const bool hovered   = m_state.hoveredCloseIndex && *m_state.hoveredCloseIndex == index;

        // Disk: square rect rounded to half its side becomes a circle.
        Render::GL::gl()->renderRect(renderContext(), toBox(rectLocal), hovered ? hoverFill : idleFill, {.round = static_cast<int>(std::round(rectLocal.width * 0.5))});

        // X strokes: two diagonals across an inner box. Drawn as a high
        // density of small overlapping squares along each line - cheap,
        // produces a clean anti-aliased look thanks to the renderer's
        // built-in alpha blending of overlapping pixels.
        const double pad     = rectLocal.width * 0.34;            // X uses ~32% of disk diameter
        const double xL      = rectLocal.x + pad;
        const double xR      = rectLocal.x + rectLocal.width  - pad;
        const double yT      = rectLocal.y + pad;
        const double yB      = rectLocal.y + rectLocal.height - pad;
        const double diag    = std::hypot(xR - xL, yB - yT);
        const double stroke  = std::max(1.0, rectLocal.width * 0.085);
        // Two samples per pixel of diagonal length so the line reads
        // smooth at any button size.
        const int    samples = std::max(16, static_cast<int>(std::round(diag * 2.0)));

        for (int s = 0; s <= samples; ++s) {
            const double t = static_cast<double>(s) / static_cast<double>(samples);
            const double x1 = xL + (xR - xL) * t;
            const double y1 = yT + (yB - yT) * t;
            Render::GL::gl()->renderRect(renderContext(), toBox(makeRect(x1 - stroke * 0.5, y1 - stroke * 0.5, stroke, stroke)), glyphCol, {});
            const double x2 = xR - (xR - xL) * t;
            const double y2 = yT + (yB - yT) * t;
            Render::GL::gl()->renderRect(renderContext(), toBox(makeRect(x2 - stroke * 0.5, y2 - stroke * 0.5, stroke, stroke)), glyphCol, {});
        }
    }
}

void OverviewController::renderOutline(const Rect& rect, const CHyprColor& color, double thickness) const {
    const auto renderMonitor = renderContext().m_data.pMonitor.lock();
    if (!renderMonitor)
        return;

    const Rect local = rectToMonitorRenderLocal(rect, renderMonitor);
    const double scaledThickness = scaleLengthForRender(renderMonitor, thickness);
    const Rect top = makeRect(local.x - scaledThickness, local.y - scaledThickness, local.width + scaledThickness * 2.0, scaledThickness);
    const Rect bottom = makeRect(local.x - scaledThickness, local.y + local.height, local.width + scaledThickness * 2.0, scaledThickness);
    const Rect left = makeRect(local.x - scaledThickness, local.y, scaledThickness, local.height);
    const Rect right = makeRect(local.x + local.width, local.y, scaledThickness, local.height);

    Render::GL::gl()->renderRect(renderContext(), toBox(top), color, {});
    Render::GL::gl()->renderRect(renderContext(), toBox(bottom), color, {});
    Render::GL::gl()->renderRect(renderContext(), toBox(left), color, {});
    Render::GL::gl()->renderRect(renderContext(), toBox(right), color, {});
}

void OverviewController::renderPreviewOutline(const PHLWINDOW& window, const Rect& rect, const CHyprColor& color, double thickness) const {
    const auto renderMonitor = renderContext().m_data.pMonitor.lock();
    if (!renderMonitor || !window)
        return;

    const CBox box = toBox(rectToMonitorRenderLocal(rect, renderMonitor)).round();
    const int  borderSize = static_cast<int>(std::lround(thickness)); // renderBorder applies the monitor scale
    if (borderSize < 1 || box.width < 1 || box.height < 1)
        return;

    // Follow the preview's own corners: renderWindow draws fullscreen windows square,
    // otherwise the preview keeps the window's unscaled rounding.
    const bool   fullscreen = Fullscreen::controller()->getFullscreenModes(window).internal == Fullscreen::FSMODE_FULLSCREEN;
    const auto   rounding = fullscreen ? Math::SCornerRadii{} : window->presentation().rounding();
    const double roundingPower = fullscreen ? 2.0 : window->presentation().roundingPower();
    const double renderScale = renderScaleForMonitor(renderMonitor);
    // Same outer corner as renderOverviewBorderForRect and Hyprland's border decoration.
    const double correctionOffset = borderSize * (M_SQRT2 - 1.0) * std::max(2.0 - roundingPower, 0.0);
    const auto   round = clampPreviewRadii(roundPreviewRadii(rounding, renderScale), box.size());
    const Render::GL::CHyprOpenGLImpl::SBorderRenderData data{
        .round = round,
        .roundingPower = static_cast<float>(roundingPower),
        .borderSize = borderSize,
        .a = 1.F,
        .outerRound = outerPreviewRadii(rounding, 1.0, borderSize - correctionOffset, renderScale),
    };
    Render::GL::gl()->renderBorder(renderContext(), box, Config::CGradientValueData{color}, data);
}

Rect OverviewController::workspaceStripThumbRect(const WorkspaceStripEntry& entry, const PHLMONITOR& monitor) const {
    if (!monitor)
        return {};

    const Rect outer = rectToMonitorLocal(entry.rect, monitor);
    return makeRect(outer.x, outer.y, outer.width, outer.height);
}

void OverviewController::renderWorkspaceStripSnapshot(WorkspaceStripEntry& entry) {
    const bool entryIsHoveredDragTarget = [&] {
        if (!m_draggedWindowIndex || *m_draggedWindowIndex >= m_state.windows.size() || !m_state.hoveredStripIndex ||
            *m_state.hoveredStripIndex >= m_state.stripEntries.size())
            return false;

        const auto& dragged = m_state.windows[*m_draggedWindowIndex];
        const auto& hovered = m_state.stripEntries[*m_state.hoveredStripIndex];
        return dragged.window && dragged.targetMonitor == entry.monitor && hovered.monitor == entry.monitor && &hovered == &entry &&
            (!hovered.workspace || hovered.workspace != dragged.window->m_workspace);
    }();
    const auto previousSnapshot = entry.snapshot;
    entry.snapshot.reset();

    if (!entry.monitor || entry.newWorkspaceSlot)
        return;

    const Rect thumb = workspaceStripThumbRect(entry, entry.monitor);
    if (thumb.width < 4.0 || thumb.height < 4.0)
        return;

    double captureWidth=thumb.width*entry.monitor->m_scale;
    if (entry.tileId && TilesController::get()) for (const auto& view:TilesController::get()->views(entry.monitor)) if (view.id==entry.tileId)
        captureWidth*=entry.monitor->m_size.x/std::max(1.0,view.allocation.w);
    const int fbWidth = std::max(1, static_cast<int>(std::ceil(captureWidth)));
    const int fbHeight = std::max(1, static_cast<int>(std::ceil(thumb.height * entry.monitor->m_scale)));
    using RenderWindowFn = void (*)(Render::IHyprRenderer*, Render::CRenderContext&, PHLWINDOW, PHLMONITOR, const Render::SWindowRenderPresentation&, const Time::steady_tp&, bool, Render::eRenderPassMode, bool, bool);

    const auto renderWindowFn = reinterpret_cast<RenderWindowFn>(m_stripRenderWindow);

    const auto monitor = entry.monitor;
    const auto targetWorkspace = entry.workspace ? entry.workspace : workspaceForKey(entry.workspaceId);
    if (!targetWorkspace && !entry.syntheticEmpty)
        return;
    // Fake rendering copies the monitor's work buffer without a color resolve.
    // HDR uses extended linear values: retain FP16 through both rendering and
    // thumbnail blits instead of clipping/quantizing them into default RGBA8.
    const auto snapshotFormat = monitor->useFP16() ? DRM_FORMAT_ABGR16161616F : DRM_FORMAT_ARGB8888;
    auto snapshot = std::make_shared<WorkspaceStripEntry::Snapshot>();
    snapshot->framebuffer = createFramebuffer("hymission workspace strip snapshot");
    if (!snapshot->framebuffer || !snapshot->framebuffer->alloc(fbWidth, fbHeight, snapshotFormat))
        return;
    snapshot->framebuffer->setImageDescription(monitor->workBufferImageDescription());
    setFramebufferLinearFiltering(*snapshot->framebuffer);

    State previewState;
    bool  renderWorkspaceContents = false;
    if (targetWorkspace || entryIsHoveredDragTarget) {
        if (targetWorkspace) {
            const std::vector<WorkspaceOverride> workspaceOverrides = {{
                .monitorId = monitor->m_id,
                .workspace = targetWorkspace,
                .workspaceId = entry.workspaceId,
                .workspaceName = entry.workspaceName,
                .syntheticEmpty = false,
            }};
            previewState = buildState(monitor, ScopeOverride::OnlyCurrentWorkspace, workspaceOverrides, true, false);

        } else {
            previewState.ownerMonitor = monitor;
            previewState.collectionPolicy = loadCollectionPolicy(ScopeOverride::OnlyCurrentWorkspace);
            previewState.suppressWorkspaceStrip = true;
            previewState.participatingMonitors = {monitor};
            previewState.focusDuringOverview = Desktop::focusState()->window();
        }
        if (entry.tileId && targetWorkspace)
            std::erase_if(previewState.windows,[&](const auto& managed) { return managed.window->m_workspace!=targetWorkspace; });
        previewState.phase = Phase::Active;
        previewState.animationProgress = 1.0;
        previewState.animationFromVisual = 1.0;
        previewState.animationToVisual = 1.0;
        previewState.relayoutProgress = 1.0;
        previewState.relayoutActive = false;

        if (entryIsHoveredDragTarget) {
            const auto& dragged = m_state.windows[*m_draggedWindowIndex];
            std::vector<PHLWINDOW> draggedWindows;
            if (m_groupDragSession) {
                for (const auto& memberRef : m_groupDragSession->members) {
                    if (const auto member = memberRef.lock())
                        draggedWindows.push_back(member);
                }
            } else if (dragged.window) {
                draggedWindows.push_back(dragged.window);
            }
            for (const auto& draggedWindow : draggedWindows) {
                if (std::any_of(previewState.windows.begin(), previewState.windows.end(), [&](const ManagedWindow& managed) { return managed.window == draggedWindow; }))
                    continue;
                const Rect naturalGlobal = stateSnapshotGlobalRectForWindow(draggedWindow, shouldUseGoalGeometryForStateSnapshot(draggedWindow));
                const std::size_t index = previewState.windows.size();
                previewState.windows.push_back({
                    .window = draggedWindow,
                    .targetMonitor = monitor,
                    .title = draggedWindow->metadata().title(),
                    .naturalGlobal = naturalGlobal,
                    .exitGlobal = naturalGlobal,
                    .relayoutFromGlobal = naturalGlobal,
                    .targetGlobal = naturalGlobal,
                    .slot = {.index = index},
                    .previewAlphaWithoutActive = overviewPreviewAlphaForWindow(draggedWindow, static_cast<bool>(draggedWindow->grouping().group()), true),
                    .isFloating = draggedWindow->isFloating(),
                    .isPinned = static_cast<bool>(draggedWindow->m_state & Desktop::View::WINDOW_STATE_PINNED),
                    .group = draggedWindow->grouping().group(),
                    .groupMembers = draggedWindow->grouping().group() ? draggedWindow->grouping().group()->windows() : std::vector<PHLWINDOWREF>{},
                    .groupCurrentIndex = draggedWindow->grouping().group() ? draggedWindow->grouping().group()->getCurrentIdx() : 0,
                });
            }

            LayoutConfig previewConfig = layoutConfigForState(previewState);
            previewState.engine = previewConfig.engine;
            previewConfig.forceRowGroups = false;
            previewConfig.preserveInputOrder = true;
            std::vector<WindowInput> previewInputs;
            previewInputs.reserve(previewState.windows.size());
            for (std::size_t previewIndex = 0; previewIndex < previewState.windows.size(); ++previewIndex) {
                const auto& managed = previewState.windows[previewIndex];
                const Rect outer = overviewBorderOuterRectForWindow(managed.window, managed.naturalGlobal);
                previewInputs.push_back(layoutInputForWindow(previewState, managed.window,
                    makeRect(outer.x - monitor->m_position.x, outer.y - monitor->m_position.y, outer.width, outer.height), previewIndex));
            }

            MissionControlLayout previewLayout;
            for (const auto& slot : previewLayout.compute(previewInputs, overviewContentRectForMonitor(monitor, previewState), previewConfig)) {
                if (slot.index >= previewState.windows.size())
                    continue;

                auto& managed = previewState.windows[slot.index];
                managed.slot = slot;
                managed.targetGlobal = overviewContentTargetForSlot(managed.window, monitor, managed.slot);
                managed.relayoutFromGlobal = managed.targetGlobal;
                managed.exitGlobal = managed.targetGlobal;
            }
        }

        if (entryIsHoveredDragTarget && m_draggedWindowIndex && *m_draggedWindowIndex < m_state.windows.size()) {
            const auto draggedWindow = m_state.windows[*m_draggedWindowIndex].window;
            const auto predictedIt = std::find_if(previewState.windows.begin(), previewState.windows.end(),
                                                  [&](const ManagedWindow& managed) { return managed.window == draggedWindow; });
            if (predictedIt != previewState.windows.end() && monitor->m_size.x > 0.0 && monitor->m_size.y > 0.0) {
                const double scaleX = entry.rect.width / monitor->m_size.x;
                const double scaleY = entry.rect.height / monitor->m_size.y;
                snapshot->dropPreviewRect = makeRect(entry.rect.x + (predictedIt->targetGlobal.x - monitor->m_position.x) * scaleX,
                                                     entry.rect.y + (predictedIt->targetGlobal.y - monitor->m_position.y) * scaleY,
                                                     predictedIt->targetGlobal.width * scaleX, predictedIt->targetGlobal.height * scaleY);
            }
        }

        if (targetWorkspace && previewState.windows.empty() && !entry.windows.empty()) {
            previewState.ownerMonitor = monitor;
            previewState.ownerWorkspace = targetWorkspace;
            previewState.collectionPolicy = loadCollectionPolicy(ScopeOverride::OnlyCurrentWorkspace);
            previewState.suppressWorkspaceStrip = true;
            previewState.participatingMonitors = {monitor};
            previewState.managedWorkspaces = {targetWorkspace};
            previewState.focusDuringOverview = Desktop::focusState()->window();

            previewState.windows.reserve(entry.windows.size());
            for (const auto& preview : entry.windows) {
                if (!preview.window)
                    continue;

                const Rect local = rectToMonitorLocal(preview.naturalGlobal, monitor);
                const auto index = previewState.windows.size();
                previewState.windows.push_back({
                    .window = preview.window,
                    .targetMonitor = monitor,
                    .title = preview.window->metadata().title(),
                    .naturalGlobal = preview.naturalGlobal,
                    .exitGlobal = preview.naturalGlobal,
                    .relayoutFromGlobal = preview.naturalGlobal,
                    .targetGlobal = preview.naturalGlobal,
                    .slot =
                        {
                            .index = index,
                            .natural = local,
                            .target = local,
                            .scale = 1.0,
                        },
                    .previewAlphaWithoutActive = overviewPreviewAlphaForWindow(preview.window, false, true),
                    .isFloating = preview.window->isFloating(),
                    .isPinned = static_cast<bool>(preview.window->m_state & Desktop::View::WINDOW_STATE_PINNED),
                });
            }
        }

        if (!entryIsHoveredDragTarget) {
            // A strip card is the current desktop, not a second overview layout.
            // Re-sample every refresh (including native scrolling camera motion)
            // independently of the main region's frozen FB7 layout session.
            for (auto& managed : previewState.windows) {
                const auto geometry = stateSnapshotGlobalRectForWindow(managed.window, shouldUseGoalGeometryForStateSnapshot(managed.window));
                managed.naturalGlobal = managed.exitGlobal = managed.relayoutFromGlobal = managed.targetGlobal = geometry;
                const auto local = rectToMonitorLocal(geometry, monitor);
                managed.slot.natural = managed.slot.target = local;
                managed.slot.scale = 1.0;
            }
        }

        renderWorkspaceContents = !previewState.windows.empty();
    }

    if (renderWorkspaceContents && !renderWindowFn)
        return;

    const bool targetIsCurrentWorkspace = isCurrentActiveWorkspaceStripEntry(entry);

    const auto previousWorkspace = monitor->m_activeWorkspace;
    const auto previousSpecialWorkspace = monitor->m_activeSpecialWorkspace;
    const bool previousBlockSurfaceFeedback = renderContext().m_blockSurfaceFeedback;
    const bool previousBlockScreenShader = renderContext().m_data.blockScreenShader;
    const bool previousRenderingSnapshot = renderContext().m_renderingSnapshot;
    struct WorkspaceRenderState {
        PHLWORKSPACE workspace;
        bool         visible = false;
        Vector2D     renderOffsetValue;
        Vector2D     renderOffsetGoal;
        float        alphaValue = 1.0F;
        float        alphaGoal = 1.0F;
    };
    const auto captureWorkspaceRenderState = [](const PHLWORKSPACE& workspace) -> std::optional<WorkspaceRenderState> {
        if (!workspace)
            return std::nullopt;
        return WorkspaceRenderState{
            .workspace = workspace,
            .visible = workspace->visible(),
            .renderOffsetValue = workspace->m_renderOffset->value(),
            .renderOffsetGoal = workspace->m_renderOffset->goal(),
            .alphaValue = workspace->m_alpha->value(),
            .alphaGoal = workspace->m_alpha->goal(),
        };
    };
    const auto restoreWorkspaceRenderState = [](const std::optional<WorkspaceRenderState>& state) {
        if (!state || !state->workspace)
            return;

        state->workspace->setVisible(state->visible);
        state->workspace->m_renderOffset->setValueAndWarp(state->renderOffsetValue);
        if (state->renderOffsetGoal != state->renderOffsetValue)
            *state->workspace->m_renderOffset = state->renderOffsetGoal;
        state->workspace->m_alpha->setValueAndWarp(state->alphaValue);
        if (std::abs(state->alphaGoal - state->alphaValue) > 0.0001F)
            *state->workspace->m_alpha = state->alphaGoal;
    };
    const auto previousWorkspaceRenderState = previousWorkspace != targetWorkspace ? captureWorkspaceRenderState(previousWorkspace) : std::nullopt;
    const auto targetWorkspaceRenderState = targetWorkspace ? captureWorkspaceRenderState(targetWorkspace) : std::nullopt;
    bool targetVisibilityChanged = false;

    const auto applyFullscreenOverrideForState = [](State& state, bool suppress) {
        if (suppress) {
            if (state.fullscreenOverrideActive)
                return;
            state.fullscreenOverrideActive = true;

            for (const auto& backup : state.fullscreenBackups) {
                if (!backup.workspace || !backup.originalFullscreenWindow || backup.originalFullscreenMode == FSMODE_NONE)
                    continue;
                if (const auto workspaceMonitor = backup.workspace->m_monitor.lock())
                    workspaceMonitor->m_solitaryClient.reset();
            }

            return;
        }

        if (!state.fullscreenOverrideActive)
            return;

        for (const auto& backup : state.fullscreenBackups) {
            if (!backup.workspace || !backup.originalFullscreenWindow || backup.originalFullscreenMode == FSMODE_NONE)
                continue;
            if (const auto workspaceMonitor = backup.workspace->m_monitor.lock())
                workspaceMonitor->m_solitaryClient.reset();
        }

        state.fullscreenOverrideActive = false;
    };

    const auto renderBackgroundLayers = [&](const Time::steady_tp& now) {
        if (!m_renderLayerOriginal)
            return;

        for (const auto layerKind : {ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND, ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM}) {
            for (const auto& layer : Desktop::viewState()->layers()) {
                if (!layer || !layer->mapped() || static_cast<bool>(layer->m_flags & Desktop::View::LAYER_FLAG_DEAD))
                    continue;

                const auto layerMonitor = layer->m_monitor.lock();
                if (!layerMonitor || layerMonitor != monitor || layer->m_layer != static_cast<int>(layerKind))
                    continue;

                m_renderLayerOriginal(Render::renderer().get(), renderContext(), layer, monitor, now, false, false, false);
            }
        }
    };

    const auto renderBackgroundLayersIntoFramebuffer = [&](const SP<Render::IFramebuffer>& targetFramebuffer, const Time::steady_tp& now) -> bool {
        if (!targetFramebuffer)
            return false;

        const bool previousBlockScreenShaderLocal = renderContext().m_data.blockScreenShader;
        CRegion     fakeDamage{0, 0, static_cast<int>(std::lround(monitor->m_transformedSize.x)), static_cast<int>(std::lround(monitor->m_transformedSize.y))};
        if (!Render::renderer()->beginFullFakeRender(monitor, fakeDamage, targetFramebuffer)) {
            renderContext().m_data.blockScreenShader = previousBlockScreenShaderLocal;
            return false;
        }

        Render::renderer()->setViewport(0, 0, static_cast<int>(std::lround(targetFramebuffer->m_size.x)),
                                     static_cast<int>(std::lround(targetFramebuffer->m_size.y)));
        renderContext().m_data.blockScreenShader = true;
        // Window and layer geometry is already expressed in transformed monitor
        // space. Render it directly into the logical-orientation framebuffer.
        renderContext().m_data.fbSize = targetFramebuffer->m_size;
        renderContext().m_data.transformDamage = false;
        Render::renderer()->setProjectionType(renderContext(), Render::RPT_EXPORT);
        Render::renderer()->draw(renderContext(), CClearPassElement::SClearData{.color = CHyprColor{0.05, 0.06, 0.08, 1.0}}, fakeDamage);
        renderBackgroundLayers(now);
        Render::renderer()->endRender();
        renderContext().m_data.blockScreenShader = previousBlockScreenShaderLocal;
        return true;
    };

    ++m_stripSnapshotRenderDepth;
    Render::GL::gl()->makeEGLCurrent();
    renderContext().m_blockSurfaceFeedback = true;
    if (renderWorkspaceContents) {
        m_stripPreviewContext.active = true;
        m_stripPreviewContext.monitor = monitor;
        m_stripPreviewContext.state = std::move(previewState);
        m_stripPreviewContext.framebufferSize = Vector2D{static_cast<double>(fbWidth), static_cast<double>(fbHeight)};
        applyFullscreenOverrideForState(m_stripPreviewContext.state, true);
    }

    if (renderWorkspaceContents && targetWorkspace && !targetIsCurrentWorkspace)
        monitor->m_activeSpecialWorkspace.reset();

    if (renderWorkspaceContents && targetWorkspace && !targetIsCurrentWorkspace) {
        monitor->m_activeWorkspace = targetWorkspace;
        if (!targetWorkspace->visible()) {
            targetWorkspace->setVisible(true);
            targetVisibilityChanged = true;
        }
        targetWorkspace->m_renderOffset->setValueAndWarp(Vector2D{});
        targetWorkspace->m_alpha->setValueAndWarp(1.F);
    }

    const auto renderNow = Time::steadyNow();
    bool       renderedScaledBackgroundOnly = false;
    if (!renderWorkspaceContents) {
        const int backgroundFbWidth = std::max(1, static_cast<int>(std::lround(monitor->m_transformedSize.x)));
        const int backgroundFbHeight = std::max(1, static_cast<int>(std::lround(monitor->m_transformedSize.y)));
        auto      backgroundFramebuffer = createFramebuffer("hymission workspace strip background");
        if (backgroundFramebuffer && backgroundFramebuffer->alloc(backgroundFbWidth, backgroundFbHeight, snapshotFormat)) {
            backgroundFramebuffer->setImageDescription(monitor->workBufferImageDescription());
            setFramebufferLinearFiltering(*backgroundFramebuffer);
            renderedScaledBackgroundOnly = renderBackgroundLayersIntoFramebuffer(backgroundFramebuffer, renderNow) &&
                blitFramebufferRegion(*backgroundFramebuffer, *snapshot->framebuffer,
                                      makeRect(0.0, 0.0, backgroundFramebuffer->m_size.x, backgroundFramebuffer->m_size.y),
                                      makeRect(0.0, 0.0, snapshot->framebuffer->m_size.x, snapshot->framebuffer->m_size.y));
        }
    }

    if (!renderedScaledBackgroundOnly) {
        SP<Render::IFramebuffer> renderFramebuffer = snapshot->framebuffer;
        bool                     blitRenderedFramebuffer = false;
        if (renderWorkspaceContents) {
            const int renderFbWidth = std::max(1, static_cast<int>(std::lround(monitor->m_transformedSize.x)));
            const int renderFbHeight = std::max(1, static_cast<int>(std::lround(monitor->m_transformedSize.y)));
            auto      fullSizeFramebuffer = createFramebuffer("hymission workspace strip full snapshot");
            if (fullSizeFramebuffer && fullSizeFramebuffer->alloc(renderFbWidth, renderFbHeight, snapshotFormat)) {
                fullSizeFramebuffer->setImageDescription(monitor->workBufferImageDescription());
                setFramebufferLinearFiltering(*fullSizeFramebuffer);
                renderFramebuffer = fullSizeFramebuffer;
                blitRenderedFramebuffer = true;
                m_stripPreviewContext.framebufferSize = Vector2D{fullSizeFramebuffer->m_size.x, fullSizeFramebuffer->m_size.y};
            }
        }

        CRegion fakeDamage{0, 0, static_cast<int>(std::lround(monitor->m_transformedSize.x)), static_cast<int>(std::lround(monitor->m_transformedSize.y))};
        Render::renderer()->beginFullFakeRender(monitor, fakeDamage, renderFramebuffer);
        Render::renderer()->setViewport(0, 0, static_cast<int>(std::lround(renderFramebuffer->m_size.x)),
                                     static_cast<int>(std::lround(renderFramebuffer->m_size.y)));
        renderContext().m_data.fbSize = renderFramebuffer->m_size;
        renderContext().m_data.transformDamage = false;
        Render::renderer()->setProjectionType(renderContext(), Render::RPT_EXPORT);
        Render::renderer()->draw(renderContext(), CClearPassElement::SClearData{.color = CHyprColor{0.05, 0.06, 0.08, 1.0}}, fakeDamage);
        renderBackgroundLayers(renderNow);
        if (renderWorkspaceContents && renderWindowFn) {
            renderContext().m_renderingSnapshot = true;
            const auto renderPreviewWindows = [&](bool floating) {
                for (const auto& managed : m_stripPreviewContext.state.windows) {
                    if (!managed.window || managed.isFloating != floating)
                        continue;

                    renderWindowFn(Render::renderer().get(), renderContext(), managed.window, monitor, managed.window->presentation().renderPresentation(), renderNow, false, Render::RENDER_PASS_ALL, false, true);
                }
            };
            renderPreviewWindows(false);
            renderPreviewWindows(true);
            renderContext().m_renderingSnapshot = previousRenderingSnapshot;
        }
        renderContext().m_data.blockScreenShader = true;
        Render::renderer()->endRender();
        renderContext().m_data.blockScreenShader = previousBlockScreenShader;

        if (blitRenderedFramebuffer) {
            blitFramebufferRegion(*renderFramebuffer, *snapshot->framebuffer,
                                  makeRect(0.0, 0.0, renderFramebuffer->m_size.x, renderFramebuffer->m_size.y),
                                  makeRect(0.0, 0.0, snapshot->framebuffer->m_size.x, snapshot->framebuffer->m_size.y));
        }
    }
    if (renderWorkspaceContents) {
        applyFullscreenOverrideForState(m_stripPreviewContext.state, false);
        m_stripPreviewContext.state = {};
        m_stripPreviewContext.framebufferSize = {};
        m_stripPreviewContext.monitor.reset();
        m_stripPreviewContext.active = false;
    }

    if (targetVisibilityChanged && targetWorkspace)
        targetWorkspace->setVisible(false);

    if (renderWorkspaceContents && !targetIsCurrentWorkspace) {
        monitor->m_activeSpecialWorkspace = previousSpecialWorkspace;
        monitor->m_activeWorkspace = previousWorkspace;
    }

    restoreWorkspaceRenderState(previousWorkspaceRenderState);
    restoreWorkspaceRenderState(targetWorkspaceRenderState);

    renderContext().m_renderingSnapshot = previousRenderingSnapshot;
    renderContext().m_blockSurfaceFeedback = previousBlockSurfaceFeedback;
    --m_stripSnapshotRenderDepth;

    snapshot->dropPreview = entryIsHoveredDragTarget;
    if (previousSnapshot && previousSnapshot->framebuffer && previousSnapshot->framebuffer->isAllocated()) {
        const bool retainedPreDrop = previousSnapshot->previousFramebuffer && previousSnapshot->previousFramebuffer->isAllocated();
        if ((snapshot->dropPreview && previousSnapshot->dropPreview && retainedPreDrop) ||
            (dropAnimationMatchesEntry(entry) && retainedPreDrop)) {
            // Continuous snapshot refreshes must not replace the base image
            // while a hover or release transition is still using it.
            snapshot->previousFramebuffer = previousSnapshot->previousFramebuffer;
            snapshot->transitionStart = dropAnimationMatchesEntry(entry) ? m_dropAnimation->start : previousSnapshot->transitionStart;
        } else if (previousSnapshot->dropPreview != snapshot->dropPreview) {
            // A hover preview is prepared off-screen but stays visually hidden
            // until release. When leaving that preview, cross-fade from its
            // saved pre-drop image instead of flashing the prepared layout.
            snapshot->previousFramebuffer = previousSnapshot->dropPreview && retainedPreDrop ?
                previousSnapshot->previousFramebuffer : previousSnapshot->framebuffer;
            snapshot->transitionStart = dropAnimationMatchesEntry(entry) ? m_dropAnimation->start : std::chrono::steady_clock::now();
        }
    }
    entry.snapshot = std::move(snapshot);
}

std::string OverviewController::renderBackgroundIntoFramebuffer(const PHLMONITOR& monitor, const SP<Render::IFramebuffer>& targetFramebuffer) {
    if (!g_controller)
        return "overview controller missing";
    // The renderLayer hook activates with the overview; activate it on demand
    // so the persistent stage sidebar can render wallpapers before that.
    if (!g_controller->m_renderLayerOriginal) {
        if (!g_controller->m_renderLayerHook || !g_controller->m_renderLayerHook->hook())
            return "renderLayer hook unavailable";
        g_controller->m_renderLayerOriginal = reinterpret_cast<RenderLayerFn>(g_controller->m_renderLayerHook->m_original);
    }
    if (!targetFramebuffer)
        return "no target framebuffer";
    if (!Render::renderer() || !Render::GL::gl() || !monitor)
        return "renderer unavailable";
    const auto renderLayer = g_controller->m_renderLayerOriginal;
    const int width  = std::max(1, static_cast<int>(std::lround(monitor->m_transformedSize.x)));
    const int height = std::max(1, static_cast<int>(std::lround(monitor->m_transformedSize.y)));
    targetFramebuffer->setImageDescription(monitor->workBufferImageDescription());
    setFramebufferLinearFiltering(*targetFramebuffer);
    const bool previousBlockScreenShader = renderContext().m_data.blockScreenShader;
    CRegion fakeDamage{0, 0, width, height};
    if (!Render::renderer()->beginFullFakeRender(monitor, fakeDamage, targetFramebuffer)) {
        renderContext().m_data.blockScreenShader = previousBlockScreenShader;
        return "beginFullFakeRender failed";
    }
    Render::renderer()->setViewport(0, 0, static_cast<int>(std::lround(targetFramebuffer->m_size.x)),
                                 static_cast<int>(std::lround(targetFramebuffer->m_size.y)));
    renderContext().m_data.blockScreenShader = true;
    renderContext().m_data.fbSize = targetFramebuffer->m_size;
    renderContext().m_data.transformDamage = false;
    Render::renderer()->setProjectionType(renderContext(), Render::RPT_EXPORT);
    Render::renderer()->draw(renderContext(), CClearPassElement::SClearData{.color = CHyprColor{0.05, 0.06, 0.08, 1.0}}, fakeDamage);
    const auto now = Time::steadyNow();
    for (const auto layerKind : {ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND, ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM}) {
        for (const auto& layer : Desktop::viewState()->layers()) {
            if (!layer || !layer->mapped() || static_cast<bool>(layer->m_flags & Desktop::View::LAYER_FLAG_DEAD))
                continue;
            const auto layerMonitor = layer->m_monitor.lock();
            if (!layerMonitor || layerMonitor != monitor || layer->m_layer != static_cast<int>(layerKind))
                continue;
            renderLayer(Render::renderer().get(), renderContext(), layer, monitor, now, false, false, false);
        }
    }
    Render::renderer()->endRender();
    renderContext().m_data.blockScreenShader = previousBlockScreenShader;
    return "";
}

void OverviewController::refreshWorkspaceStripSnapshots() {
    cancelAndClearTimer(m_stripRefreshTimer);
    if (!workspaceStripEnabled(m_state) || m_state.stripEntries.empty()) {
        for (auto& entry : m_state.stripEntries)
            entry.snapshot.reset();
        m_stripSnapshotsDirty = false;
        return;
    }

    if (m_stripSnapshotRenderDepth > 0 || (Render::GL::gl() && renderContext().m_data.pMonitor)) {
        m_stripSnapshotsDirty = true;
        scheduleWorkspaceStripSnapshotRefresh();
        return;
    }

    m_stripSnapshotsDirty = false;
    for (auto& entry : m_state.stripEntries) {
        overviewHasProtectedContent(entry.monitor);
        renderWorkspaceStripSnapshot(entry);
    }

    // Snapshots are produced outside a render pass; request a frame to present
    // them even when clients have stopped damaging their surfaces.
    if (isVisible())
        damageOwnedMonitors();
    armWorkspaceStripRefreshTimer();
}

void OverviewController::armWorkspaceStripRefreshTimer() {
    const auto interval = std::clamp(getConfigInt(m_handle, "plugin:hymission:workspace_strip_refresh_ms", 500), 0L, 60000L);
    if (interval <= 0 || !shouldContinuouslyRefreshWorkspaceStripSnapshots() || m_state.stripEntries.empty())
        return;

    // Arm after completion, not from every rendered frame. Explicit interaction
    // refreshes bypass the interval and start a fresh idle-refresh deadline.
    armOrRescheduleTimer(m_stripRefreshTimer, std::chrono::milliseconds(interval), [this](SP<EventLoop::CEventLoopTimer>, void*) {
        cancelAndClearTimer(m_stripRefreshTimer);
        if (g_controller != this || !shouldContinuouslyRefreshWorkspaceStripSnapshots())
            return;
        m_stripSnapshotsDirty = true;
        scheduleWorkspaceStripSnapshotRefresh();
    });
}

void OverviewController::scheduleWorkspaceStripSnapshotRefresh() {
    if (m_stripSnapshotRefreshScheduled || !EventLoop::mgr())
        return;

    m_stripSnapshotRefreshScheduled = true;
    const auto generation = inputGeneration;
    m_idleTasks.post([this, generation] {
        if (g_controller != this || sessionLocked() || generation != inputGeneration)
            return;

        m_stripSnapshotRefreshScheduled = false;
        if (!m_stripSnapshotsDirty || !isVisible())
            return;

        refreshWorkspaceStripSnapshots();
    });
}

void OverviewController::renderWorkspaceStrip() const {
    const double progress = visualProgress();
    if (progress <= 0.0 || m_state.stripEntries.empty())
        return;

    const auto renderMonitor = renderContext().m_data.pMonitor.lock();
    if (!renderMonitor)
        return;

    if (debugLogsEnabled()) {
        static int debugRenderSamples = 0;
        if (debugRenderSamples < 4) {
            std::ostringstream out;
            out << "[hymission] strip render progress=" << progress << " entries=" << m_state.stripEntries.size();
            if (!m_state.stripEntries.empty())
                out << " firstRect=" << rectToString(m_state.stripEntries.front().rect);
            debugLog(out.str());
            ++debugRenderSamples;
        }
    }

    auto bandGlobal=workspaceStripBandRectForMonitor(renderMonitor,m_state);
    auto* tiles=TilesController::get();
    const bool clustered=tiles && tiles->enabled(renderMonitor);
    if (clustered) {
        // A single glass pass also covers the reserved header. Per-column blur
        // passes sample different backdrops and leave seams at their edges.
        bandGlobal.y=renderMonitor->m_position.y;
        bandGlobal.height=renderMonitor->m_size.y;
    }
    if (bandGlobal.width>0 && bandGlobal.height>0) {
        const auto band=rectToMonitorRenderLocal(animatedWorkspaceStripRect(bandGlobal,renderMonitor),renderMonitor);
        Render::GL::gl()->renderRect(renderContext(),toBox(band),colorWithAlphaMultiplier(workspaceStripBackgroundColor(),progress),{.blur=true,.blurA=1.0F});
    }

    for (std::size_t index = 0; index < m_state.stripEntries.size(); ++index) {
        const auto& entry = m_state.stripEntries[index];
        if (!entry.monitor || entry.monitor != renderMonitor)
            continue;

        const bool hovered = m_state.hoveredStripIndex && *m_state.hoveredStripIndex == index;
        const bool draggedHoverTarget = [&] {
            if (!hovered || !m_draggedWindowIndex || *m_draggedWindowIndex >= m_state.windows.size())
                return false;
            const auto& dragged = m_state.windows[*m_draggedWindowIndex];
            return dragged.window && dragged.targetMonitor == entry.monitor && (!entry.workspace || entry.workspace != dragged.window->m_workspace);
        }();
        const bool dropAffected = dropAnimationMatchesEntry(entry);
        const Rect outerGlobal = animatedWorkspaceStripRect(entry.rect, renderMonitor);
        const Rect outer = rectToMonitorLocal(outerGlobal, renderMonitor);
        if (outer.width <= 0.0 || outer.height <= 0.0)
            continue;

        const Rect thumb = rectToMonitorLocal(outerGlobal, renderMonitor);
        const Rect thumbRender = scaleRectForRender(thumb, renderMonitor);

        const CHyprColor cardColor = colorWithAlphaMultiplier(entry.newWorkspaceSlot ? workspaceStripNewColor() :
                                                              entry.syntheticEmpty ? workspaceStripEmptyColor() :
                                                              entry.active ? workspaceStripActiveColor() :
                                                                             workspaceStripInactiveColor(),
                                                              progress);
        const CHyprColor stateOverlayColor = colorWithAlphaMultiplier(
            hovered && !draggedHoverTarget && !dropAffected ? workspaceStripHoverTintColor() :
            entry.active ? workspaceStripActiveTintColor() :
            entry.newWorkspaceSlot ? CHyprColor(0.0, 0.0, 0.0, 0.0) :
                                     workspaceStripInactiveTintColor(),
            progress);

        double dragDim = 0.0;
        if (draggedHoverTarget && m_dragDimStripIndex && *m_dragDimStripIndex == index) {
            const auto elapsed = std::chrono::steady_clock::now() - m_dragDimStart;
            const double raw = clampUnit(static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()) /
                                         static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(STRIP_DRAG_DIM_DURATION).count()));
            dragDim = raw * raw * (3.0 - 2.0 * raw);
            if (raw < 1.0)
                Monitor::Damage::monitor(renderMonitor);
        } else if (dropAffected) {
            const double raw = dropAnimationProgress();
            const double restored = raw * raw * (3.0 - 2.0 * raw);
            dragDim = m_dropAnimation->initialDim * (1.0 - restored);
        }

        Render::GL::gl()->renderRect(renderContext(), toBox(thumbRender), cardColor, {.blur = true, .blurA = 1.0F});

        Vector2D cropTL{-1,-1},cropBR{-1,-1};
        if (entry.tileId && TilesController::get()) for (const auto& view:TilesController::get()->views(renderMonitor)) if (view.id==entry.tileId) {
            cropTL={(view.allocation.x-renderMonitor->m_position.x)/renderMonitor->m_size.x,(view.allocation.y-renderMonitor->m_position.y)/renderMonitor->m_size.y};
            cropBR={(view.allocation.x+view.allocation.w-renderMonitor->m_position.x)/renderMonitor->m_size.x,(view.allocation.y+view.allocation.h-renderMonitor->m_position.y)/renderMonitor->m_size.y};
        }
        if (!entry.newWorkspaceSlot && entry.snapshot && entry.snapshot->framebuffer && entry.snapshot->framebuffer->isAllocated() && entry.snapshot->framebuffer->getTexture()) {
            const bool holdPreDropSnapshot = draggedHoverTarget && entry.snapshot->dropPreview && entry.snapshot->previousFramebuffer &&
                entry.snapshot->previousFramebuffer->isAllocated() && entry.snapshot->previousFramebuffer->getTexture();
            if (holdPreDropSnapshot) {
                Render::GL::gl()->renderTexture(renderContext(), entry.snapshot->previousFramebuffer->getTexture(), toBox(thumbRender),
                                             {.a = static_cast<float>(std::clamp(progress, 0.0, 1.0)), .allowCustomUV=entry.tileId!=0, .primarySurfaceUVTopLeft=cropTL, .primarySurfaceUVBottomRight=cropBR});
            } else {
                double transition = 1.0;
                bool transitionAnimating = false;
                if (entry.snapshot->previousFramebuffer && entry.snapshot->previousFramebuffer->isAllocated() &&
                    entry.snapshot->previousFramebuffer->getTexture() && entry.snapshot->transitionStart != std::chrono::steady_clock::time_point{}) {
                    const auto elapsed = std::chrono::steady_clock::now() - entry.snapshot->transitionStart;
                    const double raw = dropAffected ? dropAnimationProgress() :
                        clampUnit(static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()) /
                                  static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(STRIP_DROP_ANIMATION_DURATION).count()));
                    transition = raw * raw * (3.0 - 2.0 * raw);
                    transitionAnimating = raw < 1.0;
                    Render::GL::gl()->renderTexture(renderContext(), entry.snapshot->previousFramebuffer->getTexture(), toBox(thumbRender),
                                                 {.a = static_cast<float>(std::clamp(progress * (1.0 - transition), 0.0, 1.0)), .allowCustomUV=entry.tileId!=0, .primarySurfaceUVTopLeft=cropTL, .primarySurfaceUVBottomRight=cropBR});
                    if (transitionAnimating)
                        Monitor::Damage::monitor(renderMonitor);
                }
                Render::GL::gl()->renderTexture(renderContext(), entry.snapshot->framebuffer->getTexture(), toBox(thumbRender),
                                             {.a = static_cast<float>(std::clamp(progress * transition, 0.0, 1.0)), .allowCustomUV=entry.tileId!=0, .primarySurfaceUVTopLeft=cropTL, .primarySurfaceUVBottomRight=cropBR});
            }
        }

        if (stateOverlayColor.a > 0.0) {
            Render::GL::gl()->renderRect(renderContext(), toBox(thumbRender), stateOverlayColor, {});
        }
        if (dragDim > 0.001) {
            Render::GL::gl()->renderRect(renderContext(), toBox(thumbRender), CHyprColor(0.0, 0.0, 0.0, STRIP_DRAG_DIM_ALPHA * progress * dragDim), {});
        }

        if (entry.newWorkspaceSlot) {
            const double plusArmLength = std::min(thumb.width, thumb.height) * 0.28;
            const double plusThickness = std::max(2.0, std::round(std::min(thumb.width, thumb.height) * 0.03));
            const Rect plusHorizontal =
                makeRect(thumb.centerX() - plusArmLength * 0.5, thumb.centerY() - plusThickness * 0.5, plusArmLength, plusThickness);
            const Rect plusVertical =
                makeRect(thumb.centerX() - plusThickness * 0.5, thumb.centerY() - plusArmLength * 0.5, plusThickness, plusArmLength);
            const CHyprColor plusColor = colorWithAlphaMultiplier(workspaceStripPlusColor(), progress);
            Render::GL::gl()->renderRect(renderContext(), toBox(scaleRectForRender(plusHorizontal, renderMonitor)), plusColor, {});
            Render::GL::gl()->renderRect(renderContext(), toBox(scaleRectForRender(plusVertical, renderMonitor)), plusColor, {});
        }
    }
}

void OverviewController::buildWorkspaceStripEntries(State& state) const {
    state.stripEntries.clear();
    state.hoveredStripIndex.reset();

    if (!workspaceStripEnabled(state))
        return;

    const std::string            anchor = workspaceStripAnchor();
    const WorkspaceStripEmptyMode emptyMode = workspaceStripEmptyMode();
    const bool                   horizontal = anchor == "top";
    const double                 stripGap = std::clamp(workspaceStripGap() * 0.5, 8.0, 24.0);
    const double                 padding = 12.0;
    const auto activeWorkspaceForStripMonitor = [&](const PHLMONITOR& monitor) -> PHLWORKSPACE {
        if (!monitor)
            return {};

        if (state.collectionPolicy.onlyActiveWorkspace && state.ownerWorkspace && !(state.ownerWorkspace->type() == Workspace::eWorkspaceType::SPECIAL)) {
            if (const auto ownerMonitor = state.ownerWorkspace->m_monitor.lock(); ownerMonitor == monitor)
                return state.ownerWorkspace;
        }

        return monitor->m_activeWorkspace;
    };

    for (const auto& monitor : state.participatingMonitors) {
        if (!monitor)
            continue;

        const auto stripActiveWorkspace = activeWorkspaceForStripMonitor(monitor);
        std::vector<PHLWORKSPACE> normalWorkspaces;
        const auto allWorkspaces = workspaceStateWorkspaces();
        normalWorkspaces.reserve(allWorkspaces.size());
        for (const auto& workspace : allWorkspaces) {
            if (!workspace || (workspace->type() == Workspace::eWorkspaceType::SPECIAL))
                continue;

            const auto workspaceMonitor = workspace->m_monitor.lock();
            if (workspaceMonitor == monitor)
                normalWorkspaces.push_back(workspace);
        }

        if (stripActiveWorkspace && !(stripActiveWorkspace->type() == Workspace::eWorkspaceType::SPECIAL) && !containsHandle(normalWorkspaces, stripActiveWorkspace))
            normalWorkspaces.push_back(stripActiveWorkspace);

        std::stable_sort(normalWorkspaces.begin(), normalWorkspaces.end(), [](const PHLWORKSPACE& lhs, const PHLWORKSPACE& rhs) {
            if (!lhs || !rhs)
                return static_cast<bool>(lhs);
            return workspaceKey(lhs) < workspaceKey(rhs);
        });

        std::unordered_map<WorkspaceKey, PHLWORKSPACE> normalById;
        for (const auto& workspace : normalWorkspaces) {
            if (workspace)
                normalById.emplace(workspaceKey(workspace), workspace);
        }

        std::vector<int64_t> workspaceIds;
        workspaceIds.reserve(normalWorkspaces.size());
        for (const auto& workspace : normalWorkspaces) {
            if (workspace)
                workspaceIds.push_back(workspaceKey(workspace));
        }

        const auto stripWorkspaceIds = expandWorkspaceStripWorkspaceIds(workspaceIds, emptyMode);

        std::vector<WorkspaceStripEntry> monitorEntries;
        for (const auto rawWorkspaceId : stripWorkspaceIds) {
            const auto workspaceId = static_cast<WorkspaceKey>(rawWorkspaceId);
            const auto it = normalById.find(workspaceId);
            if (it != normalById.end()) {
                monitorEntries.push_back({
                    .monitor = monitor,
                    .workspace = it->second,
                    .workspaceId = workspaceId,
                    .workspaceName = it->second->displayName(),
                    .syntheticEmpty = false,
                    .newWorkspaceSlot = false,
                    .active = stripActiveWorkspace == it->second,
                });
            } else {
                monitorEntries.push_back({
                    .monitor = monitor,
                    .workspace = {},
                    .workspaceId = workspaceId,
                    .workspaceName = std::to_string(workspaceId),
                    .syntheticEmpty = true,
                    .newWorkspaceSlot = false,
                    .active = false,
                });
            }
        }

        WorkspaceKey nextWorkspaceId = stripWorkspaceIds.empty() ? 1 : static_cast<WorkspaceKey>(std::max<int64_t>(stripWorkspaceIds.back(), 0) + 1);
        while (workspaceForKey(nextWorkspaceId))
            ++nextWorkspaceId;

        monitorEntries.push_back({
            .monitor = monitor,
            .workspace = {},
            .workspaceId = nextWorkspaceId,
            .workspaceName = std::to_string(nextWorkspaceId),
            .syntheticEmpty = true,
            .newWorkspaceSlot = true,
            .active = false,
        });

        if (monitorEntries.empty())
            continue;

        if (auto* tiles=TilesController::get();tiles && tiles->enabled(monitor)) {
            for (const auto& view:tiles->views(monitor)) {
                std::vector<WorkspaceStripEntry> group;
                for (auto entry:monitorEntries) {
                    if (entry.workspace && tiles->preferredTile(entry.workspace,monitor)!=view.id) continue;
                    entry.tileId=view.id; entry.groupFocused=view.focused && Desktop::focusState()->monitor()==monitor;
                    entry.active=entry.workspace==view.workspace;
                    group.push_back(std::move(entry));
                }
                auto band=tileStripBand(monitor,view.id,state);
                const double inset=std::min({8.0,band.width/8,band.height/8});
                std::vector<tiles::Box> slots;
                const double width=std::max(1.0,band.width-inset*2);
                const double height=std::min(width*view.allocation.h/std::max(1.0,view.allocation.w),std::max(1.0,(band.height-inset*(group.size()+1))/group.size()));
                for (size_t i=0;i<group.size();++i) slots.push_back({band.x+inset,band.y+inset+i*(height+inset),width,height});
                for (size_t i=0;i<slots.size();++i) { const auto& b=slots[i]; group[i].rect={b.x,b.y,b.width,b.height}; }
                state.stripEntries.insert(state.stripEntries.end(),group.begin(),group.end());
            }
            continue;
        }
        const Rect band = workspaceStripBandRectForMonitor(monitor, state);
        if (niriModeEnabled()) {
            std::optional<std::size_t> activeIndex;
            for (std::size_t index = 0; index < monitorEntries.size(); ++index) {
                if (monitorEntries[index].active) {
                    activeIndex = index;
                    break;
                }
            }

            const double aspect = monitor->m_size.y > 0.0 ? static_cast<double>(monitor->m_size.x) / static_cast<double>(monitor->m_size.y) : (16.0 / 9.0);
            const double scale = niriWorkspaceScale();
            const auto slots =
                layoutNiriWorkspaceStripSlots(band, parseWorkspaceStripAnchor(anchor), monitorEntries.size(), activeIndex, stripGap, padding, aspect, scale);
            for (std::size_t index = 0; index < std::min(slots.size(), monitorEntries.size()); ++index) {
                monitorEntries[index].rect = slots[index];
            }

            state.stripEntries.insert(state.stripEntries.end(), monitorEntries.begin(), monitorEntries.end());
            continue;
        }

        const double innerWidth = std::max(1.0, band.width - padding * 2.0);
        const double innerHeight = std::max(1.0, band.height - padding * 2.0);
        double scale = horizontal ? innerHeight / static_cast<double>(monitor->m_size.y) : innerWidth / static_cast<double>(monitor->m_size.x);
        double entryWidth = std::max(24.0, static_cast<double>(monitor->m_size.x) * scale);
        double entryHeight = std::max(24.0, static_cast<double>(monitor->m_size.y) * scale);

        if (horizontal) {
            const double totalWidth = entryWidth * monitorEntries.size() + stripGap * std::max<std::size_t>(monitorEntries.size() - 1, 0);
            if (totalWidth > innerWidth) {
                const double fitScale = innerWidth / std::max(1.0, totalWidth);
                entryWidth *= fitScale;
                entryHeight *= fitScale;
            }

            const double effectiveGap = monitorEntries.size() > 1 ? std::min(stripGap, std::max(4.0, (innerWidth - entryWidth * monitorEntries.size()) / (monitorEntries.size() - 1))) : 0.0;
            const double contentWidth = entryWidth * monitorEntries.size() + effectiveGap * std::max<std::size_t>(monitorEntries.size() - 1, 0);
            double cursorX = band.x + padding + std::max(0.0, (innerWidth - contentWidth) * 0.5);
            const double y = band.y + (band.height - entryHeight) * 0.5;
            for (auto& entry : monitorEntries) {
                entry.rect = makeRect(cursorX, y, entryWidth, entryHeight);
                cursorX += entryWidth + effectiveGap;
            }
        } else {
            const double totalHeight = entryHeight * monitorEntries.size() + stripGap * std::max<std::size_t>(monitorEntries.size() - 1, 0);
            if (totalHeight > innerHeight) {
                const double fitScale = innerHeight / std::max(1.0, totalHeight);
                entryWidth *= fitScale;
                entryHeight *= fitScale;
            }

            const double effectiveGap = monitorEntries.size() > 1 ? std::min(stripGap, std::max(4.0, (innerHeight - entryHeight * monitorEntries.size()) / (monitorEntries.size() - 1))) : 0.0;
            const double contentHeight = entryHeight * monitorEntries.size() + effectiveGap * std::max<std::size_t>(monitorEntries.size() - 1, 0);
            const double x = band.x + (band.width - entryWidth) * 0.5;
            double cursorY = band.y + padding + std::max(0.0, (innerHeight - contentHeight) * 0.5);
            for (auto& entry : monitorEntries) {
                entry.rect = makeRect(x, cursorY, entryWidth, entryHeight);
                cursorY += entryHeight + effectiveGap;
            }
        }

        state.stripEntries.insert(state.stripEntries.end(), monitorEntries.begin(), monitorEntries.end());
    }

    const auto focusWindow = state.focusDuringOverview ? state.focusDuringOverview : Desktop::focusState()->window();
    const auto groupPolicy = groupedWindowsPolicy();
    std::unordered_set<Desktop::View::CGroup*> stripGroups;
    for (const auto& window : Desktop::viewState()->windows()) {
        if (!window || !window->mapped() || isWindowFadingOut(window) || window->isHidden())
            continue;

        if (!windowHasUsableStateGeometry(window))
            continue;

        if (groupPolicy == GroupedWindowsPolicy::Collapsed && window->grouping().group()) {
            if (window->grouping().group()->current() != window || !stripGroups.insert(window->grouping().group().get()).second)
                continue;
        }

        const bool useGoalGeometry = shouldUseGoalGeometryForStateSnapshot(window);
        const auto naturalGlobal = stateSnapshotGlobalRectForWindow(window, useGoalGeometry);
        const auto previewAlpha = overviewPreviewAlphaForWindow(window, static_cast<bool>(window->grouping().group()));
        const auto targetMonitor = preferredMonitorForWindow(window, state);

        for (auto& entry : state.stripEntries) {
            if (!entry.monitor)
                continue;

            if (static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED)) {
                if (entry.monitor == targetMonitor && entry.workspace == activeWorkspaceForStripMonitor(entry.monitor)) {
                    entry.windows.push_back({
                        .window = window,
                        .naturalGlobal = naturalGlobal,
                        .alpha = previewAlpha,
                        .focused = window == focusWindow,
                    });
                }
                continue;
            }

            if (window->m_workspace && entry.workspace == window->m_workspace) {
                entry.windows.push_back({
                    .window = window,
                    .naturalGlobal = naturalGlobal,
                    .alpha = previewAlpha,
                    .focused = window == focusWindow,
                });
            }
        }
    }

    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] strip build entries=" << state.stripEntries.size() << " monitors=" << state.participatingMonitors.size() << " anchor=" << anchor;
        for (std::size_t i = 0; i < state.stripEntries.size() && i < 8; ++i) {
            const auto& entry = state.stripEntries[i];
            out << " | #" << i << " mon=" << (entry.monitor ? entry.monitor->m_name : "?") << " ws=" << entry.workspaceId
                << " rect=" << rectToString(entry.rect) << " windows=" << entry.windows.size() << " active=" << (entry.active ? 1 : 0)
                << " new=" << (entry.newWorkspaceSlot ? 1 : 0);
        }
        debugLog(out.str());
    }
}

struct OverviewController::LayoutIdentityOwners {
    std::vector<PHLWINDOW> windows;
    std::vector<SP<Desktop::View::CGroup>> groups;
    std::vector<SP<Layout::Tiled::SColumnData>> columns;
};

WindowInput OverviewController::layoutInputForWindow(State& state, const PHLWINDOW& window, const Rect& local, std::size_t index, std::size_t rowGroup) const {
    WindowInput input{.index = index, .natural = local, .label = window ? window->metadata().title() : "", .rowGroup = rowGroup};
    if (state.engine != LayoutEngine::Natural || !window)
        return input;

    // State copies may be used as transition/drag predictions. Detach before
    // registering owners so even their identity lifetime stays speculative.
    if (!state.layoutIdentityOwners)
        state.layoutIdentityOwners = std::make_shared<LayoutIdentityOwners>();
    else if (!state.layoutIdentityOwners.unique())
        state.layoutIdentityOwners = std::make_shared<LayoutIdentityOwners>(*state.layoutIdentityOwners);
    auto& owners = *state.layoutIdentityOwners;
    const auto group = window->grouping().group();
    input.stableId = groupedWindowsPolicy() == GroupedWindowsPolicy::Collapsed && group ?
        keepLayoutIdentity(owners.groups, group) : keepLayoutIdentity(owners.windows, window);
    const auto workspace = window->m_workspace ? window->m_workspace : state.ownerWorkspace;
    if (workspace)
        input.groupId = workspaceKey(workspace);
    const auto target = window->layoutTarget();
    input.floating = window->isFloating() || (target && target->floating());
    if (*input.floating || !target || !workspace || !isScrollingWorkspace(workspace))
        return input;

    auto* scrolling = scrollingAlgorithmForWorkspace(workspace);
    if (!scrolling || !scrolling->m_scrollingData)
        return input;
    const auto data = scrolling->dataFor(target);
    const auto column = data ? data->column.lock() : nullptr;
    if (!column)
        return input;
    const auto& columns = scrolling->m_scrollingData->columns;
    const auto columnIt = std::find(columns.begin(), columns.end(), column);
    const auto memberIt = std::find(column->targetDatas.begin(), column->targetDatas.end(), data);
    if (columnIt == columns.end() || memberIt == column->targetDatas.end())
        return input;
    const auto nativeColumnIndex = static_cast<std::size_t>(std::distance(columns.begin(), columnIt));
    // Guard the enum bridge at compile time so an upstream enum change cannot
    // silently alter the pure direction/index mapping tested offline.
    static_assert(static_cast<int>(ScrollingLayoutDirection::Right) == Layout::Tiled::SCROLL_DIR_RIGHT);
    static_assert(static_cast<int>(ScrollingLayoutDirection::Left) == Layout::Tiled::SCROLL_DIR_LEFT);
    static_assert(static_cast<int>(ScrollingLayoutDirection::Down) == Layout::Tiled::SCROLL_DIR_DOWN);
    static_assert(static_cast<int>(ScrollingLayoutDirection::Up) == Layout::Tiled::SCROLL_DIR_UP);
    const auto geometry = scrollingColumnGeometry(nativeColumnIndex, columns.size(),
                                                  static_cast<ScrollingLayoutDirection>(scrolling->getDynamicDirection()));
    if (!geometry)
        return input;
    input.columnId = keepLayoutIdentity(owners.columns, column);
    input.columnIndex = geometry->columnIndex;
    input.columnAxis = geometry->columnAxis;
    input.columnMemberIndex = static_cast<std::size_t>(std::distance(column->targetDatas.begin(), memberIt));
    return input;
}

OverviewController::State OverviewController::buildState(const PHLMONITOR& monitor, ScopeOverride requestedScope, const std::vector<WorkspaceOverride>& workspaceOverrides,
                                                         bool keepEmptyParticipatingMonitors, bool suppressWorkspaceStrip,
                                                         PHLWINDOW preferredSelectedWindow, const State* previousLayoutState) const {
    State state;
    if (!monitor || !monitor->m_activeWorkspace)
        return state;

    // A switch session opened during the close animation still needs recent order.
    const bool preserveExistingOrder =
        !m_toggleOpeningSwitchSession && workspaceOverrides.empty() && isVisible() && requestedScope == m_state.collectionPolicy.requestedScope && (!m_state.ownerMonitor || monitor == m_state.ownerMonitor);
    const auto groupPolicy = groupedWindowsPolicy();

    state.ownerMonitor = monitor;
    state.ownerWorkspace = monitor->m_activeWorkspace;
    state.collectionPolicy = loadCollectionPolicy(requestedScope);
    state.suppressWorkspaceStrip = suppressWorkspaceStrip;
    const auto focusedWindow = Desktop::focusState()->window();
    state.focusBeforeOpen = focusedWindow;
    state.focusDuringOverview = preferredSelectedWindow ? preferredSelectedWindow : focusedWindow;

    const auto addMonitor = [&](const PHLMONITOR& candidate) {
        if (!candidate || containsHandle(state.participatingMonitors, candidate))
            return;
        state.participatingMonitors.push_back(candidate);
    };

    if (state.collectionPolicy.onlyActiveMonitor) {
        addMonitor(monitor);
    } else {
        for (const auto& candidate : ::State::monitorState()->monitors())
            addMonitor(candidate);
    }

    const auto addWorkspace = [&](const PHLWORKSPACE& workspace) {
        if (!workspace || containsHandle(state.managedWorkspaces, workspace))
            return;
        state.managedWorkspaces.push_back(workspace);
    };

    const auto overrideForMonitor = [&](const PHLMONITOR& candidateMonitor) -> const WorkspaceOverride* {
        const auto it = std::find_if(workspaceOverrides.begin(), workspaceOverrides.end(),
                                     [&](const WorkspaceOverride& override) { return candidateMonitor && override.monitorId == candidateMonitor->m_id; });
        return it == workspaceOverrides.end() ? nullptr : &*it;
    };

    if (state.collectionPolicy.onlyActiveWorkspace) {
        for (const auto& candidateMonitor : state.participatingMonitors) {
            if (!candidateMonitor)
                continue;

            if (const auto* override = overrideForMonitor(candidateMonitor); override) {
                if (auto* tiles=TilesController::get();override->tileId && tiles && tiles->enabled(candidateMonitor)) {
                    // A tile transition replaces one desktop, preserving the
                    // other tiles in both source and destination scenes.
                    for (const auto& view:tiles->views(candidateMonitor))
                        addWorkspace(view.id==override->tileId?override->workspace:view.workspace);
                } else if (override->workspace)
                    addWorkspace(override->workspace);
                continue;
            }

            if (auto* tiles=TilesController::get();state.collectionPolicy.onlyActiveWorkspace && tiles && tiles->enabled(candidateMonitor)) {
                for (const auto& view:tiles->views(candidateMonitor)) addWorkspace(view.workspace);
            } else if (candidateMonitor->m_activeWorkspace)
                addWorkspace(candidateMonitor->m_activeWorkspace);
        }
    } else {
        for (const auto& workspace : workspaceStateWorkspaces()) {
            if (!workspace || (workspace->type() == Workspace::eWorkspaceType::SPECIAL))
                continue;

            const auto workspaceMonitor = workspace->m_monitor.lock();
            if (workspaceMonitor && containsHandle(state.participatingMonitors, workspaceMonitor))
                addWorkspace(workspace);
        }
    }

    if (state.collectionPolicy.includeSpecial) {
        for (const auto& candidateMonitor : state.participatingMonitors) {
            if (candidateMonitor && candidateMonitor->m_activeSpecialWorkspace)
                addWorkspace(candidateMonitor->m_activeSpecialWorkspace);
        }
    }

    if (workspaceRowsEnabled(m_handle)) {
        std::stable_sort(state.managedWorkspaces.begin(), state.managedWorkspaces.end(), [](const PHLWORKSPACE& lhs, const PHLWORKSPACE& rhs) {
            if (!lhs || !rhs)
                return static_cast<bool>(lhs);

            if ((lhs->type() == Workspace::eWorkspaceType::SPECIAL) != (rhs->type() == Workspace::eWorkspaceType::SPECIAL))
                return !(lhs->type() == Workspace::eWorkspaceType::SPECIAL);

            return workspaceKey(lhs) < workspaceKey(rhs);
        });
    }

    for (const auto& workspace : state.managedWorkspaces) {
        if (!workspace)
            continue;

        FullscreenWorkspaceBackup backup;
        backup.workspace = workspace;
        backup.hadFullscreenWindow = Fullscreen::controller()->hasFullscreen(workspace);
        backup.fullscreenMode = Fullscreen::controller()->hasFullscreen(workspace) ? Fullscreen::controller()->getFullscreenModes(workspace).internal : FSMODE_NONE;
        if (Fullscreen::controller()->hasFullscreen(workspace)) {
            backup.originalFullscreenWindow = Fullscreen::controller()->getFullscreenWindow(workspace);
            backup.originalFullscreenMode = Fullscreen::controller()->getFullscreenModes(workspace).internal;
        }

        if (!backup.originalFullscreenWindow || backup.originalFullscreenMode == FSMODE_NONE) {
            for (const auto& window : Desktop::viewState()->windows()) {
                if (!window || !window->mapped() || window->m_workspace != workspace || Fullscreen::controller()->getFullscreenModes(window).internal == FSMODE_NONE)
                    continue;

                backup.originalFullscreenWindow = window;
                backup.originalFullscreenMode = Fullscreen::controller()->getFullscreenModes(window).internal;
                backup.hadFullscreenWindow = true;
                backup.fullscreenMode = Fullscreen::controller()->getFullscreenModes(window).internal;
                break;
            }
        }

        state.fullscreenBackups.push_back(backup);
    }

    std::vector<PHLWINDOW> candidates;
    candidates.reserve(Desktop::viewState()->windows().size());

    const auto appendCandidate = [&](const PHLWINDOW& window) {
        if (!window || containsHandle(candidates, window))
            return;
        candidates.push_back(window);
    };

    for (const auto& workspace : state.managedWorkspaces) {
        if (!workspace || !workspace->space())
            continue;

        for (const auto& targetRef : workspace->space()->targets()) {
            const auto target = targetRef.lock();
            if (!target)
                continue;

            appendCandidate(target->window());
        }
    }

    for (const auto& window : Desktop::viewState()->windows()) {
        if (!window)
            continue;

        appendCandidate(window);
    }

    if (preserveExistingOrder && !m_state.windows.empty()) {
        std::unordered_map<const void*, std::size_t> previousOrder;
        previousOrder.reserve(m_state.windows.size());

        std::vector<std::size_t> visibleOrder;
        visibleOrder.reserve(m_state.windows.size());
        for (std::size_t i = 0; i < m_state.windows.size(); ++i) {
            if (m_state.windows[i].window && !m_state.windows[i].dragOnly)
                visibleOrder.push_back(i);
        }

        // Preserve the currently visible preview order rather than the raw
        // storage order. Selection-emphasis relayouts should only resize and
        // nudge neighbors, not reshuffle previews that are already on screen.
        std::stable_sort(visibleOrder.begin(), visibleOrder.end(), [&](std::size_t lhsIndex, std::size_t rhsIndex) {
            const auto& lhs = m_state.windows[lhsIndex];
            const auto& rhs = m_state.windows[rhsIndex];
            const auto lhsMonitorId = lhs.targetMonitor ? lhs.targetMonitor->m_id : MONITOR_INVALID;
            const auto rhsMonitorId = rhs.targetMonitor ? rhs.targetMonitor->m_id : MONITOR_INVALID;
            if (lhsMonitorId != rhsMonitorId)
                return lhsMonitorId < rhsMonitorId;

            const Rect lhsRect = currentPreviewRect(lhs);
            const Rect rhsRect = currentPreviewRect(rhs);
            if (std::abs(lhsRect.y - rhsRect.y) > 0.5)
                return lhsRect.y < rhsRect.y;
            if (std::abs(lhsRect.x - rhsRect.x) > 0.5)
                return lhsRect.x < rhsRect.x;
            return lhsIndex < rhsIndex;
        });

        for (std::size_t order = 0; order < visibleOrder.size(); ++order) {
            const auto& managed = m_state.windows[visibleOrder[order]];
            const void* key = managed.collapsedGroup && managed.group ? static_cast<const void*>(managed.group.get()) : static_cast<const void*>(managed.window.get());
            if (key)
                previousOrder.emplace(key, order);
        }

        std::stable_sort(candidates.begin(), candidates.end(), [&](const PHLWINDOW& lhs, const PHLWINDOW& rhs) {
            const void* lhsKey = groupPolicy == GroupedWindowsPolicy::Collapsed && lhs && lhs->grouping().group() ? static_cast<const void*>(lhs->grouping().group().get()) : static_cast<const void*>(lhs.get());
            const void* rhsKey = groupPolicy == GroupedWindowsPolicy::Collapsed && rhs && rhs->grouping().group() ? static_cast<const void*>(rhs->grouping().group().get()) : static_cast<const void*>(rhs.get());
            const auto lhsIt = previousOrder.find(lhsKey);
            const auto rhsIt = previousOrder.find(rhsKey);
            const bool lhsKnown = lhsIt != previousOrder.end();
            const bool rhsKnown = rhsIt != previousOrder.end();

            if (lhsKnown != rhsKnown)
                return lhsKnown;
            if (!lhsKnown)
                return false;

            return lhsIt->second < rhsIt->second;
        });
    }

    const bool orderByRecentUse = !preserveExistingOrder && shouldUseRecentWindowOrdering(state);
    if (orderByRecentUse && !m_windowMruSerials.empty()) {
        std::stable_sort(candidates.begin(), candidates.end(), [&](const PHLWINDOW& lhs, const PHLWINDOW& rhs) {
            const auto lhsIt = m_windowMruSerials.find(lhs);
            const auto rhsIt = m_windowMruSerials.find(rhs);
            const bool lhsKnown = lhsIt != m_windowMruSerials.end();
            const bool rhsKnown = rhsIt != m_windowMruSerials.end();

            if (lhsKnown != rhsKnown)
                return lhsKnown;
            if (!lhsKnown)
                return false;
            if (lhsIt->second != rhsIt->second)
                return lhsIt->second > rhsIt->second;

            return false;
        });
    }

    std::unordered_map<MONITORID, std::vector<WindowInput>> inputsByMonitor;
    std::unordered_map<MONITORID, std::size_t> directNiriOverviewWindowsByMonitor;
    LayoutConfig config = layoutConfigForState(state);
    state.engine = config.engine;
    if (config.engine == LayoutEngine::Natural && previousLayoutState && previousLayoutState->engine == config.engine &&
        previousLayoutState->ownerMonitor == state.ownerMonitor &&
        previousLayoutState->collectionPolicy.requestedScope == state.collectionPolicy.requestedScope &&
        previousLayoutState->collectionPolicy.onlyActiveMonitor == state.collectionPolicy.onlyActiveMonitor &&
        previousLayoutState->collectionPolicy.onlyActiveWorkspace == state.collectionPolicy.onlyActiveWorkspace &&
        previousLayoutState->collectionPolicy.includeSpecial == state.collectionPolicy.includeSpecial) {
        state.layoutSession = previousLayoutState->layoutSession;
        state.layoutIdentityOwners = previousLayoutState->layoutIdentityOwners;
    }
    const bool useWorkspaceRows = workspaceRowsEnabled(m_handle) || config.engine == LayoutEngine::Thumbnail;
    config.preserveInputOrder = preserveExistingOrder || orderByRecentUse;
    config.forceRowGroups = useWorkspaceRows;
    const bool allowDirectNiriOverviewLayout = state.collectionPolicy.onlyActiveWorkspace && config.engine != LayoutEngine::Natural;
    const auto slotWithBorderOuterTarget = [&](const PHLWINDOW& window, const PHLMONITOR& monitor, WindowSlot slot) {
        if (!monitor)
            return slot;

        const Rect contentGlobal = makeRect(monitor->m_position.x + slot.target.x, monitor->m_position.y + slot.target.y, slot.target.width, slot.target.height);
        const Rect outerGlobal = overviewBorderOuterRectForWindow(window, contentGlobal);
        slot.target = rectToMonitorLocal(outerGlobal, monitor);
        return slot;
    };
    const auto rowGroupForWindow = [&](const PHLWINDOW& window) -> std::size_t {
        if (!useWorkspaceRows)
            return 0;

        const auto workspace = window && window->m_workspace ? window->m_workspace : state.ownerWorkspace;
        const auto it = std::find(state.managedWorkspaces.begin(), state.managedWorkspaces.end(), workspace);
        if (it != state.managedWorkspaces.end())
            return static_cast<std::size_t>(std::distance(state.managedWorkspaces.begin(), it));

        if (state.ownerWorkspace) {
            const auto ownerIt = std::find(state.managedWorkspaces.begin(), state.managedWorkspaces.end(), state.ownerWorkspace);
            if (ownerIt != state.managedWorkspaces.end())
                return static_cast<std::size_t>(std::distance(state.managedWorkspaces.begin(), ownerIt));
        }

        return state.managedWorkspaces.size();
    };
    const auto niriOverviewSlotForSource = [&](const PHLWINDOW& window, const PHLMONITOR& targetMonitor, const Rect& sourceGlobal, const Rect& baseGlobal,
                                               std::size_t windowIndex, bool allowPinned,
                                               std::optional<GestureAxis> overflowAxis) -> std::optional<WindowSlot> {
        if (!allowDirectNiriOverviewLayout)
            return std::nullopt;

        if (state.collectionPolicy.requestedScope == ScopeOverride::ForceAll)
            return std::nullopt;

        if (!niriModeEnabled() || !window || !targetMonitor || (static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED) && !allowPinned) || !window->m_workspace || !window->m_workspace->space() ||
            !isScrollingWorkspace(window->m_workspace))
            return std::nullopt;

        if (!state.collectionPolicy.onlyActiveWorkspace && window->m_workspace != state.ownerWorkspace)
            return std::nullopt;

        auto* const scrolling = scrollingAlgorithmForWorkspace(window->m_workspace);
        if (!scrolling || !scrolling->m_scrollingData)
            return std::nullopt;

        const Rect previewArea = overviewContentRectForMonitor(targetMonitor, state);
        if (previewArea.width <= 1.0 || previewArea.height <= 1.0)
            return std::nullopt;

        if (baseGlobal.width <= 1.0 || baseGlobal.height <= 1.0)
            return std::nullopt;

        const double scale = niriOverviewPreviewScale(previewArea, baseGlobal, config.maxPreviewScale, config.minSlotScale, overflowAxis);
        if (scale <= 0.0)
            return std::nullopt;

        const double scaledViewportWidth = baseGlobal.width * scale;
        const double scaledViewportHeight = baseGlobal.height * scale;
        const double viewportX = previewArea.x + (previewArea.width - scaledViewportWidth) * 0.5;
        const double viewportY = previewArea.y + (previewArea.height - scaledViewportHeight) * 0.5;
        const double targetWidth = sourceGlobal.width * scale;
        const double targetHeight = sourceGlobal.height * scale;
        const double targetCenterX = viewportX + (sourceGlobal.centerX() - baseGlobal.x) * scale;
        const double targetCenterY = viewportY + (sourceGlobal.centerY() - baseGlobal.y) * scale;
        const Rect targetLocal = makeRect(targetCenterX - targetWidth * 0.5, targetCenterY - targetHeight * 0.5, targetWidth, targetHeight);

        return WindowSlot{
            .index = windowIndex,
            .natural =
                {
                    sourceGlobal.x - targetMonitor->m_position.x,
                    sourceGlobal.y - targetMonitor->m_position.y,
                    sourceGlobal.width,
                    sourceGlobal.height,
                },
            .target = targetLocal,
            .scale = scale,
        };
    };
    const auto niriFloatingOverviewSlotForWindow = [&](const PHLWINDOW& window, const PHLMONITOR& targetMonitor, const Rect& sourceGlobal,
                                                       std::size_t windowIndex) -> std::optional<WindowSlot> {
        if (!isFloatingOverviewWindow(window))
            return std::nullopt;

        return niriOverviewSlotForSource(window, targetMonitor, sourceGlobal, niriFloatingOverviewBaseGlobalRect(targetMonitor), windowIndex, true, std::nullopt);
    };
    const auto niriScrollingOverviewSlotForWindow = [&](const PHLWINDOW& window, const PHLMONITOR& targetMonitor, const Rect& sourceGlobal,
                                                        std::size_t windowIndex, Rect& resolvedSourceGlobal) -> std::optional<WindowSlot> {
        const auto target = window ? window->layoutTarget() : nullptr;
        if (!target || target->floating())
            return std::nullopt;

        Rect sourceForOverview = sourceGlobal;
        Rect baseGlobal;
        std::optional<GestureAxis> overflowAxis;
        if (const auto rowGeometry = scrollingOverviewTapeRowGeometryForWindow(window, sourceGlobal, niriScrollingPreviewGap())) {
            sourceForOverview = rowGeometry->sourceGlobal;
            baseGlobal = rowGeometry->baseGlobal;
            overflowAxis = rowGeometry->primaryAxis;
        } else {
            const CBox workAreaBox = window && window->m_workspace && window->m_workspace->space() ? window->m_workspace->space()->workArea() : CBox{};
            baseGlobal = makeRect(workAreaBox.x, workAreaBox.y, workAreaBox.width, workAreaBox.height);
        }

        auto slot = niriOverviewSlotForSource(window, targetMonitor, sourceForOverview, baseGlobal, windowIndex, false, overflowAxis);
        if (slot)
            resolvedSourceGlobal = sourceForOverview;
        return slot;
    };

    for (const auto& workspace : state.managedWorkspaces)
        refreshWorkspaceLayoutSnapshot(workspace);

    std::unordered_set<Desktop::View::CGroup*> collapsedGroups;
    for (const auto& window : candidates) {
        if (groupPolicy == GroupedWindowsPolicy::Collapsed && window && window->grouping().group()) {
            if (window->grouping().group()->current() != window || !collapsedGroups.insert(window->grouping().group().get()).second)
                continue;
        }

        if (!shouldManageWindow(window, state))
            continue;

        if (m_searchActive && !m_searchNormalizedQuery.empty()) {
            bool matches = windowMatchesActiveSearch(window);
            if (!matches && groupPolicy == GroupedWindowsPolicy::Collapsed && window && window->grouping().group()) {
                matches = std::ranges::any_of(window->grouping().group()->windows(), [&](const PHLWINDOWREF& memberRef) {
                    return windowMatchesActiveSearch(memberRef.lock());
                });
            }
            if (!matches)
                continue;
        }

        const auto targetMonitor = preferredMonitorForWindow(window, state);
        if (!targetMonitor)
            continue;

        const bool useGoalGeometry = shouldUseGoalGeometryForStateSnapshot(window);
        const Rect naturalGlobal = stateSnapshotGlobalRectForWindow(window, useGoalGeometry);
        const Rect layoutGlobal = layoutAnchorGlobalRectForWindow(window, useGoalGeometry);
        const std::size_t windowIndex = state.windows.size();
        Rect directNiriSourceGlobal = naturalGlobal;
        std::optional<WindowSlot> directNiriSlot;
        bool directNiriFloatingOverlay = false;

        if (!TilesController::get() || !TilesController::get()->enabled(targetMonitor)) {
        const Rect floatingSourceGlobal = floatingOverviewSourceGlobalRectForWindow(window, renderGlobalRectForWindow(window, useGoalGeometry));
        directNiriSlot = niriFloatingOverviewSlotForWindow(window, targetMonitor, floatingSourceGlobal, windowIndex);
        if (directNiriSlot) {
            directNiriSourceGlobal = floatingSourceGlobal;
            directNiriFloatingOverlay = true;
        } else {
            const Rect scrollingSourceGlobal = scrollingOverviewSourceGlobalRectForWindow(window, naturalGlobal);
            Rect       resolvedScrollingSourceGlobal = scrollingSourceGlobal;
            directNiriSlot = niriScrollingOverviewSlotForWindow(window, targetMonitor, scrollingSourceGlobal, windowIndex, resolvedScrollingSourceGlobal);
            if (directNiriSlot)
                directNiriSourceGlobal = resolvedScrollingSourceGlobal;
        }

        }

        state.windows.push_back({
            .window = window,
            .targetMonitor = targetMonitor,
            .title = window->metadata().title(),
            .naturalGlobal = directNiriSlot ? directNiriSourceGlobal : naturalGlobal,
            .exitGlobal = directNiriSlot ? directNiriSourceGlobal : naturalGlobal,
            .previewAlphaWithoutActive = overviewPreviewAlphaForWindow(window, static_cast<bool>(window->grouping().group()), true),
            .isFloating = window->isFloating(),
            .isPinned = static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED),
            .isNiriFloatingOverlay = directNiriFloatingOverlay,
            .group = window->grouping().group(),
            .groupMembers = window->grouping().group() ? window->grouping().group()->windows() : std::vector<PHLWINDOWREF>{},
            .groupCurrentIndex = window->grouping().group() ? window->grouping().group()->getCurrentIdx() : 0,
            .collapsedGroup = groupPolicy == GroupedWindowsPolicy::Collapsed && static_cast<bool>(window->grouping().group()),
        });

        if (directNiriSlot) {
            auto& managed = state.windows.back();
            managed.slot = slotWithBorderOuterTarget(window, targetMonitor, *directNiriSlot);
            managed.targetGlobal = overviewContentTargetForSlot(window, targetMonitor, managed.slot);
            managed.relayoutFromGlobal = managed.targetGlobal;
            state.slots.push_back(managed.slot);
            ++directNiriOverviewWindowsByMonitor[targetMonitor->m_id];
            if (debugLogsEnabled() && directNiriOverviewWindowsByMonitor[targetMonitor->m_id] <= 8) {
                std::ostringstream out;
                out << "[hymission] niri " << (directNiriFloatingOverlay ? "floating overview overlay" : "scrolling overview direct")
                    << " window=" << debugWindowLabel(window)
                    << " floating=" << (window->isFloating() ? 1 : 0)
                    << " source=" << rectToString(directNiriSourceGlobal)
                    << " target=" << rectToString(managed.targetGlobal)
                    << " scale=" << directNiriSlot->scale;
                debugLog(out.str());
            }
            continue;
        }

        const Rect layoutOuterGlobal = overviewBorderOuterRectForWindow(window, layoutGlobal);
        // Expansion is applied after the stable base layout is computed.
        // Selection changes must not enlarge a reserved base slot.
        inputsByMonitor[targetMonitor->m_id].push_back(layoutInputForWindow(state, window,
                {
                    layoutOuterGlobal.x - targetMonitor->m_position.x,
                    layoutOuterGlobal.y - targetMonitor->m_position.y,
                    layoutOuterGlobal.width,
                    layoutOuterGlobal.height,
                }, windowIndex, rowGroupForWindow(window)));
    }

    std::vector<PHLMONITOR> activeParticipatingMonitors;
    std::vector<OverviewLayoutRegion> layoutRegions;
    const std::vector<WindowInput> emptyInputs;
    for (const auto& candidateMonitor : state.participatingMonitors) {
        if (!candidateMonitor)
            continue;

        const auto inputsIt = inputsByMonitor.find(candidateMonitor->m_id);
        const auto directIt = directNiriOverviewWindowsByMonitor.find(candidateMonitor->m_id);
        const bool hasDirectNiriOverviewWindows = directIt != directNiriOverviewWindowsByMonitor.end() && directIt->second > 0;
        const bool hasStripWorkspace = workspaceStripEnabled(state) && static_cast<bool>(candidateMonitor->m_activeWorkspace);
        const bool keepMonitor = keepEmptyParticipatingMonitors && (overrideForMonitor(candidateMonitor) || m_searchActive);
        if ((inputsIt == inputsByMonitor.end() || inputsIt->second.empty()) && !hasDirectNiriOverviewWindows && !keepMonitor && !hasStripWorkspace)
            continue;

        activeParticipatingMonitors.push_back(candidateMonitor);
        const auto& monitorInputs = inputsIt == inputsByMonitor.end() ? emptyInputs : inputsIt->second;

        const auto computeRegion = [&](const std::vector<WindowInput>& inputs, const Rect& area, uint64_t tile, const PHLWORKSPACE& workspace) {
            const OverviewLayoutRegion region{static_cast<std::int64_t>(candidateMonitor->m_id), tile,
                state.collectionPolicy.onlyActiveWorkspace && workspace ? std::optional<std::int64_t>(workspaceKey(workspace)) : std::nullopt};
            layoutRegions.push_back(region);
            return state.layoutSession.compute(region, inputs, area, config);
        };

        if (auto* tiles=TilesController::get();state.collectionPolicy.onlyActiveWorkspace && tiles && tiles->enabled(candidateMonitor)) {
            for (const auto& view:tiles->views(candidateMonitor)) {
                std::vector<WindowInput> inputs;
                for (const auto& input:monitorInputs) if (input.index<state.windows.size() && tiles->preferredTile(state.windows[input.index].window->m_workspace,candidateMonitor)==view.id) inputs.push_back(input);
                const auto* override = overrideForMonitor(candidateMonitor);
                const auto workspace = override && override->tileId == view.id ? override->workspace : view.workspace;
                const auto slots=computeRegion(inputs,tileContentRect(candidateMonitor,view.id,state),view.id,workspace);
                for (const auto& slot:slots) if (slot.index<state.windows.size()) {
                    auto& managed=state.windows[slot.index]; managed.slot=slot;
                    managed.targetGlobal=overviewContentTargetForSlot(managed.window,candidateMonitor,slot);
                    managed.relayoutFromGlobal=managed.targetGlobal; state.slots.push_back(slot);
                }
            }
            continue;
        }
        const Rect previewArea = overviewContentRectForMonitor(candidateMonitor, state);
        const auto* override = overrideForMonitor(candidateMonitor);
        const auto workspace = override ? override->workspace : candidateMonitor->m_activeWorkspace;
        const auto slots = computeRegion(monitorInputs, previewArea, 0, workspace);
        for (const auto& slot : slots) {
            if (slot.index >= state.windows.size())
                continue;

            auto& managed = state.windows[slot.index];
            if (managed.targetMonitor != candidateMonitor)
                continue;

            managed.slot = slot;
            managed.targetGlobal = overviewContentTargetForSlot(managed.window, candidateMonitor, slot);
            managed.relayoutFromGlobal = managed.targetGlobal;
            state.slots.push_back(slot);
        }
    }

    state.layoutSession.retainRegions(layoutRegions);

    const auto settleNiriFloatingOverlayOverlaps = [&]() {
        const double gap = std::max(2.0, std::min(12.0, std::min(config.columnSpacing, config.rowSpacing) * 0.25));
        for (const auto& candidateMonitor : activeParticipatingMonitors) {
            if (!candidateMonitor)
                continue;

            std::vector<std::size_t> floatingIndexes;
            for (std::size_t index = 0; index < state.windows.size(); ++index) {
                const auto& managed = state.windows[index];
                if (managed.targetMonitor == candidateMonitor && managed.isNiriFloatingOverlay)
                    floatingIndexes.push_back(index);
            }

            if (floatingIndexes.empty())
                continue;

            const Rect boundsLocal = overviewContentRectForMonitor(candidateMonitor, state);
            const Rect boundsGlobal =
                makeRect(candidateMonitor->m_position.x + boundsLocal.x, candidateMonitor->m_position.y + boundsLocal.y, boundsLocal.width, boundsLocal.height);
            if (boundsGlobal.width <= 1.0 || boundsGlobal.height <= 1.0)
                continue;

            std::size_t staticObstacleCount = 0;
            std::vector<Rect> placedFloatingRects;
            placedFloatingRects.reserve(floatingIndexes.size());
            for (const auto& managed : state.windows) {
                if (managed.targetMonitor == candidateMonitor && !managed.isNiriFloatingOverlay)
                    ++staticObstacleCount;
            }

            std::stable_sort(floatingIndexes.begin(), floatingIndexes.end(), [&](std::size_t lhs, std::size_t rhs) {
                const Rect& lhsRect = state.windows[lhs].targetGlobal;
                const Rect& rhsRect = state.windows[rhs].targetGlobal;
                const double lhsArea = lhsRect.width * lhsRect.height;
                const double rhsArea = rhsRect.width * rhsRect.height;
                const auto   lhsAffinity = edgeMotionAffinityForRect(lhsRect, boundsGlobal);
                const auto   rhsAffinity = edgeMotionAffinityForRect(rhsRect, boundsGlobal);
                const double lhsAnchor = lhsAffinity.corner * 4.0 + std::max(lhsAffinity.verticalEdge, lhsAffinity.horizontalEdge) * 2.0;
                const double rhsAnchor = rhsAffinity.corner * 4.0 + std::max(rhsAffinity.verticalEdge, rhsAffinity.horizontalEdge) * 2.0;
                if (std::abs(lhsAnchor - rhsAnchor) > 0.01)
                    return lhsAnchor > rhsAnchor;
                if (std::abs(lhsArea - rhsArea) > 1.0)
                    return lhsArea > rhsArea;
                return lhs < rhs;
            });

            const auto overlapArea = [](const Rect& lhs, const Rect& rhs) {
                const double x1 = std::max(lhs.x, rhs.x);
                const double y1 = std::max(lhs.y, rhs.y);
                const double x2 = std::min(lhs.x + lhs.width, rhs.x + rhs.width);
                const double y2 = std::min(lhs.y + lhs.height, rhs.y + rhs.height);
                if (x2 <= x1 || y2 <= y1)
                    return 0.0;
                return (x2 - x1) * (y2 - y1);
            };

            const auto totalOverlapArea = [&](const Rect& target, const std::vector<Rect>& obstacles) {
                double overlap = 0.0;
                for (const auto& obstacle : obstacles)
                    overlap += overlapArea(target, obstacle);
                return overlap;
            };

            struct FloatingResolveResult {
                Rect   target;
                double scale = 1.0;
                double overlap = 0.0;
            };

            const auto resolveFloatingTarget = [&](const Rect& desired, const std::vector<Rect>& obstacles, double currentSlotScale) -> FloatingResolveResult {
                const Rect clampedDesired = clampRectInside(desired, boundsGlobal);
                if (obstacles.empty())
                    return {.target = clampedDesired, .scale = 1.0, .overlap = 0.0};

                std::vector<Rect> candidates;
                std::vector<double> candidateScales;
                candidates.reserve(128);
                candidateScales.reserve(128);
                const auto appendCandidate = [&](const Rect& candidate, double scale) {
                    const Rect clamped = clampRectInside(candidate, boundsGlobal);
                    if (std::ranges::any_of(candidates, [&](const Rect& existing) { return rectApproxEqual(existing, clamped, 0.5); }))
                        return;
                    candidates.push_back(clamped);
                    candidateScales.push_back(scale);
                };

                const double absoluteScaleFloor = std::max(0.30, config.minSlotScale);
                const double scaleFloorBySlot = currentSlotScale > 0.001 ? absoluteScaleFloor / currentSlotScale : 0.72;
                const double scaleFloorByReadableSize =
                    config.minPreviewShortEdge / std::max(1.0, std::min(clampedDesired.width, clampedDesired.height));
                const double scaleFloor = std::min(1.0, std::max({0.52, scaleFloorBySlot, scaleFloorByReadableSize}));

                std::vector<double> scales;
                scales.push_back(1.0);
                for (double scale = 0.96; scale > scaleFloor + 0.001; scale -= 0.04)
                    scales.push_back(scale);
                if (scales.back() > scaleFloor + 0.001)
                    scales.push_back(scaleFloor);

                std::vector<std::pair<double, double>> baseOffsets;
                baseOffsets.push_back({0.0, 0.0});
                const double maxNudge = std::max(8.0, std::min(72.0, std::min(boundsGlobal.width, boundsGlobal.height) * 0.04));
                for (double radius : {gap, gap * 2.0, 16.0, 32.0, maxNudge}) {
                    if (radius <= 0.5 || radius > maxNudge + 0.5)
                        continue;
                    baseOffsets.push_back({radius, 0.0});
                    baseOffsets.push_back({-radius, 0.0});
                    baseOffsets.push_back({0.0, radius});
                    baseOffsets.push_back({0.0, -radius});
                    const double diagonal = radius * 0.70710678118;
                    baseOffsets.push_back({diagonal, diagonal});
                    baseOffsets.push_back({diagonal, -diagonal});
                    baseOffsets.push_back({-diagonal, diagonal});
                    baseOffsets.push_back({-diagonal, -diagonal});
                }

                for (const double scale : scales) {
                    const double width = clampedDesired.width * scale;
                    const double height = clampedDesired.height * scale;
                    const Rect   scaledDesired =
                        makeRect(clampedDesired.centerX() - width * 0.5, clampedDesired.centerY() - height * 0.5, width, height);
                    std::vector<std::pair<double, double>> offsets = baseOffsets;
                    const auto appendOffset = [&](double dx, double dy) {
                        offsets.push_back({dx, dy});
                    };
                    std::vector<double> candidateXs;
                    std::vector<double> candidateYs;
                    candidateXs.reserve(obstacles.size() * 3 + 4);
                    candidateYs.reserve(obstacles.size() * 3 + 4);
                    const auto appendX = [&](double x) {
                        if (!std::ranges::any_of(candidateXs, [&](double existing) { return std::abs(existing - x) <= 0.5; }))
                            candidateXs.push_back(x);
                    };
                    const auto appendY = [&](double y) {
                        if (!std::ranges::any_of(candidateYs, [&](double existing) { return std::abs(existing - y) <= 0.5; }))
                            candidateYs.push_back(y);
                    };
                    appendX(scaledDesired.x);
                    appendX(boundsGlobal.x);
                    appendX(boundsGlobal.x + boundsGlobal.width - width);
                    appendY(scaledDesired.y);
                    appendY(boundsGlobal.y);
                    appendY(boundsGlobal.y + boundsGlobal.height - height);
                    for (const auto& obstacle : obstacles) {
                        appendX(obstacle.x - width - gap);
                        appendX(obstacle.x + obstacle.width + gap);
                        appendX(obstacle.centerX() - width * 0.5);
                        appendY(obstacle.y - height - gap);
                        appendY(obstacle.y + obstacle.height + gap);
                        appendY(obstacle.centerY() - height * 0.5);
                        if (!rectsOverlap(scaledDesired, obstacle))
                            continue;

                        const double moveRight = obstacle.x + obstacle.width - scaledDesired.x;
                        const double moveLeft = obstacle.x - (scaledDesired.x + scaledDesired.width);
                        const double moveDown = obstacle.y + obstacle.height - scaledDesired.y;
                        const double moveUp = obstacle.y - (scaledDesired.y + scaledDesired.height);

                        appendOffset(moveRight, 0.0);
                        appendOffset(moveLeft, 0.0);
                        appendOffset(0.0, moveDown);
                        appendOffset(0.0, moveUp);
                        appendOffset(moveRight, moveDown);
                        appendOffset(moveRight, moveUp);
                        appendOffset(moveLeft, moveDown);
                        appendOffset(moveLeft, moveUp);
                    }
                    for (const auto& [dx, dy] : offsets) {
                        appendCandidate(makeRect(clampedDesired.centerX() + dx - width * 0.5, clampedDesired.centerY() + dy - height * 0.5, width, height), scale);
                    }
                    for (const double x : candidateXs) {
                        for (const double y : candidateYs)
                            appendCandidate(makeRect(x, y, width, height), scale);
                    }
                }

                const bool desiredOnRight = desired.centerX() >= boundsGlobal.centerX();
                const bool desiredOnBottom = desired.centerY() >= boundsGlobal.centerY();
                const double boundsDiag2 = boundsGlobal.width * boundsGlobal.width + boundsGlobal.height * boundsGlobal.height;

                FloatingResolveResult best{
                    .target = clampedDesired,
                    .scale = 1.0,
                    .overlap = totalOverlapArea(clampedDesired, obstacles),
                };
                double bestScore = std::numeric_limits<double>::max();
                for (std::size_t candidateIndex = 0; candidateIndex < candidates.size(); ++candidateIndex) {
                    const auto& candidate = candidates[candidateIndex];
                    const double scale = candidateIndex < candidateScales.size() ? candidateScales[candidateIndex] : 1.0;
                    const double motionDistance2 = edgeAwareMotionDistance2(desired, candidate, boundsGlobal);
                    const double totalOverlap = totalOverlapArea(candidate, obstacles);
                    const double shrink = std::max(0.0, 1.0 - scale);

                    double score = motionDistance2 + shrink * shrink * 45000.0;
                    if ((candidate.centerX() >= boundsGlobal.centerX()) != desiredOnRight)
                        score += boundsDiag2 * 4.0;
                    if ((candidate.centerY() >= boundsGlobal.centerY()) != desiredOnBottom)
                        score += boundsDiag2;

                    if (totalOverlap < best.overlap - 0.5 || (std::abs(totalOverlap - best.overlap) <= 0.5 && score < bestScore)) {
                        best = {.target = candidate, .scale = scale, .overlap = totalOverlap};
                        bestScore = score;
                    }
                }

                return best;
            };

            for (const auto index : floatingIndexes) {
                const Rect desired = state.windows[index].targetGlobal;
                const auto resolved = resolveFloatingTarget(desired, placedFloatingRects, state.windows[index].slot.scale);
                const Rect target = resolved.target;

                if (!rectApproxEqual(target, desired, 0.5) || std::abs(resolved.scale - 1.0) > 0.001) {
                    auto& managed = state.windows[index];
                    managed.targetGlobal = target;
                    managed.relayoutFromGlobal = target;
                    managed.slot.target =
                        rectToMonitorLocal(overviewBorderOuterRectForWindow(managed.window, managed.targetGlobal), candidateMonitor);
                    managed.slot.scale *= resolved.scale;
                    for (auto& slot : state.slots) {
                        if (slot.index == index) {
                            slot = managed.slot;
                            break;
                        }
                    }

                    if (debugLogsEnabled()) {
                        std::ostringstream out;
                        out << "[hymission] niri floating overview adjust window=" << debugWindowLabel(managed.window)
                            << " desired=" << rectToString(desired)
                            << " target=" << rectToString(target)
                            << " scaleAdjust=" << resolved.scale
                            << " remainingOverlap=" << resolved.overlap
                            << " staticObstaclesIgnored=" << staticObstacleCount
                            << " floatingObstacles=" << placedFloatingRects.size();
                        debugLog(out.str());
                    }
                }

                placedFloatingRects.push_back(inflateRect(overviewBorderOuterRectForWindow(state.windows[index].window, state.windows[index].targetGlobal), gap, gap));
            }
        }
    };
    settleNiriFloatingOverlayOverlaps();

    state.participatingMonitors = std::move(activeParticipatingMonitors);
    buildWorkspaceStripEntries(state);
    if (auto* tiles = TilesController::get()) {
        for (const auto& candidate : state.participatingMonitors) {
            if (!tiles->enabled(candidate))
                continue;
            const auto* override = overrideForMonitor(candidate);
            for (const auto& view : tiles->views(candidate)) {
                const auto workspace = override && override->tileId == view.id ? override->workspace : view.workspace;
                state.tileLayouts.push_back({candidate, view.id, workspace, tileContentRect(candidate, view.id, state)});
            }
        }
    }
    applyOffscreenOpenAnimationEndpoints(state);

    const auto selectionTarget = preferredSelectedWindow ? preferredSelectedWindow : focusedWindow;
    const auto representsWindow = [](const ManagedWindow& managed, const PHLWINDOW& target) {
        return managed.window == target || (managed.collapsedGroup && managed.group && target && managed.group->has(target));
    };
    for (std::size_t index = 0; index < state.windows.size(); ++index) {
        if (representsWindow(state.windows[index], selectionTarget)) {
            state.selectedIndex = index;
            break;
        }
    }

    if (!state.selectedIndex) {
        for (std::size_t index = 0; index < state.windows.size(); ++index) {
            if (representsWindow(state.windows[index], focusedWindow)) {
                state.selectedIndex = index;
                break;
            }
        }
    }

    if (!state.selectedIndex && !state.windows.empty())
        state.selectedIndex = 0;

    if (state.selectedIndex && *state.selectedIndex < state.windows.size())
        state.focusDuringOverview = state.windows[*state.selectedIndex].window;
    else
        state.focusDuringOverview = focusedWindow;

    return state;
}

void OverviewController::setDamageTrackingOverride(bool disable) {
    if (disable) {
        if (m_damageTrackingOverridden)
            return;

        m_damageTrackingBackup = getConfigInt(m_handle, "debug:damage_tracking", 2);
        if (m_damageTrackingBackup == 0)
            return;

        const auto err = setConfigKeyword("debug:damage_tracking", "0");
        if (!err.empty()) {
            notify("[hymission] failed to disable debug:damage_tracking", CHyprColor(1.0, 0.2, 0.2, 1.0), 4000);
            return;
        }

        m_damageTrackingOverridden = true;
        if (debugLogsEnabled())
            debugLog("[hymission] disabled debug:damage_tracking");
        return;
    }

    if (!m_damageTrackingOverridden)
        return;

    const auto err = setConfigKeyword("debug:damage_tracking", std::to_string(m_damageTrackingBackup));
    if (!err.empty()) {
        notify("[hymission] failed to restore debug:damage_tracking", CHyprColor(1.0, 0.2, 0.2, 1.0), 4000);
        return;
    }
    m_damageTrackingOverridden = false;
    if (debugLogsEnabled()) {
        std::ostringstream out;
        out << "[hymission] restored debug:damage_tracking=" << m_damageTrackingBackup;
        debugLog(out.str());
    }
}

} // namespace hymission
