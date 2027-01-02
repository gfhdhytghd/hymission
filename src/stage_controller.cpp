#include "native_function_lookup.hpp"
#include "hook_broker.hpp"
#include "hook_abi.hpp"
#include "corner_radii.hpp"
#include "stage_controller.hpp"
#include "numeric_config.hpp"
#include "stage_logic.hpp"
#include "stage_edge_effect.hpp"
#include "tiles_controller.hpp"
#include "hook_attempt.hpp"
#include "hook_symbols.hpp"
#include "input_guard.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iterator>
#include <optional>
#include <limits>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <linux/input-event-codes.h>

// Collect only the passes appended by a window render. Avoid hooking
// CRenderPass::add, which other plugins (including Viewflow) also intercept.
#include <hyprland/src/render/pass/PassElement.hpp>
#define private public
#include <hyprland/src/render/pass/Pass.hpp>
#undef private

#include <hyprland/src/Compositor.hpp>
#include <hyprland/src/animation/WorkspaceAnimationController.hpp>
#include <hyprland/src/config/ConfigManager.hpp>
#include <hyprland/src/config/ConfigValue.hpp>
#include <hyprland/src/config/shared/complex/ComplexDataTypes.hpp>
#include <hyprland/src/config/shared/complex/CornersData.hpp>
#include <hyprland/src/desktop/state/FocusState.hpp>
#include <hyprland/src/desktop/state/GlobalWindowController.hpp>
#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/desktop/state/Fadeout.hpp>
#include <hyprland/src/desktop/state/FadingOutState.hpp>
#include <hyprland/src/desktop/state/ViewHitTester.hpp>
#include <hyprland/src/desktop/state/ViewState.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/view/WLSurface.hpp>
#include <hyprland/src/protocols/core/Compositor.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/layout/LayoutManager.hpp>
#include <hyprland/src/layout/target/Target.hpp>
#include <hyprland/src/seat/SeatManager.hpp>
#include <hyprland/src/sessionLock/SessionLockManager.hpp>

#include <hyprland/src/eventLoop/EventLoopManager.hpp>
#include <hyprland/src/fullscreen/FullscreenController.hpp>
#include <hyprland/src/output/Damage.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/render/OpenGL.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/render/pass/PassElement.hpp>
#include <hyprland/src/render/pass/RendererHintsPassElement.hpp>
#include <hyprland/src/render/pass/RectPassElement.hpp>
#include <hyprland/src/render/pass/TexPassElement.hpp>
#include <hyprland/src/state/MonitorState.hpp>
#include <hyprland/src/state/workspace/State.hpp>
#include <hyprland/src/debug/log/Logger.hpp>
#include <hyprutils/utils/ScopeGuard.hpp>

// CSpace has no plugin work-area contributor API. Change only its freshly
// computed boxes after the original function, never monitor/bar reservations.
#define private public
#include <hyprland/src/layout/space/Space.hpp>
#include <hyprland/src/layout/algorithm/tiled/scrolling/ScrollingAlgorithm.hpp>
#include <hyprland/src/input/UnifiedWorkspaceSwipeGesture.hpp>
#include "overview_controller.hpp"
#undef private

#define private public
#include <hyprland/src/render/ElementRenderer.hpp>
#undef private

#include <hyprland/src/layout/algorithm/Algorithm.hpp>
#include <hyprland/src/layout/supplementary/WorkspaceAlgoMatcher.hpp>

#include "state_json.hpp"

#include <hyprland/src/desktop/view/window/WindowGroupMembership.hpp>
#include <hyprland/src/desktop/view/window/WindowMetadata.hpp>
#include <hyprland/src/desktop/view/window/WindowPresentation.hpp>
#include "workspace_key.hpp"

#include "render_context.hpp"
#include "decoration_gradient.hpp"

namespace hymission {

namespace {
using Clock = std::chrono::steady_clock;

stage::PreviewLayer previewLayer(const PHLWINDOW& window) {
    return stage::previewLayer(window->m_workspace && Fullscreen::controller()->hasFullscreen(window->m_workspace),
        Fullscreen::controller()->isFullscreen(window), window->isFloating(), window->isAllowedOverFullscreen());
}

bool scrollingWorkspace(const PHLWORKSPACE& workspace) {
    if (!workspace || (workspace->type() == Workspace::eWorkspaceType::SPECIAL) || Fullscreen::controller()->hasFullscreen(workspace) || !workspace->space())
        return false;
    const auto algorithm = workspace->space()->algorithm();
    return algorithm && algorithm->tiledAlgo() &&
        Layout::Supplementary::algoMatcher()->getNameForTiledAlgo(&typeid(*algorithm->tiledAlgo())) == "scrolling";
}

Layout::Tiled::CScrollingAlgorithm* scrollingAlgorithm(const PHLWORKSPACE& workspace) {
    return scrollingWorkspace(workspace) ? dynamic_cast<Layout::Tiled::CScrollingAlgorithm*>(workspace->space()->algorithm()->tiledAlgo().get()) : nullptr;
}

// Several scrolling columns: Stage preserves pixel widths in a narrowed viewport.
// A covering fullscreen window makes the workspace non-scrolling for Stage.
bool pushesScrollingTape(const PHLWORKSPACE& workspace) {
    auto* algorithm = scrollingAlgorithm(workspace);
    const auto* data = algorithm ? algorithm->m_scrollingData.get() : nullptr;
    const std::size_t columns = data ? data->columns.size() : 0;
    const bool horizontal = data && data->controller && data->controller->isPrimaryHorizontal();
    return stage::pushScrollingTape(algorithm != nullptr, horizontal, columns, false);
}

std::vector<SP<Layout::Tiled::SColumnData>> scrollingColumns(const PHLWORKSPACE& workspace) {
    auto* algorithm = scrollingAlgorithm(workspace);
    return algorithm && algorithm->m_scrollingData ? algorithm->m_scrollingData->columns : std::vector<SP<Layout::Tiled::SColumnData>>{};
}

bool scrollingTiled(const PHLWINDOW& window) {
    return window && !window->isFloating() && !static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED) && scrollingWorkspace(window->m_workspace);
}

Rect rect(const CBox& box) { return {box.x, box.y, box.w, box.h}; }
CBox box(const Rect& rect) { return {rect.x, rect.y, rect.width, rect.height}; }

Rect flightBounds(const PHLMONITOR& monitor) {
    static auto gapsOut = CConfigValue<Config::IComplexConfigValue>("general:gaps_out");
    const auto& gap = *static_cast<Config::CCssGapData*>(gapsOut.ptr());
    const double left = std::clamp(static_cast<double>(gap.m_left), 0.0, monitor->m_size.x);
    const double top = std::clamp(static_cast<double>(gap.m_top), 0.0, monitor->m_size.y);
    const double right = std::clamp(static_cast<double>(gap.m_right), 0.0, monitor->m_size.x - left);
    const double bottom = std::clamp(static_cast<double>(gap.m_bottom), 0.0, monitor->m_size.y - top);
    return {monitor->m_position.x + left, monitor->m_position.y + top,
            monitor->m_size.x - left - right, monitor->m_size.y - top - bottom};
}

long setting(const char* suffix, long fallback) {
    const auto value = Config::mgr()->getConfigValue(std::string("plugin:hymission:") + suffix);
    if (!value.dataptr || !value.type)
        return fallback;
    if (*value.type == typeid(bool))
        return **reinterpret_cast<bool* const*>(value.dataptr);
    if (*value.type == typeid(Config::INTEGER))
        return **reinterpret_cast<Config::INTEGER* const*>(value.dataptr);
    return fallback;
}

double numberSetting(const char* key, double fallback, double minimum = 0.0, double maximum = 1000000.0) {
    const auto value = Config::mgr()->getConfigValue(key);
    if (!value.dataptr || !value.type)
        return fallback;
    if (*value.type == typeid(Config::FLOAT))
        return finiteConfig(**reinterpret_cast<Config::FLOAT* const*>(value.dataptr), fallback, minimum, maximum);
    if (*value.type == typeid(bool))
        return **reinterpret_cast<bool* const*>(value.dataptr) ? 1 : 0;
    if (*value.type == typeid(Config::INTEGER))
        return finiteConfig(**reinterpret_cast<Config::INTEGER* const*>(value.dataptr), fallback, minimum, maximum);
    return fallback;
}

Math::SCornerRadii previewRadii(const CBox& box) {
    static auto systemRounding = CConfigValue<Config::IComplexConfigValue>("decoration:rounding");
    const auto configured = numberSetting("plugin:hymission:stage_window_rounding", -1, -1, 4096);
    const Math::SCornerRadii system{*static_cast<Config::CCornersData*>(systemRounding.ptr())};
    return mapCornerRadii(system, [&](float radius) {
        return stage::previewRounding(configured, radius, box.w, box.h);
    });
}

CBox baseArea(const PHLMONITOR& monitor) {
    return monitor->m_reservedArea.apply(CBox{monitor->m_position, monitor->m_size});
}

bool sameBox(const CBox& a, const CBox& b) {
    return a.pos() == b.pos() && a.size() == b.size();
}

void stopTimer(SP<EventLoop::CEventLoopTimer>& timer) {
    if (!timer)
        return;
    timer->cancel();
    if (EventLoop::mgr())
        EventLoop::mgr()->removeTimer(timer);
    timer.reset();
}

// Draw through the render pass so later passes do not overwrite immediate GL
// output. The callback never starts an offscreen render inside the main pass.
class StagePassElement final : public IPassElement {
  public:
    StagePassElement(std::function<void()> draw, const CBox& bounds) : m_draw(std::move(draw)), m_bounds(bounds) {}
    std::vector<UP<IPassElement>> draw(Render::CRenderContext& ctx) override {
        RenderContextScope contextScope{ctx};
        m_draw();
        return {};
    }
    bool needsLiveBlur(Render::CRenderContext& ctx) override { return true; }
    bool needsPrecomputeBlur(Render::CRenderContext& ctx) override { return false; }
    bool undiscardable(Render::CRenderContext& ctx) override { return true; }
    bool disableSimplification(Render::CRenderContext& ctx) override { return false; }
    const char* passName() override { return "HymissionStage"; }
    ePassElementType type() override { return EK_CUSTOM; }
    std::optional<CBox> boundingBox(Render::CRenderContext& ctx) override { return m_bounds; }
    CRegion opaqueRegion(Render::CRenderContext& ctx) override { return {}; }
  private:
    std::function<void()> m_draw;
    CBox m_bounds;
};

// Preserve native window passes (decorations, subsurfaces and popups included),
// but make their opaque region conservative: the viewport edge can be transparent.
class StageWindowPassElement final : public IPassElement {
  public:
    using Elements = std::vector<UP<IPassElement>>;
    StageWindowPassElement(Elements elements, std::function<void(Elements&)> draw, const CBox& bounds) :
        m_elements(std::move(elements)), m_draw(std::move(draw)), m_bounds(bounds) {}
    std::vector<UP<IPassElement>> draw(Render::CRenderContext& ctx) override {
        RenderContextScope contextScope{ctx};
        m_draw(m_elements);
        return {};
    }
    void discard(Render::CRenderContext& ctx) override { for (auto& element : m_elements) element->discard(ctx); }
    bool needsLiveBlur(Render::CRenderContext& ctx) override { return true; }
    bool needsPrecomputeBlur(Render::CRenderContext& ctx) override {
        return std::ranges::any_of(m_elements, [&](const auto& element) { return element->needsPrecomputeBlur(ctx); });
    }
    bool undiscardable(Render::CRenderContext& ctx) override { return true; }
    const char* passName() override { return "HymissionScrollingWindow"; }
    ePassElementType type() override { return EK_CUSTOM; }
    std::optional<CBox> boundingBox(Render::CRenderContext& ctx) override { return m_bounds; }
    CRegion opaqueRegion(Render::CRenderContext& ctx) override { return {}; }
  private:
    Elements m_elements;
    std::function<void(Elements&)> m_draw;
    CBox m_bounds;
};
} // namespace

struct StageController::Impl {
    struct Preview {
        PHLWINDOWREF window;
        CBox target;
        CBox natural;
    };
    struct CapturePreview {
        PHLWINDOWREF window;
        CBox selection;
        CBox clip;
        double rounding = 0;
    };
    struct Flight {
        Preview preview;
        CBox from;
        CBox to;
        Math::SCornerRadii fromRadius;
        Math::SCornerRadii toRadius;
        bool dropToCard = false;
        bool offscreen = false;
        std::optional<stage::EdgeViewport> fromViewport;
        std::optional<stage::EdgeViewport> toViewport;
        bool edgeTransfer = false;
        bool desktopDecorations = false;
        bool nativeDestination = false;
        bool previewOnly = false; // Returning a card ghost must not hide its real desktop.

        Math::SCornerRadii roundingAt(double progress) const {
            const double eased = stage::transitionProgress(progress, 1);
            const auto interpolate = [=](float from, float to) {
                return static_cast<float>(from + (to - from) * eased);
            };
            return {
                interpolate(fromRadius.topLeft, toRadius.topLeft),
                interpolate(fromRadius.topRight, toRadius.topRight),
                interpolate(fromRadius.bottomRight, toRadius.bottomRight),
                interpolate(fromRadius.bottomLeft, toRadius.bottomLeft),
            };
        }
    };
    struct DragHover {
        PHLWINDOWREF window;
        PHLMONITORREF monitor;
        PHLWORKSPACEREF workspace;
        WorkspaceKey syntheticId = 0;
        CBox from;
        CBox to;
        Clock::time_point start;
        bool returningToNative = false;
        stage::EdgeViewport fromViewport;
        stage::EdgeViewport toViewport;
        bool onDesktop = false;
        bool edgeTransfer = false;
        bool tiled = false;
    };
    struct Card {
        PHLWORKSPACEREF workspace;
        std::vector<Preview> previews;
        bool dirty = true;
        bool previewsReady = false;
        double shift = 0;
        Clock::time_point shiftStart;
        // Drag-reorder preview: offset from the card's own slot to the slot it
        // previews, animated from previewFrom to previewTo.
        double previewFrom = 0;
        double previewTo = 0;
        Clock::time_point previewStart;
        WorkspaceKey syntheticId = 0; // > 0: transparent empty slot for a workspace that does not exist yet
    };
    struct Screen {
        PHLMONITORREF monitor;
        PHLWORKSPACEREF workspace;
        tiles::Id tile = 0;
        CBox base;
        stage::Geometry geometry;
        std::vector<Card> cards;
        std::vector<CapturePreview> capturePreviews;
        double scroll = 0;
        float scale = 1;
        int transform = 0;
        WorkspaceKey active = WORKSPACE_INVALID;
        std::optional<double> frozenWidth;
        SP<Render::IFramebuffer> background;
        std::string backgroundError;
        Clock::time_point backgroundRendered{};
        std::optional<std::size_t> reorderHover;
        // Slot the lifted card previews (drag reorder); reorderHover is its source.
        std::optional<std::size_t> reorderTo;
        bool covered = false;
        bool pushScrollingTape = false; // active workspace's columns keep their pixel widths
        std::vector<WP<Layout::Tiled::SColumnData>> pushedColumns;
        bool suspended = false;
        bool revealFromBottom = false;
        double shown = 1;
        double slideFrom = 1;
        Clock::time_point slideStart = Clock::now();
        std::optional<std::size_t> hovered;
        std::vector<Flight> flights;
        Clock::time_point flightStart;
        double flightDuration = 300;
        bool right = false;
        bool paneTransition = false;
        std::vector<Card> departingCards;
        stage::Geometry departingGeometry;
        double departingScroll = 0;
        bool departingRight = false;
        Clock::time_point paneStart;
        double paneDuration = 300;
        Clock::time_point frameSampleStart = Clock::now();
        Clock::time_point lastFrame;
        unsigned frameCount = 0;
        double previewRenderFPS = 0;
    };
    struct Swipe {
        Input::CUnifiedWorkspaceSwipeGesture* native = nullptr;
        PHLMONITORREF monitor;
        tiles::Id tile = 0;
        PHLWORKSPACEREF origin;
        PHLWORKSPACEREF target;
        WorkspaceKey requestedTarget = WORKSPACE_INVALID;
        Screen visual;
        bool prepared = false;
        bool released = false;
        bool committed = false;
        bool targetCovered = false;
        bool sourceCovered = false;
        bool cancelled = false;
        double progress = 0;
        double releaseFrom = 0;
        double releaseTo = 0;
        double releaseDuration = 0;
        double settleProgress = 0;
        Clock::time_point releaseStart;
    };

    using RecheckFn = void (*)(Layout::CSpace*);
    using DragEndFn = bool (*)(Layout::Supplementary::CDragStateController*);
    using WindowFocusFn = void (*)(Desktop::CFocusState*, PHLWINDOW, Desktop::eFocusReason, SP<CWLSurfaceResource>);
    using ScrollFocusFn = void (*)(Layout::Tiled::CScrollingAlgorithm*, SP<Layout::ITarget>, Layout::Tiled::CScrollingAlgorithm::eInputMode);
    using WindowAtFn = PHLWINDOW (*)(const Desktop::CViewHitTester*, const Vector2D&, uint16_t, PHLWINDOW);
    using RoundingFn = Math::SCornerRadii (*)(Desktop::View::CWindowPresentation*);
    using RenderWindowFn = void (*)(Render::IHyprRenderer*, Render::CRenderContext&, PHLWINDOW, PHLMONITOR, const Render::SWindowRenderPresentation&, const Time::steady_tp&, bool, Render::eRenderPassMode, bool, bool);
    using ShouldBlurFn = bool (*)(const Desktop::View::CWindow*, const Render::SWindowRenderPresentation&);
    using SurfaceBoxFn = CBox (*)(CSurfacePassElement*);
    using SurfaceVisibleFn = CRegion (*)(CSurfacePassElement*, Render::CRenderContext&, bool&);
    using SurfaceUVFn = void (*)(Render::IElementRenderer*, Render::CRenderContext&, PHLWINDOW, SP<CWLSurfaceResource>, PHLMONITOR, bool, const Vector2D&, bool);
    using AddPassFn = void (*)(Render::CRenderContext&, UP<IPassElement>&&);
    using WorkspaceAnimationFn = void (*)(PHLWORKSPACE, Animation::Workspace::eAnimationType, bool, bool, std::optional<std::string>);
    using ChangeWorkspaceFn = void (*)(Monitor::CMonitor*, const PHLWORKSPACE&, Monitor::eWorkspaceChangeProps);
    using SwipeBeginFn = bool (*)(Input::CUnifiedWorkspaceSwipeGesture*, PHLMONITOR);
    using SwipeUpdateFn = void (*)(Input::CUnifiedWorkspaceSwipeGesture*, double);
    using SwipeEndFn = void (*)(Input::CUnifiedWorkspaceSwipeGesture*);
    inline static Impl* instance = nullptr;
    inline static bool overviewRendering = false;

    HANDLE handle;
    std::function<bool()> overviewSuspended;
    std::function<bool()> inputSuppressed;
    std::function<stage::OverviewPhase(const PHLMONITOR&)> overviewPhase;
    std::function<std::optional<stage::EdgeFrame>(const PHLWINDOW&, const PHLMONITOR&)> overviewFrame;
    std::function<std::optional<double>(const PHLMONITOR&)> sidebarProgress;
    std::vector<Screen> overviewExitScreens;
    bool finishingOverview = false;
    bool stagePassQueued = false;
    Screen* drawingScreen = nullptr;
    bool tileDragPending = false;
    bool tileDragCandidate=false;
    bool legacyTileOwner=false;
    std::vector<PHLWINDOWREF> tileDragMembers;
    CBox tileDragOrigin;
    Vector2D tileDragPress;
    PHLWORKSPACEREF tileDragWorkspace;
    PHLWINDOWREF tileDragClicked;
    PHLMONITORREF tileDragMonitor;
    tiles::Id tileDragSource = 0;
    std::vector<Screen> screens;
    std::vector<PHLWINDOWREF> livePreviewWindows;
    std::optional<Swipe> swipe;
    std::optional<DragHover> dragHover;
    PHLWINDOWREF thumbnailDrag;
    nlohmann::json dropTrace = nlohmann::json::array();
    Clock::time_point dropTraceStart;
    std::string dropPhase;
    PHLWINDOWREF silentDropWindow;
    PHLWORKSPACEREF silentDropSource;
    Clock::time_point silentDropStart;
    uint64_t swipeBegins = 0;
    uint64_t swipeUpdates = 0;
    uint64_t swipeEnds = 0;
    uint64_t rawSwipeUpdates = 0;
    std::vector<CHyprSignalListener> listeners;
    hooks::Lease* areaHook = nullptr;
    hooks::Lease* dragHook = nullptr;
    hooks::Lease* windowFocusHook = nullptr;
    hooks::Lease* scrollFocusHook = nullptr;
    hooks::Lease* hitHook = nullptr;
    hooks::Lease* roundingHook = nullptr;
    hooks::Lease* renderWindowHook = nullptr;
    hooks::Lease* surfaceBoxHook = nullptr;
    hooks::Lease* surfaceVisibleHook = nullptr;
    hooks::Lease* surfaceUVHook = nullptr;
    hooks::Lease* addPassHook = nullptr;
    hooks::Lease* workspaceAnimationHook = nullptr;
    hooks::Lease* changeWorkspaceHook = nullptr;
    hooks::Lease* blurFramebufferHook = nullptr;
    hooks::AttemptCache edgeHookAttempt;
    hooks::Lease* fadeoutsHook = nullptr;
    using BlurFramebufferFn = SP<Render::IFramebuffer> (*)(Render::IHyprRenderer*, Render::CRenderContext&, float, const CRegion&, const Render::SBlurContext&);
    using FadeoutsFn = void (*)(Render::IHyprRenderer*, Render::CRenderContext&, PHLMONITOR, Desktop::eFadeoutPlane, PHLWORKSPACE);
    StageEdgeEffect edgeEffect;
    bool capturingWindowPasses = false;
    uint64_t syncCalls=0,drawCalls=0,previewDraws=0,previewCulled=0,nestedCaptures=0;
    uint64_t drawNanos=0,drawMaxNanos=0;
    SwipeBeginFn swipeBeginOriginal = nullptr;
    bool drawingDecoration = false;
    Math::SCornerRadii decorationRadius;
    PHLWINDOWREF roundingWindow;
    Math::SCornerRadii roundingOverride;
    CBox decorationClip;
    struct SurfaceTransform {
        CBox source;
        CBox target;
        double scale = 1;
    };
    std::optional<SurfaceTransform> surfaceTransform;
    RenderWindowFn renderWindow = nullptr;
    ShouldBlurFn shouldBlur = nullptr;
    struct CanvasScroll {
        PHLWORKSPACEREF workspace;
        double offset = 0;
        bool activating = false;
    };
    std::vector<CanvasScroll> canvasScrolls;
    std::unique_ptr<IdleTask> canvasRelease;
    void restoreCanvasScroll(const PHLWORKSPACE& workspace);
    void beginCanvasActivation(const PHLWORKSPACE& workspace);
    std::unique_ptr<IdleTask> deferred;
    SP<EventLoop::CEventLoopTimer> refreshTimer;
    SP<EventLoop::CEventLoopTimer> motionTimer;
    std::optional<bool> startupVisibility;
    std::optional<bool> runtimeVisible;
    double visibility = 1;
    double visibilityFrom = 1;
    double visibilityTarget = 1;
    double visibilityDelta = 0;
    bool visibilityGesture = false;
    Clock::time_point visibilityStart;
    void cancelInput();
    void applyVisibility(double progress);
    void settleVisibility(bool visible);
    bool enabled = false;
    bool hooksReady = false;
    bool hookFailure = false;
    bool rendering = false;
    bool syncing = false;
    bool shuttingDown = false;
    bool cancelDrop = false;
    bool forceRefresh = false;
    bool reconfigure = false;
    bool maximizeCover = false;
    bool smartisan = false;
    stage::Settings settings;
    PHLWORKSPACEREF hoverCenterGuardWorkspace;
    double hoverCenterGuardX = 0;
    bool hoverFocus = false;
    PHLWORKSPACEREF pressed;
    WorkspaceKey pressedSyntheticId = 0;
    Vector2D pressPoint;
    PHLMONITORREF pressMonitor;
    bool reorderArmed = false;
    std::unordered_set<uint32_t> swallowedButtons;
    PHLWINDOWREF lastDragged;
    std::string error;

    static WorkspaceKey cardID(const Card& card) {
        if (const auto workspace = card.workspace.lock())
            return workspaceKey(workspace);
        return card.syntheticId;
    }

    static PHLWORKSPACE ensureWorkspace(const PHLMONITOR& monitor, WorkspaceKey id) {
        if (!monitor || id <= 0)
            return nullptr;
        if (const auto existing = workspaceForKey(id))
            return existing;
        return createWorkspaceForKey(id, monitor->m_id, "", true);
    }

    static WorkspaceKey blankWorkspaceKey() {
        WorkspaceKey highest=0;
        for (const auto& workspace:State::Workspace::state()->workspacesCopy())
            if (workspace->type()!=Workspace::eWorkspaceType::SPECIAL)
                highest=std::max(highest,workspaceKey(workspace));
        return highest<std::numeric_limits<WorkspaceKey>::max()?highest+1:WORKSPACE_INVALID;
    }

    Screen* tileColumn(const Vector2D& point) {
        Screen* nearest=nullptr;
        double distance=std::numeric_limits<double>::max();
        for (auto& screen:screens) {
            if (!screen.tile || screen.covered || screen.suspended || !enabled || blocked() || visibility<=0) continue;
            const auto band=sidebar(screen);
            // Include the complete shared sidebar, its padding and inter-column gaps.
            if (point.y<band.y || point.y>=band.y+band.h) continue;
            const double d=std::abs(point.x-band.middle().x);
            if (d<distance) { nearest=&screen; distance=d; }
        }
        if (!nearest) return nullptr;
        double left=std::numeric_limits<double>::max(),right=-left;
        for (const auto& screen:screens) if (screen.monitor==nearest->monitor && screen.tile) {
            const auto band=sidebar(screen); left=std::min(left,band.x); right=std::max(right,band.x+band.w);
        }
        return point.x>=left && point.x<right?nearest:nullptr;
    }
    Impl(HANDLE h, std::function<bool()> suspended, std::function<stage::OverviewPhase(const PHLMONITOR&)> phase,
         std::function<std::optional<stage::EdgeFrame>(const PHLWINDOW&, const PHLMONITOR&)> frame, std::function<std::optional<double>(const PHLMONITOR&)> slide,
         std::function<bool()> suppressInput) :
        handle(h), overviewSuspended(std::move(suspended)), inputSuppressed(std::move(suppressInput)), overviewPhase(std::move(phase)), overviewFrame(std::move(frame)), sidebarProgress(std::move(slide)) { instance = this; }
    ~Impl();
    void initialize();
    void request(bool dirty = true);
    void sync();
    void armRefresh();
    void armMotion();
    void motion();
    bool installHooks();
    bool ensureEdgeHook();
    bool ensureOverviewRenderHook();
    void releaseHooks();
    void afterRecheck(Layout::CSpace* space);
    bool endDrag(Layout::Supplementary::CDragStateController* drag);
    void renderStage(eRenderStage stage);
    void draw(const PHLMONITOR& monitor);
    void drawDragHover(const PHLMONITOR& monitor);
    void drawOne(const PHLMONITOR& monitor);
    void drawFlights(Screen& screen, const PHLMONITOR& monitor);
    void drawPreview(const PHLWINDOW& window, const PHLMONITOR& monitor, const CBox& target, const CBox& clip, Math::SCornerRadii radius,
                     std::optional<stage::EdgeViewport> viewport = std::nullopt, double* captureRounding = nullptr, bool forceDecorations = false);
    void drawWindowPasses(StageWindowPassElement::Elements& elements, const PHLMONITOR& monitor, const stage::EdgeViewport& viewport,
                          const Rect& clip);
    void captureWindowPasses(Render::IHyprRenderer* renderer, const PHLMONITOR& monitor, const stage::EdgeViewport& viewport, const std::function<void()>& render,
                             std::optional<Rect> overviewClip = std::nullopt, bool separateFadeouts = false);
    stage::EdgeViewport desktopViewport(const Screen& screen) const;
    CBox previewFootprint(const PHLWINDOW&,const CBox& target) const;
    CBox cardDesktopViewport(const Screen&,const CBox& card) const;
    stage::EdgeViewport cardViewport(const CBox& card) const;
    stage::EdgeViewport cardViewport(const Screen&,const CBox& card) const;
    std::pair<Rect, std::optional<stage::EdgeViewport>> flightFrame(const Flight& flight, double progress, const PHLMONITOR& monitor) const;
    void retargetFlight(Flight& flight, double progress, const PHLMONITOR& monitor);
    void startFlights(Screen& screen, WorkspaceKey previous, const std::vector<Card>& oldCards, const stage::Geometry& oldGeometry, double oldScroll, bool oldRight,
                      const std::vector<std::pair<PHLWINDOWREF, CBox>>& origins, PHLWORKSPACE visualActive = nullptr, bool stopNative = true);
    bool flying(const Screen& screen, const PHLWINDOW& window) const;
    double flightProgress(const Screen& screen) const;
    bool requestedVisibility() const;
    void refreshPreviews(bool refreshVisible = false);
    void ensureBackground(Screen& screen, const PHLMONITOR& monitor);
    void updatePreviewLiveness();
    bool updatePreviews(Screen& screen, Card& card);
    bool updatePreviews(Screen& screen, Card& card, const Vector2D& tiledOffset);
    void prepareSwipe(const PHLWORKSPACE& target);
    void updateSwipe(double delta);
    void endSwipe();
    void clearSwipe();
    Screen* visualScreenFor(const PHLMONITOR& monitor);
    Screen* preparedOverviewScreen(const PHLMONITOR& monitor, tiles::Id tile=UINT64_MAX);
    stage::OverviewPhase overviewPhaseFor(const PHLMONITOR& monitor) const;
    std::optional<stage::OverviewEndpoint> cardEndpoint(const Screen& screen, const PHLWINDOW& window, bool settled) const;
    stage::Settings settingsForSide(bool right) const;
    bool blocked() const;
    bool renderBlocked(const PHLMONITOR& monitor) const;
    bool interactive(const Screen& screen) const;
    bool ownsTransition(const PHLWORKSPACE& workspace, bool allowCovered = false) const;
    Screen* screenFor(const PHLMONITOR& monitor, tiles::Id tile = UINT64_MAX);
    Screen* screenForWorkspace(const PHLWORKSPACE& workspace);
    PHLWORKSPACE screenWorkspace(const Screen& screen) const {
        if (!screen.tile) return screen.monitor?screen.monitor->m_activeWorkspace:nullptr;
        return screen.workspace.lock()?screen.workspace.lock():screen.monitor?screen.monitor->m_activeWorkspace:nullptr;
    }
    CBox screenBase(const PHLMONITOR& monitor, tiles::Id tile) const {
        auto base=baseArea(monitor);
        if (auto* tiles=TilesController::get()) for (const auto& view:tiles->views(monitor)) if (view.id==tile) return base.intersection(view.allocation);
        return base;
    }
    std::vector<Card> cardsForWorkspace(const PHLMONITOR& monitor, const PHLWORKSPACE& activeWorkspace, WorkspaceKey pendingActive = WORKSPACE_INVALID) const;
    std::pair<Screen*, std::optional<std::size_t>> hit(const Vector2D& point, bool activation = false);
    void pointer();
    void updateDragHover();
    stage::ScrollingFlightFrame dragHoverFrame() const;
    void clearDragHover();
    void traceDrop(const char* phase, const PHLWINDOW& window, const PHLWORKSPACE& destination, bool begin = false);
    void finishDrop(const PHLWORKSPACE& destination, const PHLWINDOW& window, const CBox& dropOrigin,
                    Math::SCornerRadii dropRadius, const Vector2D& dropPoint, const Vector2D& grabOffset,
                    std::optional<Vector2D> floatingCenter, std::optional<stage::EdgeViewport> originViewport, bool edgeTransfer);
    void finishThumbnailDrag();
    void button(const IPointer::SButtonEvent& event, Event::SCallbackInfo& info);
    void axis(const IPointer::SAxisEvent& event, Event::SCallbackInfo& info);
    void activate(const PHLWORKSPACE& workspace, bool cardClick = false);
    std::vector<PHLWINDOW> sidebarDragWindows() const;
    std::vector<WindowSlot> sidebarGhostSlots(const std::vector<PHLWINDOW>& members, const Vector2D& point) const;
    void drawSidebarGhost(const PHLMONITOR& monitor);
    void returnSidebarCard(const PHLWORKSPACE& workspace, const PHLMONITOR& monitor, tiles::Id tile, const std::vector<WindowSlot>& ghosts, const std::vector<PHLWINDOW>& members);
    bool dragReorder() const { return setting("stage_drag_reorder", 1) != 0; }
    struct FittedColumn {
        WP<Layout::Tiled::SColumnData> column;
        PHLWORKSPACEREF workspace;
        stage::ColumnFraction fraction;
    };
    std::vector<FittedColumn> fittedColumns;
    void fitColumns(const PHLWORKSPACE& workspace, double scale);
    void restoreFittedColumns();
    double previewDuration() const;
    double previewOffset(const Card& card) const;
    void updateReorderPreview();
    void clearReorderPreview();
    bool commitReorder(Screen& screen, const PHLWORKSPACE& workspace);
    void correctFloating(const PHLMONITOR& monitor, const CBox& desktop, const PHLWORKSPACE& workspace = nullptr);
    void damage(const Screen& screen);
    double cardTop(const Screen& screen, std::size_t index) const;
    std::optional<std::size_t> cardHit(const Screen& screen, const Vector2D& point, bool activation = false) const;
    bool clustered(const Screen& screen) const { return screen.monitor && TilesController::get() && TilesController::get()->enabled(screen.monitor.lock()); }
    CBox sidebarFor(const Screen&, const stage::Geometry&, bool right) const;
    double desktopReservation(const Screen&) const;
    size_t referenceCardCount(const PHLMONITOR&,const PHLWORKSPACE& active = {}) const;
    CBox desktopCanvas(const Screen&) const;
    CBox sidebar(const Screen& screen) const;
    CBox desktop(const Screen& screen) const;
    std::string stateJson() const;

    static void recheckThunk(Layout::CSpace* space) {
        auto* self = instance;
        const auto before=space?space->workArea():CBox{};
        reinterpret_cast<RecheckFn>(self->areaHook->m_original)(space);
        self->afterRecheck(space);
        const auto workspace=space?space->workspace():nullptr;
        auto* tiles=TilesController::get();
        // Enabled Tiles owns its outer camera rebase, including one tile.
        // Stage alone rebases the same pixel offset after reserving its band.
        if (self->enabled && scrollingWorkspace(workspace) && !(tiles && tiles->available())) {
            auto* scrolling=dynamic_cast<Layout::Tiled::CScrollingAlgorithm*>(space->algorithm()->tiledAlgo().get());
            auto* camera=scrolling && scrolling->m_scrollingData?scrolling->m_scrollingData->controller.get():nullptr;
            const auto after=space->workArea();
            const bool horizontal=camera && camera->isPrimaryHorizontal();
            const double from=horizontal?before.w:before.h,to=horizontal?after.w:after.h;
            if (camera && from>1 && to>1 && std::abs(from-to)>.001) {
                const double ratio=to/from;
                camera->getScrollInhibitor().offsetWhenInhibited*=ratio;
                camera->setOffset(camera->getOffset()*ratio);
            }
        }
    }
    static bool dragThunk(Layout::Supplementary::CDragStateController* drag) { return instance->endDrag(drag); }
    static void windowFocusThunk(Desktop::CFocusState* focus, PHLWINDOW window, Desktop::eFocusReason reason, SP<CWLSurfaceResource> surface) {
        auto* self = instance;
        if (sessionLocked()) {
            reinterpret_cast<WindowFocusFn>(self->windowFocusHook->m_original)(focus, std::move(window), reason, std::move(surface));
            return;
        }
        const bool explicitFocus = reason == Desktop::FOCUS_REASON_KEYBIND || reason == Desktop::FOCUS_REASON_DISPATCH_FOCUSWINDOW ||
            reason == Desktop::FOCUS_REASON_DISPATCH_MOVEWINDOWINTOGROUP ||
            reason == Desktop::FOCUS_REASON_CLICK || reason == Desktop::FOCUS_REASON_SWITCH_TO_WINDOW_HARD ||
            reason == Desktop::FOCUS_REASON_WORKSPACE_CHANGE || reason == Desktop::FOCUS_REASON_TOGGLE_SPECIAL_WORKSPACE;
        const auto source = self->silentDropSource.lock();
        if (!explicitFocus && self->enabled && !self->blocked() && window && self->silentDropWindow == window && source && source->visible() &&
            window->m_workspace && !window->m_workspace->visible() && !setting("stage_drop_follow", 0) &&
            Clock::now() - self->silentDropStart < std::chrono::seconds(2)) {
            if (self->dropTrace.size() < 24)
                self->dropTrace.push_back({{"event", "suppressed_drop_focus"}, {"reason", static_cast<int>(reason)},
                    {"destination", workspaceKey(window->m_workspace)}});
            return;
        }
        const auto workspace = window ? window->m_workspace : PHLWORKSPACE{};
        if (explicitFocus && reason != Desktop::FOCUS_REASON_WORKSPACE_CHANGE)
            std::erase_if(self->canvasScrolls, [&](const auto& saved) { return saved.workspace == workspace; });
        const bool previousHoverFocus = std::exchange(self->hoverFocus, reason == Desktop::FOCUS_REASON_FFM);
        reinterpret_cast<WindowFocusFn>(self->windowFocusHook->m_original)(focus, std::move(window), reason, std::move(surface));
        self->hoverFocus = previousHoverFocus;
        if (reason == Desktop::FOCUS_REASON_WORKSPACE_CHANGE)
            self->restoreCanvasScroll(workspace);
    }
    static void scrollFocusThunk(Layout::Tiled::CScrollingAlgorithm* algorithm, SP<Layout::ITarget> target,
                                 Layout::Tiled::CScrollingAlgorithm::eInputMode input) {
        auto* self = instance;
        if (sessionLocked()) {
            reinterpret_cast<ScrollFocusFn>(self->scrollFocusHook->m_original)(algorithm, std::move(target), input);
            return;
        }
        const auto original = reinterpret_cast<ScrollFocusFn>(self->scrollFocusHook->m_original);
        const auto workspace = target ? target->workspace() : PHLWORKSPACE{};
        const auto screen = self->screenForWorkspace(workspace);
        // Keep FFM focus, but leave the scrolling camera in place while the
        // pointer travels right from a clicked Stage card into the desktop.
        if (self->hoverFocus && input == Layout::Tiled::CScrollingAlgorithm::INPUT_MODE_SOFT &&
            self->enabled && !self->blocked() && setting("stage_click_hover_recenter_guard", 1) &&
            workspace && self->hoverCenterGuardWorkspace == workspace && workspace->visible())
            return;
        const double minimum = numberSetting("scrolling:follow_min_visible", 0);
        if (input != Layout::Tiled::CScrollingAlgorithm::INPUT_MODE_SOFT || minimum <= 0 ||
            !screen || !self->interactive(*screen) || !scrollingWorkspace(workspace) ||
            target->space() != workspace->space() || workspace->space()->algorithm()->tiledAlgo().get() != algorithm) {
            original(algorithm, std::move(target), input);
            return;
        }
        const auto data = algorithm->m_scrollingData;
        const auto targetData = algorithm->dataFor(target);
        if (!data || !data->controller || !targetData)
            return;
        // Native soft focus measures against monitor.logicalBox(), counting
        // content hidden under Stage. Both intersection and denominator must
        // instead use the visible desktop. The scrolling sizing work area can
        // intentionally retain full width, so intersect it with Stage's clip.
        const auto desktop = workspace->space()->workArea().intersection(self->desktop(*screen));
        if (stage::visibleAxisFraction(rect(target->position()), rect(desktop), data->controller->isPrimaryHorizontal()) <
            std::clamp(minimum, 0.0, 1.0))
            return;
        const auto column = targetData->column.lock();
        if (!column || data->visible(column, true))
            return;
        // Retain the native soft-focus tail, without rerunning its full-output
        // percentage gate or promoting this input to forced/hard focus.
        data->centerOrFitCol(column);
        data->recalculate();
    }
    static bool swipeBeginThunk(Input::CUnifiedWorkspaceSwipeGesture* gesture, PHLMONITOR monitor) {
        auto* self = instance;
        if (sessionLocked())
            return self->swipeBeginOriginal(gesture, monitor);
        if (self->swipe)
            self->clearSwipe();
        auto* tiles=TilesController::get();
        const bool owns=self->ownsTransition(monitor?monitor->m_activeWorkspace:nullptr,true);
        if (owns && tiles && !tiles->acquire(TilesController::Owner::Swipe)) return false;
        const bool began = owns && tiles && tiles->enabled(monitor) ? tiles->beginNativeStageSwipe(gesture,monitor) : self->swipeBeginOriginal(gesture, monitor);
        if ((!began || !gesture->isGestureInProgress()) && owns && tiles) tiles->release(TilesController::Owner::Swipe);
        if (began && monitor && self->ownsTransition(monitor->m_activeWorkspace, true) && gesture->isGestureInProgress()) {
            ++self->swipeBegins;
            self->swipe.emplace();
            self->swipe->native = gesture;
            self->swipe->monitor = monitor;
            self->swipe->tile = self->screenFor(monitor)->tile;
            self->swipe->origin = monitor->m_activeWorkspace;
        }
        return began;
    }
    static void workspaceAnimationThunk(PHLWORKSPACE workspace, Animation::Workspace::eAnimationType type, bool left, bool instant,
                                        std::optional<std::string> style) {
        auto* self = instance;
        if (sessionLocked()) {
            reinterpret_cast<WorkspaceAnimationFn>(self->workspaceAnimationHook->m_original)(workspace, type, left, instant, std::move(style));
            return;
        }
        // A prepared Stage swipe retains animation ownership through commit,
        // even when its destination is fullscreen and hides the resting strip.
        const bool settlingSwipe = self->swipe && self->swipe->prepared && self->swipe->committed && workspace &&
            workspace->m_monitor == self->swipe->monitor &&
            (workspace == self->swipe->origin || workspace == self->swipe->target);
        if (workspace && type == Animation::Workspace::ANIMATION_TYPE_IN) {
            if (auto* screen = self->screenForWorkspace(workspace))
                screen->revealFromBottom = left;
        }
        const auto monitor = workspace ? workspace->m_monitor.lock() : PHLMONITOR{};
        const auto* screen = self->screenFor(monitor);
        // Overview owns window motion while Stage is suspended. Its exit now
        // lands directly in Stage cards; a native slide must not run underneath.
        const bool overviewOwnsMotion = self->enabled && self->visibility > 0 && workspace && !(workspace->type() == Workspace::eWorkspaceType::SPECIAL) && screen && screen->geometry.enabled() &&
            self->overviewPhaseFor(monitor) != stage::OverviewPhase::Inactive;
        const bool owned = settlingSwipe || overviewOwnsMotion || self->ownsTransition(workspace);
        reinterpret_cast<WorkspaceAnimationFn>(self->workspaceAnimationHook->m_original)(workspace, type, left, instant || owned, std::move(style));
        if (owned)
            workspace->m_renderOffset->setValueAndWarp(Vector2D{});
    }
    static void changeWorkspaceThunk(Monitor::CMonitor* monitor, const PHLWORKSPACE& workspace, Monitor::eWorkspaceChangeProps flags) {
        auto* self = instance;
        if (sessionLocked()) {
            reinterpret_cast<ChangeWorkspaceFn>(self->changeWorkspaceHook->m_original)(monitor, workspace, flags);
            return;
        }
        if (!self->dropTrace.empty() && self->dropTrace.size() < 24 &&
            Clock::now() - self->dropTraceStart < std::chrono::seconds(2)) {
            self->dropTrace.push_back({{"event", "workspace_request"}, {"phase", self->dropPhase},
                {"from", monitor->m_activeWorkspace ? workspaceKey(monitor->m_activeWorkspace) : -1}, {"to", workspace ? workspaceKey(workspace) : -1}});
        }
        if (self->swipe && self->swipe->monitor == monitor->m_self && (!self->swipe->released || self->swipe->target != workspace))
            self->clearSwipe();
        if (const auto guarded = self->hoverCenterGuardWorkspace.lock(); guarded &&
            guarded->m_monitor.lock().get() == monitor && guarded != workspace)
            self->hoverCenterGuardWorkspace.reset();
        if (monitor->m_activeWorkspace != workspace)
            self->beginCanvasActivation(workspace);
        reinterpret_cast<ChangeWorkspaceFn>(self->changeWorkspaceHook->m_original)(monitor, workspace, flags);
        self->restoreCanvasScroll(workspace);
        if (self->enabled && !self->blocked() && !self->syncing) {
            // Finish preparing our transition in the dispatch itself, before a
            // frame can expose the new workspace or a native workspace slide.
            self->forceRefresh = true;
            self->sync();
            self->restoreCanvasScroll(workspace);
        }
    }
    static void addPassThunk(Render::CRenderContext& ctx, UP<IPassElement>&& element) {
        RenderContextScope contextScope{ctx};
        auto* renderer = Render::renderer().get();
        auto* self = instance;
        if (sampledDecorationGradient)
            return;
        if (!self->drawingDecoration) {
            reinterpret_cast<AddPassFn>(self->addPassHook->m_original)(ctx, std::move(element));
            return;
        }
        // Native decorations normally enqueue passes. While composing a stage
        // preview, draw them here instead of modifying the pass being iterated.
        renderContext().m_data.clipBox = self->decorationClip;
        renderer->draw(renderContext(), element, renderContext().m_data.damage);
    }
    static CBox surfaceBoxThunk(CSurfacePassElement* element) {
        auto* self = instance;
        auto box = reinterpret_cast<SurfaceBoxFn>(self->surfaceBoxHook->m_original)(element);
        if (self->surfaceTransform) {
            const auto& transform = *self->surfaceTransform;
            box.translate(-transform.source.pos()).scale(transform.scale).translate(transform.target.pos());
        }
        return box;
    }
    static CRegion surfaceVisibleThunk(CSurfacePassElement* element, Render::CRenderContext& ctx, bool& cancel) {
        RenderContextScope contextScope{ctx};
        auto* self = instance;
        if (!self->surfaceTransform)
            return reinterpret_cast<SurfaceVisibleFn>(self->surfaceVisibleHook->m_original)(element, ctx, cancel);
        // Native visible regions describe the full-size desktop surface. Use
        // the transformed surface bounds, as overview does, before clipping.
        cancel = false;
        return CRegion{surfaceBoxThunk(element).scale(element->m_data.pMonitor->m_scale).round()};
    }
    static void surfaceUVThunk(Render::IElementRenderer* renderer, Render::CRenderContext& ctx, PHLWINDOW window, SP<CWLSurfaceResource> surface, PHLMONITOR monitor, bool main,
                               const Vector2D& projected, bool misaligned) {
        RenderContextScope contextScope{ctx};
        auto* self = instance;
        auto size = projected;
        if (self->surfaceTransform && surface && monitor) {
            // Scaling a preview is not a client resize: retain the complete
            // committed viewport instead of native resize-time UV cropping.
            const auto logical = surface->m_current.viewport.hasDestination ? surface->m_current.viewport.destination :
                surface->m_current.viewport.hasSource ? surface->m_current.viewport.source.size() : surface->m_current.size;
            size = (logical * monitor->m_scale).round();
            misaligned = false;
        }
        reinterpret_cast<SurfaceUVFn>(self->surfaceUVHook->m_original)(renderer, ctx, window, std::move(surface), monitor, main, size, misaligned);
    }
    static void renderWindowThunk(Render::IHyprRenderer* renderer, Render::CRenderContext& ctx, PHLWINDOW window, PHLMONITOR monitor, const Render::SWindowRenderPresentation& presentation, const Time::steady_tp& time,
                                  bool decorate, Render::eRenderPassMode mode, bool ignorePosition, bool standalone) {
        RenderContextScope contextScope{ctx};
        auto* self = instance;
        const auto* screen = TilesController::get() && TilesController::get()->enabled(monitor) ? self->screenForWorkspace(window ? window->m_workspace : nullptr) : self->visualScreenFor(monitor);
        if (!standalone && !ignorePosition && !self->rendering && !renderContext().m_renderingSnapshot && self->enabled && !self->blocked() && screen && !screen->covered &&
            !monitor->m_activeSpecialWorkspace && ((self->flying(*screen, window) &&
                std::ranges::any_of(screen->flights,[&](const Flight& f) { return !f.previewOnly && f.preview.window==window; })) ||
                (window && !static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED) && previewLayer(window) == stage::PreviewLayer::Hidden &&
                    std::ranges::any_of(screen->flights, [&](const Flight& flight) {
                        const auto owner = flight.preview.window.lock();
                        return !flight.previewOnly && owner && owner->m_workspace == window->m_workspace;
                    })) ||
                (self->dragHover && self->dragHover->window == window)))
            return;
        const auto original = reinterpret_cast<RenderWindowFn>(self->renderWindowHook->m_original);
        const auto* drag = Layout::mgr()->dragController().get();
        const bool unclippedDrag = drag && drag->mode() == MBIND_MOVE && drag->target() && drag->target()->window() == window &&
            (drag->draggingTiled() || (TilesController::get() && TilesController::get()->enabled(monitor)));
        // Pinned floats and native cross-tile move drags stay above Stage,
        // including their decorations. Never redraw their native content.
        if (window && ((static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED) && window->isFloating()) || unclippedDrag) && !standalone && !ignorePosition &&
            !self->rendering && !self->capturingWindowPasses && !renderContext().m_renderingSnapshot)
            self->renderStage(RENDER_POST_WINDOWS);
        if (overviewRendering && !standalone && !self->rendering && !self->capturingWindowPasses && !renderContext().m_renderingSnapshot && self->overviewFrame) {
            if (const auto frame = self->overviewFrame(window, monitor)) {
                self->captureWindowPasses(renderer, monitor, frame->viewport, [&] {
                    original(renderer, ctx, window, monitor, presentation, time, decorate, mode, ignorePosition, standalone);
                }, frame->clip);
                return;
            }
        }
        if (!standalone && !ignorePosition && !self->rendering && !self->capturingWindowPasses && !renderContext().m_renderingSnapshot &&
            self->enabled && !self->blocked() && screen && screen->geometry.enabled() && !screen->covered && !screen->suspended &&
            !monitor->m_activeSpecialWorkspace && window && !unclippedDrag &&
            !(window->isFloating() && TilesController::get() && TilesController::get()->enabled(monitor)) && stage::desktopEdgeApplies(static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED), window->isFloating(),
                scrollingWorkspace(window->m_workspace), window->onSpecialWorkspace(), Fullscreen::controller()->isFullscreen(window))) {
            const CBox bounds{window->positionAnimation()->value() + window->m_workspace->m_renderOffset->value() + window->presentation().floatingOffset(), window->sizeAnimation()->value()};
            const auto viewport = stage::edgeViewportForWindow(self->desktopViewport(*screen), rect(bounds));
            self->captureWindowPasses(renderer, monitor, viewport, [&] {
                original(renderer, ctx, window, monitor, presentation, time, decorate, mode, ignorePosition, standalone);
            });
            return;
        }
        original(renderer, ctx, window, monitor, presentation, time, decorate, mode, ignorePosition, standalone);
    }
    static void fadeoutsThunk(Render::IHyprRenderer* renderer, Render::CRenderContext& ctx, PHLMONITOR monitor, Desktop::eFadeoutPlane plane, PHLWORKSPACE workspace) {
        RenderContextScope contextScope{ctx};
        auto* self = instance;
        const auto original = reinterpret_cast<FadeoutsFn>(self->fadeoutsHook->m_original);
        const auto* screen = TilesController::get() && TilesController::get()->enabled(monitor)?self->screenForWorkspace(workspace):self->visualScreenFor(monitor);
        if (plane == Desktop::FADEOUT_PLANE_WINDOW_TILED && scrollingWorkspace(workspace) && !self->rendering && !self->capturingWindowPasses &&
            !renderContext().m_renderingSnapshot && self->enabled && !self->blocked() && screen && screen->geometry.enabled() &&
            !screen->covered && !screen->suspended && !monitor->m_activeSpecialWorkspace) {
            self->captureWindowPasses(renderer, monitor, self->desktopViewport(*screen), [&] { original(renderer, ctx, monitor, plane, workspace); }, std::nullopt, true);
            return;
        }
        original(renderer, ctx, monitor, plane, workspace);
    }
    static SP<Render::IFramebuffer> blurFramebufferThunk(Render::IHyprRenderer* renderer, Render::CRenderContext& ctx, float alpha, const CRegion& damage, const Render::SBlurContext& blurContext) {
        RenderContextScope contextScope{ctx};
        auto* self = instance;
        const auto original = reinterpret_cast<BlurFramebufferFn>(self->blurFramebufferHook->m_original);
        const auto backdrop = self->edgeEffect.backdrop();
        if (!backdrop)
            return original(renderer, ctx, alpha, damage, blurContext);
        const auto destination = renderContext().m_data.currentFB;
        renderer->bindFB(renderContext(), backdrop);
        Hyprutils::Utils::CScopeGuard restore{[&] { renderer->bindFB(renderContext(), destination); }};
        return original(renderer, ctx, alpha, damage, blurContext);
    }
    static Math::SCornerRadii roundingThunk(Desktop::View::CWindowPresentation* presentation) {
        auto* self = instance;
        // Native decorations query a pre-scale radius; surfaces receive their
        // final displayed radius directly without changing the real window.
        if (self->roundingWindow && &self->roundingWindow->presentation() == presentation)
            return self->roundingOverride;
        return self->drawingDecoration ? self->decorationRadius : reinterpret_cast<RoundingFn>(self->roundingHook->m_original)(presentation);
    }
    static PHLWINDOW windowAtThunk(const Desktop::CViewHitTester* tester, const Vector2D& position, uint16_t properties, PHLWINDOW ignore) {
        auto* self = instance;
        if (sessionLocked())
            return reinterpret_cast<WindowAtFn>(self->hitHook->m_original)(tester, position, properties, ignore);
        const auto candidate = reinterpret_cast<WindowAtFn>(self->hitHook->m_original)(tester, position, properties, ignore);
        if (candidate && static_cast<bool>(candidate->m_state & Desktop::View::WINDOW_STATE_PINNED) && candidate->isFloating())
            return candidate;
        if (self->hit(position).first)
            return nullptr;
        return candidate;
    }
};

bool StageController::Impl::blocked() const {
    return sessionLocked() || (overviewSuspended && overviewSuspended());
}

bool StageController::Impl::renderBlocked(const PHLMONITOR& monitor) const {
    if (sessionLocked())
        return true;
    if (sidebarProgress && sidebarProgress(monitor))
        return false;
    const bool prepared = std::ranges::any_of(overviewExitScreens, [&](const auto& screen) { return screen.monitor == monitor; });
    return stage::overviewRenderOwner(overviewPhaseFor(monitor), prepared) == stage::OverviewRenderOwner::Overview;
}

bool StageController::Impl::ownsTransition(const PHLWORKSPACE& workspace, bool allowCovered) const {
    if (!enabled || visibility != 1 || visibilityGesture || !workspace || (workspace->type() == Workspace::eWorkspaceType::SPECIAL) || blocked())
        return false;
    const auto monitor = workspace->m_monitor.lock();
    if (!monitor || monitor->m_activeSpecialWorkspace)
        return false;
    const auto tile=TilesController::get() && TilesController::get()->available()?TilesController::get()->preferredTile(workspace,monitor):0;
    const auto screen = std::ranges::find_if(screens, [&](const auto& s) { return s.monitor == monitor && s.tile == tile; });
    if (screen == screens.end() || !screen->geometry.enabled() || (!allowCovered && screen->covered) || screen->suspended)
        return false;
    const auto targetMode = monitor->m_activeWorkspace ? Fullscreen::controller()->getFullscreenModes(monitor->m_activeWorkspace).internal : Fullscreen::FSMODE_NONE;
    return allowCovered || (targetMode != Fullscreen::FSMODE_FULLSCREEN && !(maximizeCover && targetMode == Fullscreen::FSMODE_MAXIMIZED));
}

bool StageController::Impl::interactive(const Screen& screen) const {
    return visibility == 1 && !visibilityGesture && enabled && !rendering && !blocked() && !(inputSuppressed && inputSuppressed()) && screen.geometry.enabled() && !screen.covered && !screen.suspended;
}

StageController::Impl::Screen* StageController::Impl::screenFor(const PHLMONITOR& monitor, tiles::Id tile) {
    if (tile==UINT64_MAX) {
        tile=0;
        if (auto* tiles=TilesController::get()) for (const auto& view:tiles->views(monitor)) if (view.focused) tile=view.id;
    }
    const auto it = std::ranges::find_if(screens, [&](const auto& s) { return s.monitor == monitor && s.tile==tile; });
    return it == screens.end() ? nullptr : &*it;
}

StageController::Impl::Screen* StageController::Impl::screenForWorkspace(const PHLWORKSPACE& workspace) {
    if (!workspace) return nullptr;
    const auto mon=workspace->m_monitor.lock();
    if (auto* tiles=TilesController::get();tiles && tiles->available()) {
        const auto id=tiles->preferredTile(workspace,mon);
        if (swipe && swipe->prepared && swipe->monitor==mon && swipe->tile==id) return &swipe->visual;
        return screenFor(mon,id);
    }
    return screenFor(mon);
}

stage::OverviewPhase StageController::Impl::overviewPhaseFor(const PHLMONITOR& monitor) const {
    return overviewPhase ? overviewPhase(monitor) : stage::OverviewPhase::Inactive;
}

StageController::Impl::Screen* StageController::Impl::preparedOverviewScreen(const PHLMONITOR& monitor, tiles::Id tile) {
    if (tile==UINT64_MAX) { const auto* screen=screenFor(monitor); tile=screen?screen->tile:0; }
    const auto it = std::ranges::find_if(overviewExitScreens, [&](const auto& screen) { return screen.monitor == monitor && screen.tile==tile; });
    return it == overviewExitScreens.end() ? nullptr : &*it;
}

StageController::Impl::Screen* StageController::Impl::visualScreenFor(const PHLMONITOR& monitor) {
    if (drawingScreen && drawingScreen->monitor==monitor) {
        if (overviewPhaseFor(monitor)==stage::OverviewPhase::Releasing || (sidebarProgress && sidebarProgress(monitor)))
            if (auto* prepared=preparedOverviewScreen(monitor,drawingScreen->tile)) return prepared;
        if (swipe && swipe->prepared && swipe->monitor==monitor && swipe->tile==drawingScreen->tile) return &swipe->visual;
        return drawingScreen;
    }
    if (overviewPhaseFor(monitor) == stage::OverviewPhase::Releasing || (sidebarProgress && sidebarProgress(monitor)))
        if (auto* prepared = preparedOverviewScreen(monitor))
            return prepared;
    if (swipe && swipe->prepared && swipe->monitor == monitor)
        return &swipe->visual;
    return screenFor(monitor);
}

stage::Settings StageController::Impl::settingsForSide(bool right) const {
    auto result = settings;
    result.evenSpacing = setting("stage_even_spacing", 0) != 0;
    if (right && setting("stage_padding", -1) < 0) {
        static auto gapsIn = CConfigValue<Config::IComplexConfigValue>("general:gaps_in");
        static auto gapsOut = CConfigValue<Config::IComplexConfigValue>("general:gaps_out");
        const auto& inner = *static_cast<Config::CCssGapData*>(gapsIn.ptr());
        const auto& outer = *static_cast<Config::CCssGapData*>(gapsOut.ptr());
        result.padding = std::max(0.0, static_cast<double>(inner.m_left + inner.m_right - outer.m_right));
        result.paddingRight = outer.m_right;
    }
    return result;
}

void StageController::Impl::clearSwipe() {
    if (!swipe)
        return;
    if (swipe->native)
        swipe->native->cancel();
    const auto monitor = swipe->monitor.lock();
    if (swipe->prepared) {
        if (auto* actual = screenFor(monitor,swipe->tile)) {
            actual->frameSampleStart = swipe->visual.frameSampleStart;
            actual->frameCount = swipe->visual.frameCount;
            actual->lastFrame = swipe->visual.lastFrame;
            actual->previewRenderFPS = swipe->visual.previewRenderFPS;
        }
    }
    swipe.reset();
    if (auto* tiles=TilesController::get()) tiles->release(TilesController::Owner::Swipe);
    if (monitor)
        Monitor::Damage::monitor(monitor);
}

void StageController::Impl::prepareSwipe(const PHLWORKSPACE& target) {
    if (!swipe || (!target && swipe->requestedTarget == WORKSPACE_INVALID))
        return;
    const auto monitor = swipe->monitor.lock();
    const auto origin = swipe->origin.lock();
    const auto* source = screenFor(monitor,swipe->tile);
    if (!monitor || !origin || !source)
        return;
    swipe->prepared = false;
    swipe->target = target;
    const auto targetMode = target ? Fullscreen::controller()->getFullscreenModes(target).internal : Fullscreen::FSMODE_NONE;
    swipe->targetCovered = targetMode == Fullscreen::FSMODE_FULLSCREEN || (maximizeCover && targetMode == Fullscreen::FSMODE_MAXIMIZED);
    if (!numberSetting("animations:enabled", 1) || setting("stage_transition_ms", 300) <= 0)
        return;
    auto& visual = swipe->visual;
    visual = *source;
    swipe->sourceCovered = source->covered;
    visual.covered = false;
    visual.shown = 1;
    visual.revealFromBottom = swipe->native->m_delta > 0;
    // A new workspace has no native object until the gesture commits. Build
    // its empty desktop now so outgoing windows still follow the finger.
    visual.active = target ? workspaceKey(target) : swipe->requestedTarget;
    visual.workspace=target;
    visual.right = !clustered(*source) && smartisan ? !source->right : source->right;
    // Preview and committed scenes must share one ordering authority, including
    // a drag order retained after collapsing back to a single tile.
    visual.cards = cardsForWorkspace(monitor, target ? target : origin, target ? WORKSPACE_INVALID : swipe->requestedTarget);
    for (auto& card : visual.cards) {
        const auto old=std::ranges::find_if(source->cards,[&](const Card& c) { return cardID(c)==cardID(card); });
        if (old!=source->cards.end()) card=*old;
    }
    visual.geometry = clustered(*source) ? source->geometry : stage::layout(visual.base.w, visual.base.h, visual.cards.size(), settingsForSide(visual.right), std::nullopt, monitor->m_size.x);
    if (clustered(*source)) {
        // Freeze the shared scale during a gesture, but allow a newly created
        // workspace's outgoing card to extend this column's scroll range.
        visual.geometry.count=visual.cards.size();
        visual.geometry.maxScroll=visual.cards.empty()?0:std::max(0.0,visual.cards.size()*visual.geometry.cardHeight+
            (visual.cards.size()-1)*visual.geometry.cardGap+visual.geometry.paddingTop+visual.geometry.paddingBottom-visual.geometry.height);
    }
    visual.scroll = visual.geometry.clampScroll(visual.scroll);
    const auto tiledOffset = desktop(visual).pos() - desktop(*source).pos();
    for (std::size_t i = 0; i < visual.cards.size(); ++i) {
        auto& card = visual.cards[i];
        const auto old = std::ranges::find_if(source->cards, [&](const auto& c) { return c.workspace == card.workspace; });
        card.shift = old == source->cards.end() ? 0 : cardTop(*source, std::distance(source->cards.begin(), old)) - visual.geometry.cardTop(i, visual.scroll);
        card.shiftStart = Clock::now();
        updatePreviews(visual, card, tiledOffset);
    }
    visual.departingCards = source->cards;
    visual.departingGeometry = source->geometry;
    visual.departingScroll = source->scroll;
    visual.departingRight = source->right;
    visual.paneTransition = visual.right != source->right;
    std::vector<std::pair<PHLWINDOWREF, CBox>> origins;
    for (const auto& window : Desktop::windowState()->windows())
        if (window->m_monitor == monitor && (!clustered(*source) || window->m_workspace==origin || window->m_workspace==target) && window->mapped() && !window->isHidden() && !static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED))
            origins.emplace_back(window, setting("stage_window_decorations", 0) ? window->getFullWindowBoundingBox() :
                CBox{window->positionAnimation()->value(), window->sizeAnimation()->value()});
    startFlights(visual, workspaceKey(origin), source->cards, source->geometry, source->scroll, source->right, origins, target, false);
    for (auto& flight : visual.flights) {
        const auto window = flight.preview.window.lock();
        if (!window)
            continue;
        if (window->m_workspace == target) {
            flight.to = flight.preview.natural;
            if (!window->isFloating())
                flight.to.translate(tiledOffset);
        } else {
            for (std::size_t i = 0; i < visual.cards.size(); ++i) {
                const auto& card = visual.cards[i];
                if (card.workspace != window->m_workspace)
                    continue;
                const auto preview = std::ranges::find_if(card.previews, [&](const auto& p) { return p.window == window; });
                if (preview != card.previews.end())
                    flight.to = preview->target.copy().translate(Vector2D{sidebar(visual).x + visual.geometry.padding,
                        visual.base.y + visual.geometry.cardTop(i, visual.scroll)});
            }
        }
    }
    // Keep the card-sized endpoints, translating only the hidden sidebar end
    // beyond its own output edge. The other end remains the native desktop.
    const auto hiddenSidebarOffset = [&](bool right, double width) {
        return right ? monitor->m_position.x + monitor->m_size.x - (visual.base.x + visual.base.w) + width :
            -(visual.base.x - monitor->m_position.x + width);
    };
    for (auto& flight : visual.flights) {
        const auto window = flight.preview.window.lock();
        if (!window)
            continue;
        if (window->m_workspace == target && swipe->sourceCovered) {
            const double offset = hiddenSidebarOffset(source->right, source->geometry.bandWidth);
            flight.from.translate(Vector2D{offset, 0.0});
            if (flight.fromViewport) flight.fromViewport->box.x += offset;
            flight.offscreen = true;
        } else if (window->m_workspace != target && swipe->targetCovered) {
            const double offset = hiddenSidebarOffset(visual.right, visual.geometry.bandWidth);
            flight.to.translate(Vector2D{offset, 0.0});
            if (flight.toViewport) flight.toViewport->box.x += offset;
            flight.offscreen = true;
        }
    }
    swipe->prepared = true;
    updatePreviewLiveness();
    armMotion();
}

void StageController::Impl::updateSwipe(double delta) {
    if (sessionLocked())
        return;

    if (!swipe || swipe->released)
        return;
    ++swipeUpdates;
    const auto monitor = swipe->monitor.lock();
    if (!monitor || monitor->m_activeWorkspace != swipe->origin || !ownsTransition(monitor->m_activeWorkspace, true) || Desktop::focusState()->monitor() != monitor) {
        clearSwipe();
        return;
    }
    auto* native = swipe->native;
    const double distance = std::max(1.0, numberSetting("gestures:workspace_swipe_distance", 300));
    native->m_avgSpeed = (native->m_avgSpeed * native->m_speedPoints + std::abs(native->m_delta - delta)) / (native->m_speedPoints + 1);
    ++native->m_speedPoints;
    native->m_delta = std::clamp(delta, -distance, distance);
    if (numberSetting("gestures:workspace_swipe_direction_lock", 1)) {
        const int direction = native->m_delta < 0 ? -1 : 1;
        if (native->m_initialDirection && direction != native->m_initialDirection)
            native->m_delta = 0;
        else if (!native->m_initialDirection && std::abs(native->m_delta) > numberSetting("gestures:workspace_swipe_direction_lock_threshold", 10))
            native->m_initialDirection = direction;
    }
    if (std::abs(native->m_delta) < 0.001) {
        swipe->progress = 0;
        Monitor::Damage::monitor(monitor);
        return;
    }
    const bool left = native->m_delta < 0;
    const bool useR = numberSetting("gestures:workspace_swipe_use_r", 0);
    auto* tiles=TilesController::get();
    const bool tileOwned=tiles && tiles->enabled(monitor);
    const bool create = numberSetting("gestures:workspace_swipe_create_new", 1);
    auto id = tileOwned?tiles->workspaceSwipeTarget(monitor,swipe->tile,left?-1:1).value_or(WORKSPACE_INVALID) :
        resolveWorkspaceKey(useR ? (left ? "r-1" : "r+1") : (left ? "m-1" : "m+1")).id;
    if (!tileOwned && !left && id <= workspaceKey(swipe->origin) && create)
        id = resolveWorkspaceKey("r+1").id;
    if ((!tileOwned && left && id >= workspaceKey(swipe->origin)) || id == WORKSPACE_INVALID || id == workspaceKey(swipe->origin)) {
        native->m_delta = 0;
        swipe->progress = 0;
        return;
    }
    swipe->requestedTarget = id;
    const auto target = workspaceForKey(id);
    if ((target && target->m_monitor == monitor) || (!target && create)) {
        if (!swipe->prepared || swipe->target != target || swipe->visual.active != id)
            prepareSwipe(target);
        swipe->progress = std::clamp(std::abs(native->m_delta) / distance, 0.0, 1.0);
        Monitor::Damage::monitor(monitor);
    } else {
        swipe->target.reset();
        swipe->prepared = false;
        swipe->progress = 0;
        if (!create)
            native->m_delta = 0;
    }
    if (numberSetting("gestures:workspace_swipe_forever", 0) && std::abs(native->m_delta) >= distance) {
        const auto session = native->sessionID();
        endSwipe();
        swipeBeginThunk(native, monitor);
        // Native trackpad/touch owners keep the same session across segments,
        // as Input::CUnifiedWorkspaceSwipeGesture::update() does for native forever.
        native->m_sessionID = session;
    }
}

void StageController::Impl::endSwipe() {
    if (sessionLocked())
        return;

    if (!swipe || swipe->released)
        return;
    const auto monitor = swipe->monitor.lock();
    if (!monitor || monitor->m_activeWorkspace != swipe->origin || !ownsTransition(monitor->m_activeWorkspace, true)) {
        clearSwipe();
        return;
    }
    auto* native = swipe->native;
    const double distance = std::max(1.0, numberSetting("gestures:workspace_swipe_distance", 300));
    const double force = numberSetting("gestures:workspace_swipe_min_speed_to_force", 30);
    const bool commit = !swipe->cancelled && std::abs(native->m_delta) >= 2 &&
        (std::abs(native->m_delta) >= distance * numberSetting("gestures:workspace_swipe_cancel_ratio", 0.5, 0, 1) || (force > 0 && native->m_avgSpeed >= force));
    native->cancel();
    swipe->released = true;
    swipe->releaseFrom = swipe->progress;
    swipe->releaseTo = commit ? 1 : 0;
    swipe->releaseStart = Clock::now();
    swipe->releaseDuration = std::clamp(setting("stage_transition_ms", 300), 0L, 2000L) * std::abs(swipe->releaseTo - swipe->releaseFrom);
    std::vector<std::pair<WorkspaceKey,double>> presentedTops;
    if (swipe->prepared) for (size_t i=0;i<swipe->visual.cards.size();++i)
        presentedTops.emplace_back(cardID(swipe->visual.cards[i]),swipe->visual.base.y+cardTop(swipe->visual,i));
    if (commit) {
        if (swipe->prepared) {
            for (auto& flight : swipe->visual.flights) {
                retargetFlight(flight, swipe->progress, monitor);
            }
            swipe->releaseDuration = std::max(16.0, swipe->releaseDuration);
        }
        auto target = swipe->target.lock();
        if (!target && swipe->requestedTarget != WORKSPACE_INVALID && numberSetting("gestures:workspace_swipe_create_new", 1))
            target = createWorkspaceForKey(swipe->requestedTarget, monitor->m_id);
        if (!target) {
            clearSwipe();
            return;
        }
        swipe->target = target;
        swipe->committed = true;
        monitor->changeWorkspace(target, Monitor::WORKSPACE_CHANGE_NO_MOUSE_MOVE);
        if (!swipe)
            return;
        if (swipe->prepared) {
            auto* actual = screenFor(monitor,swipe->tile);
            if (!actual || actual->suspended) {
                clearSwipe();
                return;
            }
            // Native activation synchronizes the final list. Continue passive
            // cards from the last gesture-owned positions rather than replaying
            // their old pre-gesture slots when the owner changes.
            for (size_t i=0;i<actual->cards.size();++i) {
                auto& card=actual->cards[i];
                const auto top=std::ranges::find_if(presentedTops,[&](const auto& entry) { return entry.first==cardID(card); });
                if (top==presentedTops.end()) continue;
                card.shift=top->second-actual->base.y-actual->geometry.cardTop(i,actual->scroll);
                card.shiftStart=Clock::now();
                if (card.shift!=0) armMotion();
            }
            swipe->visual.cards = actual->cards;
            swipe->visual.geometry = actual->geometry;
            swipe->visual.scroll = actual->scroll;
            for (auto& flight : swipe->visual.flights) {
                const auto window = flight.preview.window.lock();
                if (!window)
                    continue;
                const auto next = std::ranges::find_if(actual->flights, [&](const auto& f) { return f.preview.window == window; });
                if (flight.offscreen) {
                    if (window->m_workspace == target) {
                        window->positionAnimation()->warp();
                        window->sizeAnimation()->warp();
                        flight.to = setting("stage_window_decorations", 0) ? window->getFullWindowBoundingBox() :
                            CBox{window->positionAnimation()->value(), window->sizeAnimation()->value()};
                    }
                    continue;
                }
                if (next != actual->flights.end()) {
                    flight.to = next->to;
                    flight.toViewport = next->toViewport;
                } else if (actual->covered && window->m_workspace == target) {
                    window->positionAnimation()->warp();
                    window->sizeAnimation()->warp();
                    flight.to = setting("stage_window_decorations", 0) ? window->getFullWindowBoundingBox() :
                        CBox{window->positionAnimation()->value(), window->sizeAnimation()->value()};
                }
            }
            actual->flights.clear();
            actual->paneTransition = false;
            actual->departingCards.clear();
        } else {
            clearSwipe();
            return;
        }
    }
    if (!swipe->prepared || swipe->releaseDuration <= 0)
        clearSwipe();
    else
        armMotion();
}

void StageController::Impl::damage(const Screen& screen) {
    if (const auto monitor = screen.monitor.lock(); monitor && Render::renderer())
        Monitor::Damage::monitor(monitor);
}

bool StageController::Impl::installHooks() {
    static_assert(std::is_same_v<RecheckFn, decltype(&recheckThunk)>);
    static_assert(std::is_same_v<DragEndFn, decltype(&dragThunk)>);
    static_assert(std::is_same_v<WindowFocusFn, decltype(&windowFocusThunk)>);
    static_assert(std::is_same_v<ScrollFocusFn, decltype(&scrollFocusThunk)>);
    static_assert(std::is_same_v<WindowAtFn, decltype(&windowAtThunk)>);
    static_assert(std::is_same_v<RoundingFn, decltype(&roundingThunk)>);
    HYMISSION_NATIVE_HOOK_ABI(RoundingFn, Desktop::View::CWindowPresentation, Desktop::View::CWindowPresentation, rounding);
    static_assert(std::is_same_v<RenderWindowFn, decltype(&renderWindowThunk)>);
    static_assert(std::is_same_v<SurfaceBoxFn, decltype(&surfaceBoxThunk)>);
    static_assert(std::is_same_v<SurfaceVisibleFn, decltype(&surfaceVisibleThunk)>);
    static_assert(std::is_same_v<SurfaceUVFn, decltype(&surfaceUVThunk)>);
    HYMISSION_NATIVE_HOOK_ABI(SurfaceUVFn, Render::IElementRenderer, Render::IElementRenderer, calculateUVForSurface);
    static_assert(std::is_same_v<AddPassFn, decltype(&addPassThunk)>);
    static_assert(std::is_same_v<WorkspaceAnimationFn, decltype(&workspaceAnimationThunk)>);
    HYMISSION_NATIVE_HOOK_ABI(ChangeWorkspaceFn, Monitor::CMonitor, Monitor::CMonitor, changeWorkspace);
    static_assert(std::is_same_v<ChangeWorkspaceFn, decltype(&changeWorkspaceThunk)>);
    static_assert(std::is_same_v<SwipeBeginFn, decltype(&swipeBeginThunk)>);
    static_assert(std::is_same_v<BlurFramebufferFn, decltype(&blurFramebufferThunk)>);
    static_assert(std::is_same_v<FadeoutsFn, decltype(&fadeoutsThunk)>);
    if (hooksReady)
        return true;
    if (hookFailure)
        return false;
    const auto find = [&](const char* name, const char* qualified) -> void* {
        void* address=hooks::findSymbol(hooks::findFunctions(handle,name),qualified);
        if (!address)
            error = std::string("stage disabled: missing symbol ") + qualified;
        return address;
    };
    const auto attach = [&](hooks::Lease* hook, const char* name) {
        if (hook && hook->hook()) {
            return true;
        }
        error = std::string("stage disabled: failed to attach ") + name;
        return false;
    };
    const auto area = find("recheckWorkArea", "Layout::CSpace::recheckWorkArea()");
    const auto drag = find("dragEnd", "Layout::Supplementary::CDragStateController::dragEnd()");
    const auto scrollFocus = find("focusOnInput", "Layout::Tiled::CScrollingAlgorithm::focusOnInput(Hyprutils::Memory::CSharedPointer<Layout::ITarget>, Layout::Tiled::CScrollingAlgorithm::eInputMode)");
    const auto windowFocus = find("rawWindowFocus", "Desktop::CFocusState::rawWindowFocus(Hyprutils::Memory::CSharedPointer<Desktop::View::CWindow>, Desktop::eFocusReason, Hyprutils::Memory::CSharedPointer<CWLSurfaceResource>)");
    const auto hit = find("windowAt", "Desktop::CViewHitTester::windowAt(Hyprutils::Math::Vector2D const&, unsigned short, Hyprutils::Memory::CSharedPointer<Desktop::View::CWindow>) const");
    const auto rounding = find("rounding", "Desktop::View::CWindowPresentation::rounding()");
    const auto surfaceBox = find("getTexBox", "CSurfacePassElement::getTexBox()");
    const auto surfaceVisible = find("visibleRegion", "CSurfacePassElement::visibleRegion(Render::CRenderContext&, bool&)");
    const auto surfaceUV = find("calculateUVForSurface", "Render::IElementRenderer::calculateUVForSurface(Render::CRenderContext&, Hyprutils::Memory::CSharedPointer<Desktop::View::CWindow>, Hyprutils::Memory::CSharedPointer<CWLSurfaceResource>, Hyprutils::Memory::CSharedPointer<Monitor::CMonitor>, bool, Hyprutils::Math::Vector2D const&, bool)");
    const auto addPass = find("addPassElement", "Render::IHyprRenderer::addPassElement(Render::CRenderContext&, Hyprutils::Memory::CUniquePointer<IPassElement>&&)");
    const auto fadeouts = find("renderFadeouts", "Render::IHyprRenderer::renderFadeouts(Render::CRenderContext&, Hyprutils::Memory::CSharedPointer<Monitor::CMonitor>, Desktop::eFadeoutPlane, Hyprutils::Memory::CSharedPointer<Workspace::CHLWorkspace>)");
    const auto workspaceAnimation = find("startAnimation", "Animation::Workspace::startAnimation(Hyprutils::Memory::CSharedPointer<Workspace::CHLWorkspace>, Animation::Workspace::eAnimationType, bool, bool, std::optional<std::__cxx11::basic_string<char, std::char_traits<char>, std::allocator<char> > >)");
    const auto changeWorkspace = find("changeWorkspace", "Monitor::CMonitor::changeWorkspace(Hyprutils::Memory::CSharedPointer<Workspace::CHLWorkspace> const&, Monitor::eWorkspaceChangeProps)");
    renderWindow = reinterpret_cast<RenderWindowFn>(find("renderWindow", "Render::IHyprRenderer::renderWindow(Render::CRenderContext&, Hyprutils::Memory::CSharedPointer<Desktop::View::CWindow>, Hyprutils::Memory::CSharedPointer<Monitor::CMonitor>, Render::SWindowRenderPresentation const&, std::chrono::time_point<std::chrono::_V2::steady_clock, std::chrono::duration<long, std::ratio<1l, 1000000000l> > > const&, bool, Render::eRenderPassMode, bool, bool)"));
    shouldBlur = reinterpret_cast<ShouldBlurFn>(find("shouldBlur", "Desktop::View::CWindow::shouldBlur(Render::SWindowRenderPresentation const&) const"));
    if (area && drag && windowFocus && scrollFocus && hit && rounding && surfaceBox && surfaceVisible && surfaceUV && addPass && fadeouts && workspaceAnimation && changeWorkspace && renderWindow && shouldBlur && Render::GL::gl()) {
        areaHook = hooks::create(handle, area, hooks::target(&recheckThunk));
        if (areaHook) areaHook->priority=10; // native -> tile geometry -> Stage reservation
        dragHook = hooks::create(handle, drag, hooks::target(&dragThunk));
        windowFocusHook = hooks::create(handle, windowFocus, hooks::target(&windowFocusThunk));
        scrollFocusHook = hooks::create(handle, scrollFocus, hooks::target(&scrollFocusThunk));
        hitHook = hooks::create(handle, hit, hooks::target(&windowAtThunk));
        roundingHook = hooks::create(handle, rounding, hooks::target(&roundingThunk));
        if (!renderWindowHook)
            renderWindowHook = hooks::create(handle, reinterpret_cast<void*>(renderWindow), hooks::target(&renderWindowThunk));
        surfaceBoxHook = hooks::create(handle, surfaceBox, hooks::target(&surfaceBoxThunk));
        surfaceVisibleHook = hooks::create(handle, surfaceVisible, hooks::target(&surfaceVisibleThunk));
        surfaceUVHook = hooks::create(handle, surfaceUV, hooks::target(&surfaceUVThunk));
        addPassHook = hooks::create(handle, addPass, hooks::target(&addPassThunk));
        fadeoutsHook = hooks::create(handle, fadeouts, hooks::target(&fadeoutsThunk));
        workspaceAnimationHook = hooks::create(handle, workspaceAnimation, hooks::target(&workspaceAnimationThunk));
        changeWorkspaceHook = hooks::create(handle, changeWorkspace, hooks::target(&changeWorkspaceThunk));
        hooksReady = attach(areaHook, "work area") && attach(dragHook, "drag end") && attach(windowFocusHook, "drop focus") &&
            attach(scrollFocusHook, "scrolling desktop focus") && attach(hitHook, "window hit test") &&
            attach(roundingHook, "rounding") && attach(renderWindowHook, "window rendering") &&
            (overviewRendering || (attach(surfaceBoxHook, "surface box") && attach(surfaceVisibleHook, "surface visible region") && attach(surfaceUVHook, "surface UV"))) &&
            attach(addPassHook, "decoration pass") && attach(fadeoutsHook, "fading window clipping") &&
            attach(workspaceAnimationHook, "workspace animation") && attach(changeWorkspaceHook, "workspace change");
        if (hooksReady)
            renderWindow = reinterpret_cast<RenderWindowFn>(renderWindowHook->m_original);
    }
    if (!hooksReady) {
        releaseHooks();
        hookFailure = true;
        if (error.empty())
            error = "stage disabled: OpenGL renderer unavailable";
        if (auto* tiles=TilesController::get()) tiles->fail(error);
        LOG(Log::ERR, "[hymission] {}", error);
        HyprlandAPI::addNotification(handle, "[hymission] " + error, CHyprColor(1.0, 0.3, 0.2, 1.0), 8000);
    } else {
        // Soft effects are optional. Missing blur interception must never
        // disable the independent viewport clip or Stage itself.
        (void)ensureEdgeHook();
        if (!blurFramebufferHook)
            LOG(Log::WARN, "[hymission] Stage edge blur hook unavailable; retaining hard clipping");
    }
    return hooksReady;
}

bool StageController::Impl::ensureOverviewRenderHook() {
    if (!renderWindowHook) {
        const auto source=hooks::findSymbol(hooks::findFunctions(handle,"renderWindow"),
            "Render::IHyprRenderer::renderWindow(Render::CRenderContext&, Hyprutils::Memory::CSharedPointer<Desktop::View::CWindow>, Hyprutils::Memory::CSharedPointer<Monitor::CMonitor>, Render::SWindowRenderPresentation const&, std::chrono::time_point<std::chrono::_V2::steady_clock, std::chrono::duration<long, std::ratio<1l, 1000000000l> > > const&, bool, Render::eRenderPassMode, bool, bool)",true);
        if (!source) return false;
        renderWindowHook=hooks::create(handle,source,hooks::target(&renderWindowThunk));
    }
    if (!renderWindowHook || !renderWindowHook->hook()) return false;
    (void)ensureEdgeHook();
    return true;
}

bool StageController::Impl::ensureEdgeHook() {
    if (blurFramebufferHook) return true;
    return edgeHookAttempt.run([&] {
    constexpr auto signature="Render::IHyprRenderer::blurMainFramebuffer(Render::CRenderContext&, float, Hyprutils::Math::CRegion const&, Render::SBlurContext const&)";
    void* address=hooks::findSymbol(hooks::findFunctions(handle,"blurMainFramebuffer"),signature,true);
    if (!address) return false;
    blurFramebufferHook=hooks::create(handle,address,hooks::target(&blurFramebufferThunk));
    if (blurFramebufferHook && blurFramebufferHook->hook()) return true;
    hooks::remove(handle,blurFramebufferHook); blurFramebufferHook=nullptr;
    return false;
    });
}

void StageController::Impl::releaseHooks() {
    renderWindow=nullptr;
    shouldBlur=nullptr;
    edgeHookAttempt.release();
    for (auto** hook : {&areaHook, &dragHook, &windowFocusHook, &scrollFocusHook, &hitHook, &roundingHook, &renderWindowHook, &surfaceBoxHook, &surfaceVisibleHook, &surfaceUVHook, &addPassHook,
                        &workspaceAnimationHook, &changeWorkspaceHook, &blurFramebufferHook, &fadeoutsHook}) {
        if (!*hook)
            continue;
        (*hook)->unhook();
        hooks::remove(handle, *hook);
        *hook = nullptr;
    }
    hooksReady = false;
}

void StageController::Impl::initialize() {
    auto& events = Event::bus()->m_events;
    listeners.emplace_back(events.config.reloaded.listen([this] {
        // Direct plugin loads queue an initial sync before the config reload.
        // Only the first completed reload supplies the startup default.
        if (!startupVisibility) {
            startupVisibility = setting("stage_enabled", 0) != 0;
            if (!runtimeVisible && !visibilityGesture)
                visibility = visibilityFrom = visibilityTarget = *startupVisibility ? 1 : 0;
        }
        edgeHookAttempt.reset();
        reconfigure = true;
        request();
    }));
    listeners.emplace_back(events.config.props_refreshed.listen([this](bool) { request(); }));
    listeners.emplace_back(events.monitor.layoutChanged.listen([this] { request(); }));
    listeners.emplace_back(events.monitor.added.listen([this](PHLMONITOR) { request(); }));
    listeners.emplace_back(events.monitor.preRemoved.listen([this](PHLMONITOR) { StageController::cancelTileTransfer(); }));
    listeners.emplace_back(events.monitor.removed.listen([this](PHLMONITOR) { request(); }));
    listeners.emplace_back(events.workspace.active.listen([this](PHLWORKSPACE) { request(); }));
    listeners.emplace_back(events.workspace.createdEarly.listen([this](PHLWORKSPACEREF) { request(); }));
    listeners.emplace_back(events.workspace.removed.listen([this](PHLWORKSPACEREF) { request(); }));
    listeners.emplace_back(events.workspace.moveToMonitor.listen([this](PHLWORKSPACE, PHLMONITOR) { request(); }));
    listeners.emplace_back(events.workspace.specialActive.listen([this](PHLWORKSPACE, PHLMONITOR) { request(); }));
    listeners.emplace_back(events.window.open.listen([this](PHLWINDOW) { request(); }));
    listeners.emplace_back(events.window.close.listen([this](PHLWINDOW window) {
        if ((TilesController::get() && TilesController::get()->transferMember(window)) || std::ranges::find(tileDragMembers,window)!=tileDragMembers.end()) StageController::cancelTileTransfer();
        request();
    }));
    listeners.emplace_back(events.window.destroy.listen([this](const PHLWINDOWREF& ref) {
        if (std::ranges::find(tileDragMembers,ref)!=tileDragMembers.end()) StageController::cancelTileTransfer();
        request();
    }));
    listeners.emplace_back(events.window.floating.listen([this](PHLWINDOW) { request(); }));
    listeners.emplace_back(events.window.fullscreen.listen([this](PHLWINDOW) { request(); }));
    listeners.emplace_back(events.window.title.listen([this](PHLWINDOW) { request(); }));
    listeners.emplace_back(events.window.moveToWorkspace.listen([this](PHLWINDOW, PHLWORKSPACE) { request(); }));
    listeners.emplace_back(events.input.mouse.move.listen([this](const Vector2D& position, Event::SCallbackInfo& info) {
        if (sessionLocked())
            return;
        if (const auto workspace = hoverCenterGuardWorkspace.lock()) {
            const auto monitor = workspace->m_monitor.lock();
            if (!enabled || blocked() || !setting("stage_click_hover_recenter_guard", 1) ||
                !monitor || monitor->m_activeWorkspace != workspace || position.x < hoverCenterGuardX)
                hoverCenterGuardWorkspace.reset();
            hoverCenterGuardX = position.x;
        }
        pointer();
        if (tileDragPending) info.cancelled=true;
        const auto* drag = Layout::mgr()->dragController().get();
        if (!info.cancelled && hit(position).first && (!drag || !drag->target()) && !Input::mgr()->hasHeldButtons()) {
            Seat::mgr()->setPointerFocus(nullptr, {});
            info.cancelled = true;
        }
    }));
    listeners.emplace_back(events.input.mouse.button.listen([this](const IPointer::SButtonEvent& event, Event::SCallbackInfo& info) {
        const auto copy = event;
        button(copy, info);
    }));
    listeners.emplace_back(events.input.mouse.axis.listen([this](const IPointer::SAxisEvent& event, Event::SCallbackInfo& info) {
        if (sessionLocked())
            return;
        axis(event, info);
    }));
    listeners.emplace_back(events.gesture.swipe.update.listen([this](const IPointer::SSwipeUpdateEvent&, Event::SCallbackInfo&) {
        if (sessionLocked())
            return;
        ++rawSwipeUpdates;
    }));
    listeners.emplace_back(events.gesture.swipe.end.listen([this](const IPointer::SSwipeEndEvent& event, Event::SCallbackInfo&) {
        if (sessionLocked())
            return;
        if (swipe)
            swipe->cancelled = event.cancelled;
    }));
    listeners.emplace_back(events.input.keyboard.key.listen([this](const IKeyboard::SKeyEvent& event, Event::SCallbackInfo& info) {
        if (sessionLocked())
            return;
        if (event.keycode==KEY_ESC && event.state==WL_KEYBOARD_KEY_STATE_PRESSED && (tileDragPending || tileDragCandidate || legacyTileOwner)) {
            StageController::cancelTileTransfer(); info.cancelled=true;
        }
        if (event.state == WL_KEYBOARD_KEY_STATE_PRESSED)
            silentDropWindow.reset();
        const auto* drag = Layout::mgr()->dragController().get();
        if (event.keycode == KEY_ESC && event.state == WL_KEYBOARD_KEY_STATE_PRESSED && thumbnailDrag) {
            thumbnailDrag.reset();
            clearDragHover();
        }
        if (event.keycode == KEY_ESC && event.state == WL_KEYBOARD_KEY_STATE_PRESSED && drag && drag->mode() == MBIND_MOVE && drag->target()) {
            cancelDrop = true;
            lastDragged = drag->target()->window();
        }
    }));
    listeners.emplace_back(events.render.stage.listen([this](Event::SRenderStageEvent event) {
        if (event.context) {
            RenderContextScope scope{event.context->get()};
            renderStage(event.stage);
        } else
            renderStage(event.stage);
    }));
    listeners.emplace_back(events.render.preChecks.listen([this](PHLMONITOR monitor) {
        if (!enabled || rendering)
            return;
        auto* screen = screenFor(monitor);
        if (screen && screen->geometry.enabled() && screen->shown > 0 && !renderBlocked(monitor) && !monitor->m_activeSpecialWorkspace)
            monitor->m_solitaryClient.reset(); // per-output: compose the slide before resuming direct scanout
        if (!screen || !sameBox(screen->base, screenBase(monitor,screen->tile)) || screen->scale != monitor->m_scale || screen->transform != static_cast<int>(monitor->m_transform))
            request();
        else if (screen->suspended != (blocked() || !!monitor->m_activeSpecialWorkspace))
            request();
    }));
    if (SessionLock::mgr()) {
        listeners.emplace_back(SessionLock::mgr()->m_events.lock.listen([this] { cancelInput(); }));
        listeners.emplace_back(SessionLock::mgr()->m_events.unlock.listen([this] { request(); }));
    }
    request();
}

void StageController::Impl::cancelInput() {
    StageController::cancelTileTransfer();
    if (auto* tiles=TilesController::get(); tileDragPending && tiles) tiles->finishTransfer(false);
    tileDragPending=false; tileDragWorkspace.reset(); tileDragClicked.reset();
    deferred.reset();
    canvasRelease.reset();
    canvasScrolls.clear();
    stopTimer(refreshTimer);
    stopTimer(motionTimer);
    clearSwipe();
    if (Input::workspaceSwipe()) {
        Input::workspaceSwipe()->cancel();

    }
    // Release a native grab without running Stage's drop/activation tail.
    if (auto* drag = Layout::mgr()->dragController().get(); dragHook && drag && drag->target())
        reinterpret_cast<DragEndFn>(dragHook->m_original)(drag);

    clearDragHover();
    thumbnailDrag.reset();
    pressed.reset();
    pressedSyntheticId = 0;
    pressMonitor.reset();
    reorderArmed = false;
    clearReorderPreview();
    swallowedButtons.clear();
    lastDragged.reset();
    cancelDrop = false;
    silentDropWindow.reset();
    silentDropSource.reset();
    hoverCenterGuardWorkspace.reset();
    hoverFocus = false;
    visibilityGesture = false;
    visibilityDelta = 0;
    // Return to the last committed visibility, without an animation/gesture end.
    visibility = visibilityFrom = visibilityTarget = requestedVisibility() ? 1 : 0;
    overviewExitScreens.clear();
    stagePassQueued = false;
    for (auto& screen : screens) {
        screen.suspended = true;
        screen.hovered.reset();
        screen.reorderHover.reset();
        screen.reorderTo.reset();
        screen.flights.clear();
        screen.departingCards.clear();
        screen.paneTransition = false;
        screen.frozenWidth.reset();
        screen.shown = screen.slideFrom = screen.covered ? 0 : 1;
        for (auto& card : screen.cards)
            card.shift = card.previewFrom = card.previewTo = 0;
        damage(screen);
    }
    updatePreviewLiveness();
    forceRefresh = true;
}

void StageController::Impl::request(bool dirty) {
    if (sessionLocked())
        return;

    if (shuttingDown || rendering)
        return;
    forceRefresh |= dirty;
    if (deferred || !EventLoop::mgr())
        return;
    deferred = IdleTask::later([this] {
        deferred.reset();
        sync();
    });
}

void StageController::Impl::afterRecheck(Layout::CSpace* space) {
    if (sessionLocked())
        return;

    if (!enabled || !space)
        return;
    const auto workspace = space->workspace();
    if (!workspace || (workspace->type() == Workspace::eWorkspaceType::SPECIAL))
        return;
    const auto monitor = workspace->m_monitor.lock();
    auto* screen = screenForWorkspace(workspace);
    if (!screen || (!screen->geometry.enabled() && !clustered(*screen)) ||
        (maximizeCover && Fullscreen::controller()->getFullscreenModes(workspace).internal == Fullscreen::FSMODE_MAXIMIZED)) {
        // Nothing is reserved now, e.g. the last sidebar card went away. The
        // native recheck does not touch column widths. Retain the records so
        // a later unmaximize can recognize Hyprland's saved scaled fraction.
        fitColumns(workspace, 1);
        return;
    }
    // Each invocation starts from the original recheckWorkArea output. Retain
    // workspace gaps, including float gaps, and never compound our reservation.
    // Native layouts receive the remaining desktop width; scrolling column
    // fractions then resolve against that narrower viewport and no second
    // raster-scale is applied. A scrolling tape spread over several columns
    // keeps its pixel widths through scaled fractions in the narrowed viewport;
    // floating placement still uses the visible part.
    const bool push = !clustered(*screen) && pushesScrollingTape(workspace);
    const double nativeWidth = space->m_workArea.w;
    for (auto* box : {&space->m_workArea, &space->m_floatingWorkArea}) {
        const auto area = clustered(*screen) ? stage::scaleDesktopRect(rect(*box), rect(baseArea(monitor)), desktopReservation(*screen), visibility)
                                             : stage::reservedWorkArea(rect(*box), desktopReservation(*screen), visibility, screen->right);
        *box = hymission::box(area);
    }
    fitColumns(workspace, push ? stage::pushedColumnScale(nativeWidth, desktopReservation(*screen), visibility) : 1);
    if (!syncing && !sameBox(screen->base, screenBase(monitor,screen->tile)))
        request();
}

size_t StageController::Impl::referenceCardCount(const PHLMONITOR& monitor,const PHLWORKSPACE& active) const {
    auto* tiles=TilesController::get();
    size_t count=0;
    if (!tiles) return count;
    for (const auto& view:tiles->views(monitor)) {
        const auto workspace=active && tiles->preferredTile(active,monitor)==view.id?active:view.workspace;
        count=std::max(count,cardsForWorkspace(monitor,workspace).size());
    }
    return count;
}

std::vector<StageController::Impl::Card> StageController::Impl::cardsForWorkspace(const PHLMONITOR& monitor, const PHLWORKSPACE& activeWorkspace, WorkspaceKey pendingActive) const {
    const auto workspaces = State::Workspace::state()->workspacesCopy();
    const bool showEmpty = setting("stage_show_empty", 0) != 0;
    std::vector<Card> targets;
    for (const auto& workspace : workspaces) {
        if ((workspace->type() == Workspace::eWorkspaceType::SPECIAL) || workspace->m_monitor != monitor)
            continue;
        if (auto* tiles=TilesController::get();tiles && tiles->available()) {
            const auto home=tiles->preferredTile(activeWorkspace,monitor);
            if (tiles->preferredTile(workspace,monitor)!=home) continue;
        }
        if (setting("stage_show_active", 0) == 0 && (pendingActive != WORKSPACE_INVALID ? workspaceKey(workspace) == pendingActive : workspace == activeWorkspace))
            continue;
        if (!showEmpty && workspace->getWindowCount(std::nullopt, false) == 0)
            continue;
        targets.emplace_back(Card{.workspace = workspace});
    }
    // Synthetic slots. `stage_empty_slots = N` always lists ids 1..N (and up
    // to the highest listed card). `stage_show_empty = 1` additionally keeps
    // the numbering contiguous: a missing id below the highest numbered
    // workspace of this sidebar is listed as a slot, but ids owned by any
    // existing workspace (the hidden active one, other tiles, other
    // monitors) are never synthesized there.
    WorkspaceKey slotCeiling = 0, gapCeiling = 0;
    if (const long emptySlots = setting("stage_empty_slots", 0); emptySlots > 0) {
        slotCeiling = static_cast<WorkspaceKey>(emptySlots);
        for (const auto& card : targets)
            slotCeiling = std::max(slotCeiling, cardID(card));
    }
    std::unordered_set<WorkspaceKey> existingIds, otherMonitorIds, listedIds;
    if (showEmpty || slotCeiling > 0) {
        for (const auto& card : targets)
            listedIds.insert(cardID(card));

        const auto* tiles = TilesController::get();
        const bool tiled = tiles && tiles->available();
        for (const auto& workspace : workspaces) {
            if (!workspace || workspace->type() == Workspace::eWorkspaceType::SPECIAL)
                continue;
            const auto id = workspaceKey(workspace);
            if (showEmpty)
                existingIds.insert(id);
            if (workspace->m_monitor != monitor)
                otherMonitorIds.insert(id);
            else if (showEmpty && (!tiled || tiles->preferredTile(workspace, monitor) == tiles->preferredTile(activeWorkspace, monitor)))
                gapCeiling = std::max(gapCeiling, id);
        }
    }
    const auto ceiling = std::max(slotCeiling, gapCeiling);
    for (WorkspaceKey index = 0; index < ceiling; ++index) {
        const WorkspaceKey id = index + 1;
        if (listedIds.contains(id) || (id <= slotCeiling ? otherMonitorIds : existingIds).contains(id))
            continue;
        targets.emplace_back(Card{.syntheticId = id});
    }
    std::ranges::sort(targets, [](const Card& a, const Card& b) {
        const auto ida = cardID(a), idb = cardID(b);
        if ((ida > 0) != (idb > 0))
            return ida > 0;
        return ida > 0 ? ida < idb :
            (a.workspace.lock() && b.workspace.lock() && a.workspace.lock()->displayName() < b.workspace.lock()->displayName());
    });
    return targets;
}

void StageController::Impl::sync() {
    ++syncCalls;
    if (sessionLocked())
        return;

    if (syncing || shuttingDown)
        return;
    if (Render::renderer() && renderContext().m_data.pMonitor) {
        request(false);
        return;
    }
    syncing = true;
    const bool visible = requestedVisibility();
    if (!startupVisibility && !runtimeVisible && !visibilityGesture)
        visibility = visibilityFrom = visibilityTarget = visible ? 1 : 0;
    const bool wanted = visible || enabled || visibilityGesture || visibility > 0;
    const bool wasEnabled = enabled;
    enabled = wanted && installHooks();
    if (!enabled) {
        restoreFittedColumns();
        canvasRelease.reset();
        canvasScrolls.clear();
        if (!TilesController::get() || std::ranges::none_of(State::monitorState()->monitors(), [](const auto& mon) { return TilesController::get()->enabled(mon); }))
            edgeEffect.reset();
        clearSwipe();
        stopTimer(refreshTimer);
        stopTimer(motionTimer);
        auto previous = std::move(screens);
        screens.clear();
        updatePreviewLiveness();
        if (wasEnabled) {
            for (const auto& screen : previous) {
                if (const auto monitor = screen.monitor.lock()) {
                    Layout::mgr()->invalidateMonitorGeometries(monitor);
                    damage(screen);
                }
            }
            Input::mgr()->simulateMouseMovement();
        }
        forceRefresh = false;
        syncing = false;
        return;
    }
    if (reconfigure)
        edgeEffect.reset();
    if (swipe && (reconfigure || blocked()))
        clearSwipe();

    static auto gapsInValue = CConfigValue<Config::IComplexConfigValue>("general:gaps_in");
    static auto gapsOutValue = CConfigValue<Config::IComplexConfigValue>("general:gaps_out");
    const auto& inner = *static_cast<Config::CCssGapData*>(gapsInValue.ptr());
    const auto& outer = *static_cast<Config::CCssGapData*>(gapsOutValue.ptr());
    const double padding = setting("stage_padding", -1);
    const double cardGap = setting("stage_card_gap", -1);
    const double desktopGap = setting("stage_desktop_gap", -1);
    const stage::Settings raw{
        .minWidth = static_cast<double>(setting("stage_card_min_width", 120)),
        .maxWidth = static_cast<double>(setting("stage_card_max_width", 0)),
        .padding = padding < 0 ? static_cast<double>(outer.m_left) : padding,
        .cardGap = cardGap < 0 ? static_cast<double>(inner.m_top + inner.m_bottom) : cardGap,
        .desktopGap = desktopGap < 0 ? 0 : desktopGap,
        .paddingTop = padding < 0 ? static_cast<double>(outer.m_top) : padding,
        // Native windows already receive gaps_out on the reduced work area.
        // Add only the remainder of the desired two-sided inner gap here.
        .paddingRight = padding < 0 ? std::max(0.0, static_cast<double>(inner.m_left + inner.m_right - outer.m_left)) : padding,
        .paddingBottom = padding < 0 ? static_cast<double>(outer.m_bottom) : padding};
    settings = stage::normalize(raw);
    if ((reconfigure || !wasEnabled) && (raw.minWidth != settings.minWidth || raw.maxWidth != settings.maxWidth || raw.padding != settings.padding || raw.cardGap != settings.cardGap || raw.desktopGap != settings.desktopGap))
        LOG(Log::WARN, "[hymission] normalized invalid stage widths/padding/gaps");
    const bool nextMaximizeCover = setting("stage_maximize_cover_strip", 0) != 0;
    const bool changedPolicy = maximizeCover != nextMaximizeCover;
    maximizeCover = nextMaximizeCover;
    const bool nextSmartisan = setting("stage_smartisan_mode", 0) != 0;
    const bool changedMode = nextSmartisan != smartisan;
    if (changedMode)
        clearSwipe();
    smartisan = nextSmartisan;
    auto* drag = Layout::mgr()->dragController().get();
    const auto dragged = drag && drag->mode() == MBIND_MOVE && drag->target() ? drag->target()->window() : nullptr;
    if (dragged != lastDragged) {
        cancelDrop = false;
        lastDragged = dragged;
    }

    std::erase_if(screens, [&](const auto& screen) {
        const auto monitor = screen.monitor.lock();
        if (!monitor || std::ranges::find(State::monitorState()->monitors(), monitor) == State::monitorState()->monitors().end()) return true;
        if (auto* tiles=TilesController::get();tiles && tiles->available()) {
            auto views=tiles->views(monitor);
            return std::ranges::none_of(views,[&](const auto& v) { return v.id==screen.tile; });
        }
        return screen.tile!=0;
    });
    std::vector<PHLMONITOR> relayout;
    struct PendingFlight {
        PHLMONITOR monitor;
        tiles::Id tile;
        WorkspaceKey previous;
        std::vector<Card> cards;
        stage::Geometry geometry;
        double scroll;
        bool right;
        std::vector<std::pair<PHLWINDOWREF, CBox>> origins;
    };
    std::vector<PendingFlight> pendingFlights;
    const auto monitorSnapshot=State::monitorState()->monitors();
    for (const auto& monitor : monitorSnapshot) {
        auto views=TilesController::get()?TilesController::get()->views(monitor):std::vector<TilesController::View>{};
        if (views.empty()) views.push_back({monitor,monitor->m_activeWorkspace,0,CBox{monitor->m_position,monitor->m_size},true});
        const auto referenceCount=views.size()>1?referenceCardCount(monitor):0;
        for (const auto& view:views) {
        // Single-tile native activation updates the monitor before the tile
        // model's deferred reconcile; publish it in this synchronous refresh.
        const auto activeWorkspace=views.size()==1?monitor->m_activeWorkspace:view.workspace;
        auto* screen = screenFor(monitor,view.id);
        if (!screen) {
            screens.emplace_back();
            screen = &screens.back();
            screen->monitor = monitor;
            screen->tile=view.id;
        }
        screen->workspace=activeWorkspace;
        const auto base = screenBase(monitor,view.id);
        const auto oldGeometry = screen->geometry;
        const bool switching = screen->active != WORKSPACE_INVALID && activeWorkspace && screen->active != workspaceKey(activeWorkspace);
        const bool changedOutput = !sameBox(base, screen->base) || screen->scale != monitor->m_scale || screen->transform != static_cast<int>(monitor->m_transform);
        if (visibility == 1 && !visibilityGesture && !finishingOverview && switching && !changedOutput && !changedPolicy && !reconfigure && !blocked() && !screen->covered && !screen->suspended) {
            pendingFlights.push_back({monitor, view.id, screen->active, screen->cards, oldGeometry, screen->scroll, screen->right, {}});
            for (const auto& window : Desktop::windowState()->windows()) {
                if (window->m_monitor == monitor && (!view.id || window->m_workspace==activeWorkspace || workspaceKey(window->m_workspace)==screen->active) && window->mapped() && !window->isHidden() && !static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED))
                    pendingFlights.back().origins.emplace_back(window, setting("stage_window_decorations", 0) ? window->getFullWindowBoundingBox() :
                        CBox{window->positionAnimation()->value(), window->sizeAnimation()->value()});
            }
        }
        const bool oldRight = screen->right;
        if (!smartisan || changedMode || views.size()>1)
            screen->right = false;
        if (views.size()==1 && visibility == 1 && !visibilityGesture && !finishingOverview && smartisan && switching && !blocked() && !screen->covered && !screen->suspended)
            screen->right = !screen->right;
        const bool changedSide = oldRight != screen->right;
        if (changedSide && smartisan && switching && !changedOutput && !reconfigure && numberSetting("animations:enabled", 1) != 0 && setting("stage_transition_ms", 300) > 0) {
            screen->departingCards = screen->cards;
            screen->departingGeometry = oldGeometry;
            screen->departingScroll = screen->scroll;
            screen->departingRight = oldRight;
            screen->paneTransition = true;
            screen->paneStart = {};
        }
        screen->base = base;
        screen->scale = monitor->m_scale;
        screen->transform = static_cast<int>(monitor->m_transform);

        auto targets = cardsForWorkspace(monitor, activeWorkspace);
        bool changedCards = targets.size() != screen->cards.size();
        if (!changedCards) {
            for (std::size_t i = 0; i < targets.size(); ++i)
                changedCards |= screen->cards[i].workspace != targets[i].workspace || cardID(screen->cards[i]) != cardID(targets[i]);
        }
        struct OldCard {
            std::size_t index;
            double top;
        };
        std::unordered_map<WorkspaceKey, OldCard> oldCards;
        oldCards.reserve(screen->cards.size());
        for (std::size_t i = 0; i < screen->cards.size(); ++i)
            oldCards.try_emplace(cardID(screen->cards[i]), OldCard{i, cardTop(*screen, i) + screen->scroll});
        if (changedCards) {
            std::vector<Card> cards;
            cards.reserve(targets.size());
            for (const auto& target : targets) {
                const auto it = oldCards.find(cardID(target));
                // Never reuse a synthetic slot for a workspace that now exists
                // (or vice versa): the card's rendering path differs.
                if (it != oldCards.end()) {
                    auto& previous = screen->cards[it->second.index];
                    if (previous.workspace.lock() ? !target.syntheticId : !!target.syntheticId) {
                        cards.emplace_back(std::move(previous));
                        continue;
                    }
                }
                cards.push_back(target);
            }
            screen->cards = std::move(cards);
            screen->reorderTo.reset();
        }
        if (dragged && !screen->frozenWidth && oldGeometry.enabled())
            screen->frozenWidth = oldGeometry.cardWidth;
        if (!dragged)
            screen->frozenWidth.reset();
        const auto screenSettings = settingsForSide(screen->right);
        screen->geometry = views.size()>1 ?
            stage::tileLayout(baseArea(monitor).w,base.h,base.w,views.size(),targets.size(),referenceCount,screenSettings) :
            stage::layout(base.w,base.h,targets.size(),screenSettings,screen->frozenWidth,screen->tile?base.w:monitor->m_size.x);
        ensureBackground(*screen, monitor);
        const bool changedGeometry = changedSide || changedOutput || oldGeometry.reservation != screen->geometry.reservation || oldGeometry.cardHeight != screen->geometry.cardHeight ||
            oldGeometry.padding != screen->geometry.padding || oldGeometry.paddingTop != screen->geometry.paddingTop ||
            oldGeometry.paddingBottom != screen->geometry.paddingBottom || oldGeometry.cardGap != screen->geometry.cardGap;
        screen->scroll = screen->geometry.clampScroll(screen->scroll);
        if (changedCards || changedGeometry) {
            for (std::size_t i = 0; i < screen->cards.size(); ++i) {
                auto& card = screen->cards[i];
                const auto old = oldCards.find(cardID(card));
                card.shift = !finishingOverview && !blocked() && !changedOutput && numberSetting("animations:enabled", 1) && setting("stage_transition_ms", 300) > 0 && old != oldCards.end() ?
                    old->second.top - screen->geometry.cardTop(i, 0) : 0;
                card.shiftStart = Clock::now();
                // The old card tops already include any reorder preview offset.
                card.previewFrom = card.previewTo = 0;
                if (card.shift != 0)
                    armMotion();
            }
        }
        const WorkspaceKey active = activeWorkspace ? workspaceKey(activeWorkspace) : WORKSPACE_INVALID;
        const bool changedActive = screen->active != active;
        screen->active = active;
        const auto mode = activeWorkspace ? Fullscreen::controller()->getFullscreenModes(activeWorkspace).internal : Fullscreen::FSMODE_NONE;
        const bool cover = (TilesController::get() && TilesController::get()->monitorFullscreen(monitor)) || stage::coversStrip(mode == Fullscreen::FSMODE_FULLSCREEN ? stage::CoverMode::Fullscreen :
                                               mode == Fullscreen::FSMODE_MAXIMIZED ? stage::CoverMode::Maximized : stage::CoverMode::None, maximizeCover);
        const bool changedCover = screen->covered != cover;
        if (changedCover) {
            screen->slideFrom = screen->shown;
            screen->slideStart = Clock::now();
            screen->covered = cover;
            armMotion();
        }
        const bool suspended = blocked() || !!monitor->m_activeSpecialWorkspace;
        if (finishingOverview) {
            screen->shown = cover || !!monitor->m_activeSpecialWorkspace ? 0 : 1;
            screen->slideFrom = screen->shown;
        }
        const bool changedSuspension = screen->suspended != suspended;
        screen->suspended = suspended;
        if (suspended || cover || changedOutput || reconfigure)
            screen->flights.clear();
        else if (!switching && (changedCards || changedGeometry)) {
            // An empty outgoing workspace can die after native activation. Its
            // card disappearing must not erase the incoming workspace's flight.
            std::erase_if(screen->flights,[&](const auto& flight) {
                const auto window=flight.preview.window.lock();
                return !window || !window->mapped() || window->isHidden() || window->m_monitor!=monitor ||
                    (window->m_workspace!=activeWorkspace && std::ranges::none_of(screen->cards,[&](const auto& card) { return card.workspace==window->m_workspace; }));
            });
        }
        if (suspended || cover || changedOutput || reconfigure || changedMode || !screen->geometry.enabled()) {
            screen->paneTransition = false;
            screen->departingCards.clear();
        }
        // New or removed columns need rescaling even when the tape stays pushed.
        const bool push = !clustered(*screen) && pushesScrollingTape(activeWorkspace);
        const auto columns = push ? scrollingColumns(activeWorkspace) : std::vector<SP<Layout::Tiled::SColumnData>>{};
        const bool changedPush =
            screen->pushScrollingTape != push || !std::ranges::equal(screen->pushedColumns, columns, [](const auto& ref, const auto& column) { return ref.lock() == column; });
        screen->pushScrollingTape = push;
        screen->pushedColumns.assign(columns.begin(), columns.end());
        if (changedGeometry || changedPolicy || changedCover || changedPush || reconfigure)
            relayout.push_back(monitor);
        for (auto& card : screen->cards) {
            if (changedGeometry) {
                card.previews.clear();
                card.previewsReady = false;
            }
            card.dirty |= forceRefresh || changedGeometry || changedCards || changedActive || changedSuspension || changedCover;
        }
        if (changedGeometry || changedCards || changedActive || changedCover || changedSuspension)
            damage(*screen);
    }
        } // each tile
    for (const auto& monitor : relayout) {
        Layout::mgr()->invalidateMonitorGeometries(monitor);
        for (const auto& screen:screens) if (screen.monitor==monitor && screen.geometry.enabled())
            correctFloating(monitor,desktop(screen),screen.tile?screenWorkspace(screen):nullptr);
    }
    for (const auto& pending : pendingFlights) {
        if (auto* screen = screenFor(pending.monitor,pending.tile); screen && !screen->covered && !screen->suspended) {
            // Native layout owns the destination, but Stage owns its motion.
            // Resolve native layout animations once, after saving source boxes,
            // so a second position/size animation cannot continue after a flight.
            for (const auto& window : Desktop::windowState()->windows()) {
                if (window->m_monitor != pending.monitor || !window->mapped() || window->isHidden() || static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED) || window->onSpecialWorkspace())
                    continue;
                window->positionAnimation()->warp();
                window->sizeAnimation()->warp();
            }
            startFlights(*screen, pending.previous, pending.cards, pending.geometry, pending.scroll, pending.right, pending.origins,screenWorkspace(*screen));
        }
    }
    forceRefresh = false;
    reconfigure = false;
    syncing = false;
    refreshPreviews();
    updatePreviewLiveness();
    for (auto& screen : screens) {
        if (screen.paneTransition && screen.paneStart == Clock::time_point{}) {
            screen.paneStart = screen.flights.empty() ? Clock::now() : screen.flightStart;
            screen.paneDuration = std::clamp(setting("stage_transition_ms", 300), 0L, 2000L);
            armMotion();
        }
    }
    armRefresh();
}

void StageController::Impl::armRefresh() {
    if (sessionLocked())
        return;

    stopTimer(refreshTimer);
    if (!enabled || !EventLoop::mgr())
        return;
    const auto interval = std::clamp(setting("stage_refresh_ms", 16), 1L, 16L);
    refreshTimer = makeShared<EventLoop::CEventLoopTimer>(std::chrono::milliseconds(interval), [this, interval](SP<EventLoop::CEventLoopTimer> timer, void*) {
        if (sessionLocked() || shuttingDown)
            return;
        if (!deferred) {
            // Raw capture can release Stage without an output frame or a
            // workspace event. Reconcile promptly on suspension changes.
            const bool previewsBlocked = blocked();
            const bool suspensionChanged = std::ranges::any_of(screens, [&](const auto& screen) {
                const auto monitor = screen.monitor.lock();
                return monitor && screen.suspended != (previewsBlocked || !!monitor->m_activeSpecialWorkspace);
            });
            if (suspensionChanged) {
                request(false);
            } else {
                refreshPreviews(true);
                updatePreviewLiveness();
            }
        }
        if (refreshTimer == timer)
            timer->updateTimeout(std::chrono::milliseconds(interval));
    }, nullptr);
    EventLoop::mgr()->addTimer(refreshTimer);
}

void StageController::Impl::armMotion() {
    if (sessionLocked())
        return;

    if (motionTimer || !enabled)
        return;
    motionTimer = makeShared<EventLoop::CEventLoopTimer>(std::chrono::milliseconds(16), [this](SP<EventLoop::CEventLoopTimer>, void*) {
        stopTimer(motionTimer);
        motion();
    }, nullptr);
    EventLoop::mgr()->addTimer(motionTimer);
}

void StageController::Impl::motion() {
    if (sessionLocked())
        return;

    bool again = false;
    const auto now = Clock::now();
    if (!visibilityGesture && visibility != visibilityTarget) {
        const double duration = numberSetting("animations:enabled", 1) ? std::clamp(setting("stage_transition_ms", 300), 0L, 2000L) * std::abs(visibilityTarget - visibilityFrom) : 0;
        const double elapsed = std::chrono::duration<double, std::milli>(now - visibilityStart).count();
        const double t = duration > 0 ? std::clamp(elapsed / duration, 0.0, 1.0) : 1;
        applyVisibility(t == 1 ? visibilityTarget : visibilityFrom + (visibilityTarget - visibilityFrom) * (1 - std::pow(1 - t, 3)));
        again |= t < 1;
    }
    if (swipe) {
        const auto monitor = swipe->monitor.lock();
        auto* actual = screenFor(monitor,swipe->tile);
        const bool finishingStageSwipe = swipe->prepared && swipe->committed && swipe->released;
        if (!monitor || !actual || blocked() || (actual->covered && !finishingStageSwipe && !swipe->sourceCovered) || actual->suspended || (swipe->prepared && !sameBox(actual->base, swipe->visual.base)) ||
            (swipe->committed ? monitor->m_activeWorkspace != swipe->target : monitor->m_activeWorkspace != swipe->origin)) {
            clearSwipe();
        } else {
            if (swipe->released) {
                const double elapsed = std::chrono::duration<double, std::milli>(now - swipe->releaseStart).count();
                const double p = swipe->releaseDuration > 0 ? std::clamp(elapsed / swipe->releaseDuration, 0.0, 1.0) : 1;
                swipe->settleProgress = p;
                swipe->progress = swipe->releaseFrom + (swipe->releaseTo - swipe->releaseFrom) * p;
                if (swipe->committed && (swipe->targetCovered || swipe->sourceCovered))
                    actual->shown = swipe->targetCovered ? 1 - stage::transitionProgress(swipe->progress, 1) : stage::transitionProgress(swipe->progress, 1);
                if (p >= 1)
                    clearSwipe();
            }
            Monitor::Damage::monitor(monitor);
            again = swipe.has_value();
        }
    }
    auto* drag = Layout::mgr()->dragController().get();
    const bool dragging = thumbnailDrag || (drag && drag->mode() == MBIND_MOVE && drag->target()) || (reorderArmed && dragReorder());
    const auto point = Input::mgr()->getMouseCoordsInternal();
    for (auto& screen : screens) {
        if (screen.paneTransition) {
            const auto elapsed = std::chrono::duration<double, std::milli>(now - screen.paneStart).count();
            if (blocked() || screen.covered || screen.suspended || elapsed >= screen.paneDuration) {
                screen.paneTransition = false;
                screen.departingCards.clear();
                request();
            } else
                again = true;
            damage(screen);
        }
        for (auto& card : screen.cards) {
            if (card.previewFrom == card.previewTo)
                continue;
            if (std::chrono::duration<double, std::milli>(now - card.previewStart).count() >= previewDuration())
                card.previewFrom = card.previewTo;
            else
                again = true;
            damage(screen);
        }
        for (auto& card : screen.cards) {
            if (card.shift == 0)
                continue;
            const double elapsed = std::chrono::duration<double, std::milli>(now - card.shiftStart).count();
            if (elapsed >= std::clamp(setting("stage_transition_ms", 300), 0L, 2000L))
                card.shift = 0;
            else
                again = true;
            damage(screen);
        }
        if (!screen.flights.empty()) {
            if (blocked() || screen.covered || screen.suspended || flightProgress(screen) >= 1) {
                screen.flights.clear();
                request();
            } else
                again = true;
            damage(screen);
        }
        const double target = screen.covered ? 0 : 1;
        const bool swipeOwnsVisibility = swipe && swipe->prepared && swipe->committed && (swipe->targetCovered || swipe->sourceCovered) && swipe->monitor == screen.monitor;
        if (screen.shown != target && !swipeOwnsVisibility) {
            const double duration = std::clamp(setting("stage_transition_ms", 300), 0L, 2000L);
            const auto t = duration > 0 ? std::clamp(std::chrono::duration<double, std::milli>(now - screen.slideStart).count() / duration, 0.0, 1.0) : 1;
            const auto eased = 1 - std::pow(1 - t, 3);
            screen.shown = t == 1 ? target : screen.slideFrom + (target - screen.slideFrom) * eased;
            damage(screen);
            again |= t < 1;
        }
        const auto& geometry = screen.geometry;
        const auto band = sidebar(screen);
        if (!dragging || !interactive(screen) || screen.paneTransition || point.x < band.x || point.x >= band.x + band.w ||
            point.y < screen.base.y || point.y >= screen.base.y + screen.base.h)
            continue;
        const double y = point.y - screen.base.y;
        const double delta = y < 32 ? -8 : y > screen.base.h - 32 ? 8 : 0;
        const double scroll = geometry.clampScroll(screen.scroll + delta);
        if (scroll != screen.scroll) {
            screen.scroll = scroll;
            screen.hovered = cardHit(screen, point);
            damage(screen);
            request(false);
            again = true;
            if (reorderArmed)
                updateReorderPreview();
        }
    }
    updateDragHover();
    again |= dragHover.has_value();
    if (again)
        armMotion();
}

std::pair<StageController::Impl::Screen*, std::optional<std::size_t>> StageController::Impl::hit(const Vector2D& point, bool activation) {
    // Use native input regions/stacking, including transparent input holes.
    // Call the original directly to avoid re-entering our windowAt hook.
    if (hitHook) {
        const auto tester = Desktop::viewState()->hitTest();
        const auto top = reinterpret_cast<WindowAtFn>(hitHook->m_original)(&tester, point,
            Desktop::View::ALLOW_FLOATING | Desktop::View::RESERVED_EXTENTS | Desktop::View::INPUT_EXTENTS, nullptr);
        if (top && static_cast<bool>(top->m_state & Desktop::View::WINDOW_STATE_PINNED) && top->isFloating())
            return {nullptr, std::nullopt};
    }
    for (auto& screen : screens) {
        if (!interactive(screen))
            continue;
        const auto band = sidebar(screen);
        if (swipe && swipe->prepared && swipe->monitor == screen.monitor) {
            const auto destinationBand = sidebar(swipe->visual);
            if (point.y >= screen.base.y && point.y < screen.base.y + screen.base.h &&
                ((point.x >= band.x && point.x < band.x + band.w) ||
                 (point.x >= destinationBand.x && point.x < destinationBand.x + destinationBand.w)))
                return {&screen, std::nullopt};
            continue;
        }
        if (screen.paneTransition) {
            // Do not click through either moving copy into the live desktop.
            if (point.y >= screen.base.y && point.y < screen.base.y + screen.base.h &&
                ((point.x >= screen.base.x && point.x < screen.base.x + std::max(screen.departingGeometry.bandWidth, screen.geometry.bandWidth)) ||
                 (point.x >= screen.base.x + screen.base.w - std::max(screen.departingGeometry.bandWidth, screen.geometry.bandWidth) && point.x < screen.base.x + screen.base.w) ||
                 (point.x >= band.x && point.x < band.x + band.w)))
                return {&screen, std::nullopt};
            continue;
        }
        const auto monitor = screen.monitor.lock();
        const double left = !screen.right && monitor ? (screen.tile?band.x:monitor->m_position.x) : band.x;
        const double right = screen.right && monitor ? (screen.tile?band.x+band.w:monitor->m_position.x+monitor->m_size.x) : band.x + band.w;
        if (point.x >= left && point.x < right && point.y >= band.y && point.y < band.y + band.h)
            return {&screen, cardHit(screen, point, activation)};
    }
    return {nullptr, std::nullopt};
}

void StageController::Impl::pointer() {
    if (sessionLocked())
        return;

    if (!enabled || rendering || (inputSuppressed && inputSuppressed()))
        return;
    const auto point = Input::mgr()->getMouseCoordsInternal();
    auto [hoveredScreen, index] = hit(point);
    if (auto* column=tileColumn(point); column && (tileDragCandidate || tileDragPending)) {
        hoveredScreen=column; index=cardHit(*column,point);
    }
    if (tileDragCandidate && !tileDragPending && !thumbnailDrag &&
        !(Input::mgr()->getModsFromAllKBs() & Input::HL_MODIFIER_META) && point.distanceSq(tileDragPress)>64) {
        auto* tiles=TilesController::get();
        const auto columnMonitor=hoveredScreen?hoveredScreen->monitor.lock():nullptr;
        const auto column=hoveredScreen?hoveredScreen->tile:0;
        if (!hoveredScreen && tiles && tiles->transferDestination(tileDragMonitor.lock(),tileDragSource,point,columnMonitor,column)) {
            if (legacyTileOwner) { tiles->release(TilesController::Owner::StageDrag); legacyTileOwner=false; }
            std::vector<PHLWINDOW> members;
            for (const auto& ref:tileDragMembers) if (auto w=ref.lock();w && w->m_workspace==tileDragWorkspace) members.push_back(w);
            if (members.size()==tileDragMembers.size() && tiles->beginTransfer(members,tileDragMonitor.lock(),tileDragSource,tileDragOrigin,tileDragPress)) {
                tileDragPending=true;
                pressed.reset(); pressedSyntheticId=0; reorderArmed=false; cancelDrop=false; clearReorderPreview();
                thumbnailDrag.reset(); clearDragHover();
                Seat::mgr()->setPointerFocus(nullptr,{});
            }
        }
    }
    if (tileDragPending) {
        auto* tiles=TilesController::get();
        if (!tiles || !tiles->updateTransfer(hoveredScreen?tileDragOrigin.middle():point)) {
            tileDragPending=false; tileDragWorkspace.reset(); tileDragClicked.reset();
        } else {
            if (auto mon=tileDragMonitor.lock()) Monitor::Damage::monitor(mon);
            armMotion();
        }
        return;
    }
    // Plain sidebar drag: workspace identity and numeric slot stay intact.
    if ((pressed.lock() || pressedSyntheticId > 0) && pressMonitor.lock() && (point.distanceSq(pressPoint) > 100.0 || reorderArmed)) {
        if (tileDragCandidate && !legacyTileOwner) {
            auto* tiles=TilesController::get();
            if (!tiles || !tiles->acquire(TilesController::Owner::StageDrag)) return;
            legacyTileOwner=true;
        }
        reorderArmed = true;
        // Pointer movement can be hardware-cursor-only; invalidate the ghost
        // explicitly even while it remains over the same numbered card.
        for (const auto& screen:screens) damage(screen);
    }
    for (auto& screen : screens) {
        const auto hovered = &screen == hoveredScreen ? index : std::nullopt;
        if (screen.hovered != hovered) {
            screen.hovered = hovered;
            damage(screen);
        }
        std::optional<std::size_t> reorderTarget;
        if (reorderArmed && screen.monitor.lock() == pressMonitor.lock() && !screen.cards.empty()) {
            const auto source=std::ranges::find_if(screen.cards,[&](const Card& c) { return c.workspace==pressed; });
            if (source!=screen.cards.end()) reorderTarget=std::distance(screen.cards.begin(),source);
        }
        if (screen.reorderHover != reorderTarget) {
            screen.reorderHover = reorderTarget;
            damage(screen);
        }
    }
    if (reorderArmed) {
        updateReorderPreview();
        armMotion();
    }
    auto* drag = Layout::mgr()->dragController().get();
    if (drag && drag->mode() == MBIND_MOVE && drag->target()) {
        const auto window = drag->target()->window();
        if (lastDragged != window)
            request(false);
        if (hoveredScreen)
            armMotion();
    }
    updateDragHover();
}

stage::ScrollingFlightFrame StageController::Impl::dragHoverFrame() const {
    if (!dragHover)
        return {};
    const auto monitor = dragHover->monitor.lock();
    if (!monitor)
        return {};
    const double duration = numberSetting("animations:enabled", 1) ? std::clamp(setting("stage_transition_ms", 300), 0L, 2000L) : 0;
    const double elapsed = std::chrono::duration<double, std::milli>(Clock::now() - dragHover->start).count();
    if (!dragHover->edgeTransfer && dragHover->onDesktop)
        return {stage::transitionBox(rect(dragHover->from), rect(dragHover->to), duration > 0 ? elapsed / duration : 1),
            stage::edgeViewport(rect(CBox{monitor->m_position, monitor->m_size}), 0, 0)};
    if (!dragHover->edgeTransfer)
        return {stage::transitionBoxWithin(rect(dragHover->from), rect(dragHover->to), duration > 0 ? elapsed / duration : 1,
            flightBounds(monitor)), stage::edgeViewport(flightBounds(monitor), 0, 0)};
    return stage::edgeTransferFrame(rect(dragHover->from), rect(dragHover->to), dragHover->fromViewport, dragHover->toViewport,
        duration > 0 ? elapsed / duration : 1);
}

void StageController::Impl::clearDragHover() {
    if (!dragHover)
        return;
    if (const auto monitor = dragHover->monitor.lock())
        Monitor::Damage::monitor(monitor);
    if (const auto window = dragHover->window.lock(); window && window->m_monitor)
        Monitor::Damage::monitor(window->m_monitor.lock());
    dragHover.reset();
}

void StageController::Impl::traceDrop(const char* phase, const PHLWINDOW& window, const PHLWORKSPACE& destination, bool begin) {
    if (!window || !destination)
        return;
    if (begin) {
        dropTrace = nlohmann::json::array();
        dropTraceStart = Clock::now();
    }
    dropPhase = phase;
    const auto monitor = destination->m_monitor.lock();
    dropTrace.push_back({{"event", phase}, {"window_workspace", window->m_workspace ? workspaceKey(window->m_workspace) : -1},
        {"destination", workspaceKey(destination)}, {"active", monitor && monitor->m_activeWorkspace ? workspaceKey(monitor->m_activeWorkspace) : -1},
        {"follow", setting("stage_drop_follow", 0)}, {"floating", window->isFloating()}});
}

void StageController::Impl::updateDragHover() {
    const auto* drag = Layout::mgr()->dragController().get();
    const auto dragged = drag && drag->mode() == MBIND_MOVE && drag->target() ? drag->target()->window() : nullptr;
    const auto window = thumbnailDrag ? thumbnailDrag.lock() : dragged ? dragged :
        dragHover && dragHover->returningToNative ? dragHover->window.lock() : nullptr;
    // Native move drags temporarily float tiled windows; retain their original policy.
    const bool tiled = window && ((dragHover && dragHover->window == window && dragHover->tiled) ||
        (dragged == window && drag->draggingTiled()) || !window->isFloating());
    const auto pointer = Input::mgr()->getMouseCoordsInternal();
    auto [screen, index] = hit(pointer);
    bool onDesktop = false;
    if (thumbnailDrag && !screen) {
        for (auto& candidate : screens) {
            const auto area = desktop(candidate);
            if (interactive(candidate) && area.containsPoint(pointer)) {
                screen = &candidate;
                onDesktop = true;
                break;
            }
        }
    }
    // Inter-card gaps remain inside Stage, including for native desktop drags.
    // Otherwise card -> gap -> card becomes two desktop edge transfers.
    const bool inGap = screen && !index && !onDesktop;
    if (!enabled || blocked() || cancelDrop || !window || !window->mapped() || static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED)) {
        clearDragHover();
        if (!enabled || blocked() || !window || !window->mapped())
            thumbnailDrag.reset();
        return;
    }
    if (!screen || (!index && !onDesktop && !inGap) ||
        (!thumbnailDrag && (!dragged || (index && screen->cards[*index].workspace == window->m_workspace)))) {
        // Keep ownership of the visual until it has returned to the moving
        // native window. Sampling first also preserves a mid-entry reversal.
        auto* nativeScreen = screenFor(window->m_monitor.lock());
        if (!thumbnailDrag && dragHover && dragHover->window == window && nativeScreen && interactive(*nativeScreen)) {
            const auto from = dragHoverFrame();
            if (!dragHover->returningToNative) {
                dragHover->from = box(from.window);
                dragHover->fromViewport = dragHover->edgeTransfer ? from.viewport : dragHover->toViewport;
                dragHover->start = Clock::now();
                dragHover->returningToNative = true;
                dragHover->onDesktop = true;
                dragHover->edgeTransfer = !tiled;
            }
            if (const auto oldMonitor = dragHover->monitor.lock())
                Monitor::Damage::monitor(oldMonitor);
            dragHover->monitor = window->m_monitor;
            dragHover->toViewport = desktopViewport(*nativeScreen);
            dragHover->to = setting("stage_window_decorations", 0) ? window->getFullWindowBoundingBox() :
                CBox{window->positionAnimation()->value(), window->sizeAnimation()->value()};
            const double duration = numberSetting("animations:enabled", 1) ? std::clamp(setting("stage_transition_ms", 300), 0L, 2000L) : 0;
            if (std::chrono::duration<double, std::milli>(Clock::now() - dragHover->start).count() >= duration)
                clearDragHover();
            else {
                damage(*nativeScreen);
                armMotion();
            }
        } else
            clearDragHover();
        return;
    }
    const auto monitor = screen->monitor.lock();
    if (!monitor) {
        clearDragHover();
        return;
    }
    const PHLWORKSPACEREF workspace = onDesktop ? screenWorkspace(*screen) : inGap ? PHLWORKSPACEREF{} : screen->cards[*index].workspace;
    const WorkspaceKey syntheticId = !onDesktop && !inGap ? screen->cards[*index].syntheticId : 0;
    const CBox native = setting("stage_window_decorations", 0) ? window->getFullWindowBoundingBox() :
        CBox{window->positionAnimation()->value(), window->sizeAnimation()->value()};
    // Preview placement follows the pointer inside the card, without moving the
    // real window or changing its workspace while the native drag is held.
    const auto previewDesktop = desktop(*screen);
    const double scale = onDesktop ? 1 : clustered(*screen) ? std::min(screen->geometry.cardWidth / previewDesktop.w,
        screen->geometry.cardHeight / previewDesktop.h) : screen->geometry.cardWidth / previewDesktop.w;
    const CBox card = onDesktop ? desktop(*screen) : inGap ? sidebar(*screen) : CBox{sidebar(*screen).x + screen->geometry.padding, screen->base.y + cardTop(*screen, *index),
        screen->geometry.cardWidth, screen->geometry.cardHeight};
    const CBox target = box(stage::dragTargetBox(rect(native), rect(card), pointer.x, pointer.y, scale, onDesktop));
    if (!dragHover || dragHover->returningToNative || dragHover->onDesktop != onDesktop || dragHover->window != window || dragHover->workspace != workspace || dragHover->syntheticId != syntheticId || dragHover->monitor != monitor) {
        const bool fromDesktop = !dragHover || dragHover->window != window || dragHover->onDesktop;
        const auto* nativeScreen = screenFor(window->m_monitor.lock());
        auto from = dragHover && dragHover->window == window ? dragHoverFrame() :
            stage::ScrollingFlightFrame{rect(native), nativeScreen ? desktopViewport(*nativeScreen) : stage::edgeViewport(flightBounds(monitor), 0, 0)};
        if (dragHover && dragHover->window == window && !dragHover->edgeTransfer && fromDesktop != onDesktop)
            from.viewport = dragHover->toViewport;
        clearDragHover();
        dragHover = DragHover{window, monitor, workspace, syntheticId, box(from.window), target, Clock::now()};
        dragHover->fromViewport = from.viewport;
        dragHover->onDesktop = onDesktop;
        dragHover->edgeTransfer = !thumbnailDrag && !tiled && fromDesktop != onDesktop;
        dragHover->tiled = tiled;
    } else
        dragHover->to = target;
    dragHover->toViewport = onDesktop ? desktopViewport(*screen) : cardViewport(*screen,card);
    Monitor::Damage::monitor(monitor);
    if (window->m_monitor != monitor)
        Monitor::Damage::monitor(window->m_monitor.lock());
    armMotion();
}

void StageController::Impl::button(const IPointer::SButtonEvent& event, Event::SCallbackInfo& info) {
    const auto* tiles=TilesController::get();
    const bool tileMode=tiles && tiles->available();
    const bool locked=sessionLocked();
    if (!tileMode && locked) return;
    if (event.state==WL_POINTER_BUTTON_STATE_PRESSED) silentDropWindow.reset();
    const bool suppressed=locked || rendering || (inputSuppressed && inputSuppressed());
    // Preserve native Stage's suppressed-event passthrough, including its
    // retained swallowed release, when the tiles capability is disabled.
    if (!tileMode && suppressed) return;
    if (tileMode && !suppressed && event.button==BTN_LEFT && event.state==WL_POINTER_BUTTON_STATE_RELEASED &&
        (tileDragCandidate || tileDragPending) && Input::mgr()->getMouseCoordsInternal().distanceSq(tileDragPress)>64) {
        const auto point=Input::mgr()->getMouseCoordsInternal();
        if (auto* column=tileColumn(point)) {
            auto* controller=TilesController::get();
            const auto targetMonitor=column->monitor.lock();
            const auto targetTile=column->tile;
            if (tileDragPending) controller->finishTransfer(false);
            if (legacyTileOwner) controller->release(TilesController::Owner::StageDrag);
            auto workspace=tileDragWorkspace.lock();
            bool success=false;
            if (workspace && !cancelDrop) {
                const bool crossing=column->tile!=tileDragSource || column->monitor!=tileDragMonitor;
                // An unmodified press owns the workspace card even when it
                // starts over a window preview. Meta is the individual-window
                // gesture. A card hit selects its column, never an insertion slot.
                const auto members=sidebarDragWindows();
                const auto ghosts=sidebarGhostSlots(members,point);
                // The point selects ownership only. Every scene derives the
                // destination slot from the workspace number after publication.
                success=!crossing || controller->moveWorkspace(workspace,targetMonitor,targetTile);
                // Same column: dropping on another slot renumbers the workspaces.
                if (success && !crossing && commitReorder(*column,workspace)) sync();
                if (success) returnSidebarCard(workspace,targetMonitor,targetTile,ghosts,members);
            }
            dropTrace={{{"event","tile_sidebar_drop"},{"success",success},{"tile",targetTile},{"workspace",workspace?workspaceKey(workspace):0}}};
            tileDragPending=tileDragCandidate=legacyTileOwner=false; tileDragMembers.clear();
            tileDragWorkspace.reset(); tileDragClicked.reset(); pressed.reset(); pressedSyntheticId=0; reorderArmed=false;
            for (auto& screen:screens) if (screen.reorderHover) { screen.reorderHover.reset(); damage(screen); }
            clearReorderPreview();
            swallowedButtons.erase(event.button); info.cancelled=true; forceRefresh=true; request(); return;
        }
    }
    if (event.button==BTN_LEFT && event.state==WL_POINTER_BUTTON_STATE_RELEASED) {
        if (legacyTileOwner) {
            if (auto* tiles=TilesController::get()) tiles->release(TilesController::Owner::StageDrag);
            legacyTileOwner=false;
        }
        tileDragCandidate=false;
        tileDragMembers.clear();
    }
    if (tileDragPending && event.button==BTN_LEFT && event.state==WL_POINTER_BUTTON_STATE_RELEASED) {
        auto* tiles=TilesController::get();
        const bool owned=tiles && tiles->owner()==TilesController::Owner::StageDrag;
        const bool dragged=tiles && tiles->transferDragging();
        auto workspace=tileDragWorkspace.lock(); auto clicked=tileDragClicked.lock(); auto mon=tileDragMonitor.lock();
        const auto id=tileDragSource;
        tileDragPending=false; tileDragWorkspace.reset(); tileDragClicked.reset();
        swallowedButtons.erase(event.button); pressed.reset(); pressedSyntheticId=0; reorderArmed=false; clearReorderPreview();
        info.cancelled=true;
        if (tiles) {
            tiles->finishTransfer(dragged && !cancelDrop && !suppressed);
            if (owned && !dragged && !suppressed && workspace && mon) {
                tiles->activate(mon,id,workspace);
                if (clicked && clicked->mapped()) Desktop::focusState()->fullWindowFocus(clicked,Desktop::FOCUS_REASON_SWITCH_TO_WINDOW_HARD);
            }
        }
        request();
        return;
    }
    if (suppressed) {
        StageController::cancelTileTransfer();
        if (event.state==WL_POINTER_BUTTON_STATE_RELEASED && swallowedButtons.erase(event.button)) info.cancelled=true;
        return;
    }
    if (auto* tiles=TilesController::get();tiles && tiles->handleDivider(event,info)) return;
    if (thumbnailDrag && event.button == BTN_LEFT && event.state == WL_POINTER_BUTTON_STATE_RELEASED) {
        swallowedButtons.erase(event.button);
        pressed.reset();
        pressedSyntheticId = 0;
        reorderArmed = false;
        info.cancelled = true;
        finishThumbnailDrag();
        return;
    }
    // A consumed press owns its release even if a reload/overview/fullscreen
    // transition happened in between. Never send an unmatched release to a client.
    if (event.state == WL_POINTER_BUTTON_STATE_RELEASED && swallowedButtons.erase(event.button)) {
        const auto workspace = pressed.lock();
        const auto dragMembers = sidebarDragWindows();
        if (event.button == BTN_LEFT) pressed.reset();
        const auto pressedSynthetic = std::exchange(pressedSyntheticId, 0);

        const auto [screen, indexRaw] = hit(Input::mgr()->getMouseCoordsInternal(), !reorderArmed);
        info.cancelled = true;
        std::optional<std::size_t> index = indexRaw;
        if (event.button == BTN_LEFT && screen && reorderArmed && screen->monitor.lock() == pressMonitor.lock()) {
            const auto source=std::ranges::find_if(screen->cards,[&](const Card& c) {
                return workspace ? c.workspace==workspace : pressedSynthetic && c.syntheticId==pressedSynthetic;
            });
            index=source==screen->cards.end()?std::nullopt:std::optional<size_t>{std::distance(screen->cards.begin(),source)};
        }
        if (event.button == BTN_LEFT && screen && index) {
            const auto& card = screen->cards[*index];
            if (reorderArmed) {
                // Sidebar drags never exchange workspace contents. With
                // stage_drag_reorder, a drop on another slot renumbers the
                // workspaces; the card then returns to its (new) numbered slot.
                const auto tile = screen->tile;
                const auto ghosts = sidebarGhostSlots(dragMembers,Input::mgr()->getMouseCoordsInternal());
                if (screen->monitor.lock() == pressMonitor.lock() && commitReorder(*screen, workspace))
                    sync();
                returnSidebarCard(workspace,pressMonitor.lock(),tile,ghosts,dragMembers);
            } else if (workspace && card.workspace == workspace) {
                // Resolve the topmost visible preview before activating: switching
                // workspaces rebuilds cards and can invalidate this reference.
                PHLWINDOW clicked;
                if (!reorderArmed && card.previewsReady && cardHit(*screen, Input::mgr()->getMouseCoordsInternal()) == index) {
                    const Vector2D origin{sidebar(*screen).x + screen->geometry.padding, screen->base.y + cardTop(*screen, *index)};
                    const auto point = Input::mgr()->getMouseCoordsInternal();
                    for (auto it = card.previews.rbegin(); it != card.previews.rend(); ++it) {
                        const auto window = it->window.lock();
                        if (!window || !window->mapped() || window->isHidden() || static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED) || window->m_workspace != workspace ||
                            previewLayer(window) == stage::PreviewLayer::Hidden || flying(*screen, window) || thumbnailDrag == window || (TilesController::get() && TilesController::get()->transferDragging() && TilesController::get()->transferMember(window)) ||
                            !it->target.copy().translate(origin).containsPoint(point))
                            continue;
                        clicked = window;
                        break;
                    }
                }
                // Selecting a window overrides a saved canvas position, including
                // the activation guard's deferred restore. Blank-card activation
                // still preserves the camera exactly as scrolled.
                if (clicked)
                    std::erase_if(canvasScrolls, [&](const auto& saved) { return saved.workspace == workspace; });
                activate(workspace, true);
                if (clicked && clicked->mapped() && !clicked->isHidden() && clicked->m_workspace == workspace) {
                    const bool alreadyFocused = Desktop::focusState()->window() == clicked;
                    Desktop::focusState()->fullWindowFocus(clicked, Desktop::FOCUS_REASON_SWITCH_TO_WINDOW_HARD);
                    // Native focus is a no-op for an already focused window, but
                    // its column can still be outside the newly scrolled view.
                    if (alreadyFocused && Desktop::focusState()->window() == clicked && scrollingTiled(clicked)) {
                        auto* scrolling = dynamic_cast<Layout::Tiled::CScrollingAlgorithm*>(workspace->space()->algorithm()->tiledAlgo().get());
                        if (scrolling)
                            scrolling->focusOnInput(clicked->layoutTarget(), Layout::Tiled::CScrollingAlgorithm::INPUT_MODE_HARD);
                    }
                }
            } else if (pressedSynthetic && card.syntheticId == pressedSynthetic && !card.workspace.lock()) {
                if (const auto monitor = screen->monitor.lock())
                    activate(ensureWorkspace(monitor, pressedSynthetic), true);
            }
        }
        for (auto& s : screens) {
            if (s.reorderHover) {
                s.reorderHover.reset();
                damage(s);
            }
        }
        reorderArmed = false;
        clearReorderPreview();
        return;
    }
    // Releases belonging to a press outside the strip (including application
    // file/text drag-and-drop) must reach the existing grab unchanged.
    if (event.state == WL_POINTER_BUTTON_STATE_RELEASED || info.cancelled || Input::mgr()->hasHeldButtons())
        return;
    auto* drag = Layout::mgr()->dragController().get();
    if (drag && drag->target())
        return; // native grab must receive its release exactly once
    const auto [screen, index] = hit(Input::mgr()->getMouseCoordsInternal(),
        !reorderArmed && !(Input::mgr()->getModsFromAllKBs() & Input::HL_MODIFIER_META));
    if (!screen)
        return;
    info.cancelled = true;
    swallowedButtons.insert(event.button);
    if (event.button == BTN_LEFT && event.state == WL_POINTER_BUTTON_STATE_PRESSED) {
        if (auto* tiles=TilesController::get(); tiles && tiles->available() && index && screen->tile && !thumbnailDrag &&
            !(Input::mgr()->getModsFromAllKBs() & Input::HL_MODIFIER_META)) {
            const auto& card=screen->cards[*index];
            auto workspace=card.workspace.lock();
            const Vector2D origin{sidebar(*screen).x+screen->geometry.padding,screen->base.y+cardTop(*screen,*index)};
            const CBox cardBox{origin,{screen->geometry.cardWidth,screen->geometry.cardHeight}};
            PHLWINDOW clicked;
            for (auto it=card.previews.rbegin();it!=card.previews.rend();++it) if (auto w=it->window.lock();w && it->target.copy().translate(origin).containsPoint(Input::mgr()->getMouseCoordsInternal())) { clicked=w; break; }
            std::vector<PHLWINDOW> members;
            if (clicked) {
                if (const auto group=clicked->grouping().group()) { for (const auto& ref:group->windows()) if (auto w=ref.lock()) members.push_back(w); }
                else members.push_back(clicked);
            } else if (workspace) {
                for (const auto& w:Desktop::windowState()->windows()) if (w->mapped() && w->m_workspace==workspace && !static_cast<bool>(w->m_state & Desktop::View::WINDOW_STATE_PINNED)) members.push_back(w);
            }
            tileDragCandidate=workspace!=nullptr;
            tileDragMembers.clear();
            for (const auto& w:members) tileDragMembers.push_back(w);
            tileDragOrigin=cardBox; tileDragPress=Input::mgr()->getMouseCoordsInternal();
            tileDragWorkspace=workspace; tileDragClicked=clicked; tileDragMonitor=screen->monitor; tileDragSource=screen->tile;
        }
        if (index && cardHit(*screen, Input::mgr()->getMouseCoordsInternal()) == index && (Input::mgr()->getModsFromAllKBs() & Input::HL_MODIFIER_META)) {
            const auto& card = screen->cards[*index];
            const Vector2D origin{sidebar(*screen).x + screen->geometry.padding, screen->base.y + cardTop(*screen, *index)};
            for (auto it = card.previews.rbegin(); it != card.previews.rend(); ++it) {
                const auto window = it->window.lock();
                const auto box = it->target.copy().translate(origin);
                if (!window || !window->mapped() || window->isHidden() || static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED) || !box.containsPoint(Input::mgr()->getMouseCoordsInternal()))
                    continue;
                thumbnailDrag = window;
                if (auto* tiles=TilesController::get();tiles && tiles->available()) {
                    if (!tiles->acquire(TilesController::Owner::StageDrag)) { thumbnailDrag.reset(); return; }
                    legacyTileOwner=true;
                }
                pressed.reset();
                pressedSyntheticId = 0;
                cancelDrop = false;
                clearDragHover();
                dragHover = DragHover{window, screen->monitor, card.workspace, card.syntheticId, box, box, Clock::now()};
                dragHover->tiled = !window->isFloating();
                dragHover->fromViewport = dragHover->toViewport = cardViewport(*screen,CBox{origin, {screen->geometry.cardWidth, screen->geometry.cardHeight}});
                Seat::mgr()->setPointerFocus(nullptr, {});
                armMotion();
                damage(*screen);
                return;
            }
            return; // Win+click on empty card space does not switch workspace.
        }
        pressed = index ? screen->cards[*index].workspace : PHLWORKSPACEREF{};
        pressedSyntheticId = index ? screen->cards[*index].syntheticId : 0;
        pressPoint = Input::mgr()->getMouseCoordsInternal();
        pressMonitor = screen->monitor;
        reorderArmed = false;
    }
}

void StageController::Impl::axis(const IPointer::SAxisEvent& event, Event::SCallbackInfo& info) {
    if (sessionLocked())
        return;

    silentDropWindow.reset();
    if (info.cancelled)
        return;
    const auto [screen, index] = hit(Input::mgr()->getMouseCoordsInternal());
    if (!screen)
        return;
    info.cancelled = true;
    if (swipe && swipe->monitor == screen->monitor)
        return;
    if (event.axis != WL_POINTER_AXIS_VERTICAL_SCROLL)
        return;
    if (!screen->flights.empty()) {
        screen->flights.clear();
    }
    const double delta = event.delta != 0 ? event.delta * 3 : (event.deltaDiscrete / 120.0) * 32;
    screen->scroll = screen->geometry.clampScroll(screen->scroll + delta);
    pointer();
    damage(*screen);
    request(false);
}

void StageController::Impl::finishThumbnailDrag() {
    if (sessionLocked())
        return;

    updateDragHover();
    const auto window = thumbnailDrag.lock();
    auto destination = dragHover ? dragHover->workspace.lock() : nullptr;
    const auto syntheticId = dragHover ? dragHover->syntheticId : 0;
    const auto monitor = dragHover ? dragHover->monitor.lock() : nullptr;
    if (!destination && syntheticId > 0)
        destination = ensureWorkspace(monitor, syntheticId);
    const auto frame = dragHoverFrame();
    const bool edgeTransfer = dragHover && dragHover->edgeTransfer;
    const CBox from = box(frame.window);
    Vector2D center = dragHover && (edgeTransfer || dragHover->onDesktop) ? dragHover->to.middle() : from.middle();
    if (const auto [screen, index] = hit(Input::mgr()->getMouseCoordsInternal()); screen && index) {
        const auto area = desktop(*screen);
        const auto mapped = stage::mapPreviewCenter(
            {sidebar(*screen).x + screen->geometry.padding, screen->base.y + cardTop(*screen, *index),
                screen->geometry.cardWidth, screen->geometry.cardHeight},
            {area.x, area.y, area.w, area.h}, center.x, center.y);
        center = {mapped.first, mapped.second};
    }
    thumbnailDrag.reset();
    clearDragHover();
    if (!window || !destination || !monitor || blocked() || cancelDrop)
        return;
    const bool toDesktop = destination->visible();
    traceDrop("thumbnail_release", window, destination, true);
    finishDrop(destination, window, from, previewRadii(from), center, {}, center, frame.viewport, edgeTransfer);
    if (!toDesktop || window->m_workspace != destination)
        return;
    forceRefresh = true;
    sync();
    Desktop::focusState()->fullWindowFocus(window, Desktop::FOCUS_REASON_WORKSPACE_CHANGE);
    if (auto* screen = screenFor(monitor); screen && interactive(*screen) && numberSetting("animations:enabled", 1) && setting("stage_transition_ms", 300) > 0) {
        window->positionAnimation()->warp();
        window->sizeAnimation()->warp();
        const CBox target = setting("stage_window_decorations", 0) ? window->getFullWindowBoundingBox() :
            CBox{window->positionAnimation()->value(), window->sizeAnimation()->value()};
        screen->flights.push_back({Preview{window, target, target}, from, target,
            window->presentation().rounding(), window->presentation().rounding()});
        screen->flights.back().desktopDecorations = true;
        screen->flightStart = Clock::now();
        screen->flightDuration = std::clamp(setting("stage_transition_ms", 300), 0L, 2000L);
        updatePreviewLiveness();
        damage(*screen);
        armMotion();
    }
}

void StageController::Impl::activate(const PHLWORKSPACE& workspace, bool cardClick) {
    if (sessionLocked())
        return;

    silentDropWindow.reset();
    if (!workspace || (workspace->type() == Workspace::eWorkspaceType::SPECIAL))
        return;
    const auto monitor = workspace->m_monitor.lock();
    if (!monitor)
        return;
    hoverCenterGuardWorkspace.reset();
    if (auto* tiles=TilesController::get(); tiles && tiles->enabled(monitor)) {
        const auto [column,index]=hit(Input::mgr()->getMouseCoordsInternal(),true);
        const auto id=column && column->monitor==monitor?column->tile:tiles->preferredTile(workspace,monitor);
        if (id && tiles->activate(monitor,id,workspace)) { request(); return; }
    }
    const bool switched = monitor->m_activeWorkspace != workspace;
    Desktop::focusState()->rawMonitorFocus(monitor);
    monitor->changeWorkspace(workspace, Monitor::WORKSPACE_CHANGE_NO_MOUSE_MOVE);
    if (cardClick && switched && scrollingWorkspace(workspace) && setting("stage_click_hover_recenter_guard", 1)) {
        hoverCenterGuardWorkspace = workspace;
        hoverCenterGuardX = Input::mgr()->getMouseCoordsInternal().x;
    }
    request();
}

bool StageController::Impl::endDrag(Layout::Supplementary::CDragStateController* drag) {
    if (sessionLocked()) {
        return reinterpret_cast<DragEndFn>(dragHook->m_original)(drag);
    }
    PHLWORKSPACE destination;
    PHLWINDOW window;
    Vector2D dropPoint;
    Vector2D grabOffset;
    std::optional<Vector2D> floatingCenter;
    CBox dropOrigin;
    std::optional<stage::EdgeViewport> originViewport;
    bool edgeTransfer = false;
    Math::SCornerRadii dropRadius;
    // Keybind handling clears the native threshold flag after starting a drag.
    // With a zero threshold, motion never sets it again: dragging is immediate.
    const bool thresholdReached = numberSetting("binds:drag_threshold", 0) <= 0 || drag->dragThresholdReached();
    if (enabled && !cancelDrop && drag->mode() == MBIND_MOVE && thresholdReached && drag->target()) {
        const auto point=Input::mgr()->getMouseCoordsInternal();
        auto [screen, index] = hit(point);
        if (auto* column=tileColumn(point)) { screen=column; index=cardHit(*column,point); }
        if (screen && index) {
            destination = screen->cards[*index].workspace.lock();
            if (!destination && screen->cards[*index].syntheticId > 0) {
                if (const auto cardMonitor = screen->monitor.lock())
                    destination = ensureWorkspace(cardMonitor, screen->cards[*index].syntheticId);
            }
            window = drag->target()->window();
            const auto pointer = Input::mgr()->getMouseCoordsInternal();
            const auto& geometry = screen->geometry;
            const auto band = sidebar(*screen);
            const auto area = desktop(*screen);
            const auto mapped = stage::mapDropPoint(
                {band.x + geometry.padding, screen->base.y + cardTop(*screen, *index), geometry.cardWidth, geometry.cardHeight},
                {area.x, area.y, area.w, area.h}, pointer.x, pointer.y);
            dropPoint = {mapped.first, mapped.second};
            if (window) {
                grabOffset = pointer - window->positionAnimation()->value();
                dropOrigin = setting("stage_window_decorations", 0) ? window->getFullWindowBoundingBox() :
                    CBox{window->positionAnimation()->value(), window->sizeAnimation()->value()};
                dropRadius = window->presentation().rounding();
                if (dragHover && dragHover->window == window) {
                    const auto frame = dragHoverFrame();
                    dropOrigin = box(frame.window);
                    originViewport = frame.viewport;
                    edgeTransfer = dragHover->edgeTransfer;
                    dropRadius = previewRadii(dropOrigin);
                }
                const auto placement = edgeTransfer ? dragHover->to.middle() : dropOrigin.middle();
                const auto center = stage::mapPreviewCenter(
                    {band.x + geometry.padding, screen->base.y + cardTop(*screen, *index), geometry.cardWidth, geometry.cardHeight},
                    {area.x, area.y, area.w, area.h}, placement.x, placement.y);
                floatingCenter = Vector2D{center.first, center.second};
            }
        } else if (screen && screen->tile) {
            // The entire column, including its unused lower half, accepts a
            // native Super+move drop. Allocate only on successful release.
            window=drag->target()->window();
            destination=ensureWorkspace(screen->monitor.lock(),blankWorkspaceKey());
            const auto area=desktop(*screen);
            dropPoint=area.middle();
            if (window) {
                dropOrigin=CBox{window->positionAnimation()->value(),window->sizeAnimation()->value()};
                dropRadius=window->presentation().rounding();
                floatingCenter=area.middle();
            }
        }
    }
    updateDragHover();
    if (destination || cancelDrop || !dragHover || !dragHover->returningToNative)
        clearDragHover();
    traceDrop("native_drag_end", window, destination, true);
    const bool ended = reinterpret_cast<DragEndFn>(dragHook->m_original)(drag);
    traceDrop("native_drag_ended", window, destination);
    finishDrop(destination, window, dropOrigin, dropRadius, dropPoint, grabOffset, floatingCenter, originViewport, edgeTransfer);
    return ended;
}

void StageController::Impl::finishDrop(const PHLWORKSPACE& destination, const PHLWINDOW& window, const CBox& dropOrigin,
                                     Math::SCornerRadii dropRadius, const Vector2D& dropPoint, const Vector2D& grabOffset,
                                     std::optional<Vector2D> floatingCenter, std::optional<stage::EdgeViewport> originViewport, bool edgeTransfer) {
    if (sessionLocked())
        return;

    // Use the compositor's normal move path after its drag controller has
    // restored tiling/floating and completed the pointer grab.
    const bool sameWorkspace = destination && window && window->m_workspace == destination;
    const auto layoutTarget = window ? window->layoutTarget() : nullptr;
    // A thumbnail drag can reposition a floating window within its own card.
    // Tiled windows still require a different workspace for a Stage drop.
    if (destination && window && window->mapped() && (!sameWorkspace || (layoutTarget && layoutTarget->floating())) &&
        workspaceForKey(workspaceKey(destination)) == destination && destination->m_monitor) {
        const auto monitor = destination->m_monitor.lock();
        // A later client/FFM focus callback must not undo a silent Stage drop.
        silentDropWindow.reset();
        if (!setting("stage_drop_follow", 0) && !destination->visible()) {
            silentDropWindow = window;
            silentDropSource = monitor->m_activeWorkspace;
            silentDropStart = Clock::now();
        }
        traceDrop("move_window", window, destination);
        if (!sameWorkspace) {
            auto* tiles=TilesController::get();
            auto* column=tileColumn(Input::mgr()->getMouseCoordsInternal());
            if (tiles && tiles->available() && column && column->monitor==monitor) {
                if (!tiles->moveWindows({window},monitor,column->tile,destination)) return;
            } else
                Desktop::globalWindowController()->moveWindowToWorkspace(window, destination);
        }
        traceDrop("place_window", window, destination);
        if (const auto target = window->layoutTarget(); target && target->space() == destination->space()) {
            if (target->floating()) {
                const auto size = target->position().size();
                target->setPositionGlobal(CBox{floatingCenter ? *floatingCenter - size / 2 : dropPoint - grabOffset, size});
            } else {
                // Reinsert through the destination algorithm with a global
                // focal point; never warp the real cursor into a hidden desktop.
                destination->space()->remove(target);
                destination->space()->move(target, dropPoint);
            }
        }
        if (auto* screen = screenFor(monitor))
            correctFloating(monitor, desktop(*screen));
        const bool followDrop = !sameWorkspace && setting("stage_drop_follow", 0);
        traceDrop("restore_focus", window, destination);
        if (followDrop) {
            activate(destination);
            Desktop::focusState()->fullWindowFocus(window, Desktop::FOCUS_REASON_WORKSPACE_CHANGE);
        } else if (!destination->visible() && Desktop::focusState()->window() == window) {
            const auto focusedMonitor = Desktop::focusState()->monitor();
            const auto current = focusedMonitor ? focusedMonitor->m_activeWorkspace : nullptr;
            auto focus = current ? current->getLastFocusedWindow() : nullptr;
            if (!focus || focus == window || focus->m_workspace != current)
                focus = current ? current->getFirstWindow() : nullptr;
            Desktop::focusState()->fullWindowFocus(focus, Desktop::FOCUS_REASON_WORKSPACE_CHANGE);
        }
        const double duration = std::clamp(setting("stage_transition_ms", 300), 0L, 2000L);
        if (!followDrop && !destination->visible() && duration > 0 && numberSetting("animations:enabled", 1) && !blocked()) {
            // Resolve the destination layout and sidebar before constructing the
            // flight. The source was saved before native dragEnd restored tiling.
            lastDragged.reset();
            forceRefresh = true;
            sync();
            const auto* tiles=TilesController::get();
            const auto tile=tiles && tiles->available()?tiles->preferredTile(destination,monitor):0;
            if (auto* screen = screenFor(monitor,tile); screen && interactive(*screen)) {
                const auto card = std::ranges::find_if(screen->cards, [&](const auto& c) { return c.workspace == destination; });
                if (card != screen->cards.end()) {
                    if (const auto target = window->layoutTarget(); target && target->floating()) {
                        if (!edgeTransfer) {
                            const auto area = desktop(*screen);
                            const auto center = stage::mapPreviewCenter(
                                {sidebar(*screen).x + screen->geometry.padding,
                                 screen->base.y + screen->geometry.cardTop(std::distance(screen->cards.begin(), card),screen->scroll),
                                 screen->geometry.cardWidth, screen->geometry.cardHeight},
                                {area.x, area.y, area.w, area.h}, dropOrigin.middle().x, dropOrigin.middle().y);
                            floatingCenter = Vector2D{center.first, center.second};
                        }
                        // Keep the mapped pointer placement after releasing frozen
                        // geometry; the animated source may now be outside its clip.
                        target->setPositionGlobal(CBox{floatingCenter.value_or(dropPoint) - target->position().size() / 2,
                            target->position().size()});
                    }
                    window->positionAnimation()->warp();
                    window->sizeAnimation()->warp();
                    updatePreviews(*screen, *card);
                    const auto preview = std::ranges::find_if(card->previews, [&](const auto& p) { return p.window == window; });
                    if (preview != card->previews.end()) {
                        const double p = flightProgress(*screen);
                        for (auto& flight : screen->flights) {
                            retargetFlight(flight, p, monitor);
                        }
                        std::erase_if(screen->flights, [&](const auto& f) { return f.preview.window == window; });
                        const auto target = preview->target.copy().translate(Vector2D{sidebar(*screen).x + screen->geometry.padding,
                            screen->base.y + screen->geometry.cardTop(std::distance(screen->cards.begin(), card),screen->scroll)});
                        screen->flights.push_back({*preview, dropOrigin, target, dropRadius, previewRadii(target), true});
                        if (edgeTransfer || scrollingTiled(window)) {
                            screen->flights.back().fromViewport = edgeTransfer ? originViewport.value_or(desktopViewport(*screen)) :
                                stage::edgeViewport(rect(dropOrigin), 0, 0);
                            screen->flights.back().toViewport = cardViewport(*screen,CBox{sidebar(*screen).x + screen->geometry.padding,
                                screen->base.y + screen->geometry.cardTop(std::distance(screen->cards.begin(), card),screen->scroll), screen->geometry.cardWidth, screen->geometry.cardHeight});
                        }
                        screen->flights.back().edgeTransfer = edgeTransfer;
                        screen->flightStart = Clock::now();
                        screen->flightDuration = duration;
                        updatePreviewLiveness();
                        damage(*screen);
                        armMotion();
                    }
                }
            }
        }
    }
    lastDragged.reset();
    cancelDrop = false;
    traceDrop("complete", window, destination);
    request();
}

void StageController::Impl::correctFloating(const PHLMONITOR& monitor, const CBox& desktop, const PHLWORKSPACE& workspace) {
    const auto* drag = Layout::mgr()->dragController().get();
    for (const auto& window : Desktop::windowState()->windows()) {
        if ((workspace && (window->m_workspace!=workspace || static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED))) || !window->mapped() || !window->isFloating() || window->m_monitor != monitor || window->onSpecialWorkspace() || Fullscreen::controller()->isFullscreen(window) ||
            (drag && drag->target() && drag->target()->window() == window))
            continue;
        const auto target = window->layoutTarget();
        if (!target)
            continue;
        auto box = target->position();
        // Keep the user's placement if at least a small reachable piece remains.
        if (box.x + box.w >= desktop.x + 24 && box.x <= desktop.x + desktop.w - 24 && box.y + box.h >= desktop.y + 24 && box.y <= desktop.y + desktop.h - 24)
            continue;
        box.x = std::clamp(box.x, desktop.x, std::max(desktop.x, desktop.x + desktop.w - box.w));
        box.y = std::clamp(box.y, desktop.y, std::max(desktop.y, desktop.y + desktop.h - box.h));
        target->setPositionGlobal(box);
    }
}

void StageController::Impl::renderStage(eRenderStage stage) {
    if (stage == RENDER_PRE && !rendering && !renderContext().m_renderingSnapshot)
        stagePassQueued = false;
    if (!enabled || rendering || stagePassQueued)
        return;
    const auto monitor = renderContext().m_data.pMonitor.lock();
    if (renderBlocked(monitor) || (TilesController::get() && TilesController::get()->monitorFullscreen(monitor) && !overviewRendering))
        return;
    const auto progress = sidebarProgress ? sidebarProgress(monitor) : std::nullopt;
    if (progress && *progress >= 1.0)
        return;
    auto* screen = visualScreenFor(monitor);
    if (TilesController::get() && TilesController::get()->available()) {
        const auto visible=std::ranges::find_if(screens,[&](const Screen& s) { return s.monitor==monitor && s.geometry.enabled() && s.shown>0; });
        if (visible!=screens.end()) screen=&*visible;
    }
    if (!screen || !screen->geometry.enabled() || monitor->m_activeSpecialWorkspace || (screen->shown <= 0 || visibility <= 0))
        return;
    if (stage == (progress ? RENDER_PRE_WINDOWS : RENDER_POST_WINDOWS)) {
        stagePassQueued = true;
        const PHLMONITORREF ref = monitor;
        CBox bounds{{},monitor->m_size};
        if (!progress && !screen->tile && screen->flights.empty() && !screen->paneTransition && !dragHover && !reorderArmed)
            bounds=sidebar(*screen).translate(-monitor->m_position);
        else if (!progress && clustered(*screen) && !(swipe && swipe->prepared && swipe->monitor==monitor) && !dragHover && !TilesController::get()->transferDragging() && !(tileDragCandidate && reorderArmed)) {
            bool first=true,settled=true;
            CBox combined;
            for (const auto& column:screens) if (column.monitor==monitor) {
                settled &= column.flights.empty() && !column.paneTransition;
                if (!column.geometry.enabled()) continue;
                const auto band=sidebar(column);
                if (first) { combined=band; first=false; }
                else {
                    const auto end=Vector2D{std::max(combined.x+combined.w,band.x+band.w),std::max(combined.y+combined.h,band.y+band.h)};
                    combined.x=std::min(combined.x,band.x); combined.y=std::min(combined.y,band.y);
                    combined.w=end.x-combined.x; combined.h=end.y-combined.y;
                }
            }
            if (settled && !first) bounds=combined.translate(-monitor->m_position);
        }
        renderContext().m_pass.add(makeUnique<StagePassElement>([this, ref] {
            if (const auto mon = ref.lock())
                draw(mon);
        }, bounds));
    }
}

void StageController::Impl::draw(const PHLMONITOR& monitor) {
    ++drawCalls;
    const auto started=Clock::now();
    Hyprutils::Utils::CScopeGuard timeDraw{[&] {
        const auto ns=static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-started).count());
        drawNanos+=ns; drawMaxNanos=std::max(drawMaxNanos,ns);
    }};
    if (TilesController::get() && TilesController::get()->available()) {
        for (auto& screen:screens) if (screen.monitor==monitor) { drawingScreen=&screen; drawOne(monitor); }
        // Complete every column's stationary pane before painting flights.
        // Otherwise a later column can cut through an earlier column's flight.
        if (!sidebarProgress || !sidebarProgress(monitor)) {
            for (auto& screen:screens) if (screen.monitor==monitor) {
                drawingScreen=&screen;
                if (auto* visual=visualScreenFor(monitor); visual && hooksReady && !renderBlocked(monitor) && !rendering && Render::GL::gl())
                    drawFlights(*visual,monitor);
            }
        }
        drawingScreen=nullptr;
        drawDragHover(monitor);
        drawSidebarGhost(monitor);
    } else drawOne(monitor);
}
void StageController::Impl::drawOne(const PHLMONITOR& monitor) {
    auto* screen = visualScreenFor(monitor);
    if (!screen || !hooksReady || renderBlocked(monitor) || rendering || !Render::GL::gl())
        return;
    screen->capturePreviews.clear();
    const auto now = Clock::now();
    if (now - screen->lastFrame > std::chrono::seconds(1)) {
        screen->frameSampleStart = now;
        screen->frameCount = 0;
        screen->previewRenderFPS = 0;
    }
    screen->lastFrame = now;
    ++screen->frameCount;
    const double sampleSeconds = std::chrono::duration<double>(now - screen->frameSampleStart).count();
    if (sampleSeconds >= 1) {
        screen->previewRenderFPS = screen->frameCount / sampleSeconds;
        screen->frameSampleStart = now;
        screen->frameCount = 0;
    }
    const auto physical = [&](CBox box) { return box.translate(-monitor->m_position).scale(monitor->m_scale); };
    const auto previousClip = renderContext().m_data.clipBox;
    const CBox outputClip = physical(CBox{monitor->m_position, monitor->m_size});
    const auto drawPane = [&](const std::vector<Card>& cards, const stage::Geometry& geometry, double scroll, bool right, double offset, double reveal = -1) {
      const auto area = rect(sidebarFor(*screen,geometry,right));
      const auto topAt = [&](std::size_t i) {
        const auto& card = cards[i];
        const double elapsed = std::chrono::duration<double, std::milli>(Clock::now() - card.shiftStart).count();
        const double progress = swipe && &swipe->visual == screen ? stage::transitionProgress(swipe->progress, 1) :
            stage::transitionProgress(elapsed, std::clamp(setting("stage_transition_ms", 300), 0L, 2000L));
        return geometry.cardTop(i, scroll) + card.shift * (1 - progress) + previewOffset(card);
      };
      std::vector<std::size_t> visible;
      for (std::size_t i = 0; i < cards.size(); ++i) {
        const double top = topAt(i);
        if (top + geometry.cardHeight > geometry.paddingTop && top < screen->base.h - geometry.paddingBottom)
            visible.push_back(i);
      }
      for (std::size_t rank = 0; rank < visible.size(); ++rank) {
        const auto i = visible[rank];
        const auto& card = cards[i];
        const double top = topAt(i);
        const double cardOffset = reveal < 0 ? offset : offset * (1 - stage::staggeredProgress(reveal, rank, visible.size(), screen->revealFromBottom));
        const auto stripClip = physical(CBox{area.x + cardOffset, area.y + geometry.paddingTop, area.width,
            area.height - geometry.paddingTop - geometry.paddingBottom}).intersection(outputClip);
        if (stripClip.w <= 0 || stripClip.h <= 0)
            continue;
        const auto workspace = card.workspace.lock();
        const CBox box{area.x + geometry.padding + cardOffset, screen->base.y + top, geometry.cardWidth, geometry.cardHeight};
        const auto cardClip = physical(box).intersection(stripClip);
        if (cardClip.w <= 0 || cardClip.h <= 0)
            continue;
        if (&cards == &screen->cards && screen->reorderTo && screen->reorderHover == i) {
            // Drag reorder: the lifted card's slot travels to the previewed
            // position as an empty, accent-tinted placeholder.
            const auto accent = CHyprColor(static_cast<uint64_t>(setting("focus_selected_color", 0xF23DC7FF)));
            const auto ringRound = mapCornerRadii(previewRadii(box), [&](float radius) {
                return std::lround(radius * monitor->m_scale);
            });
            renderContext().m_data.clipBox = stripClip;
            Render::GL::gl()->renderRect(renderContext(), physical(box), accent.modifyA(0.12F), {.round = ringRound, .roundingPower = 2.0F});
            Render::GL::gl()->renderBorder(renderContext(), physical(box), Config::CGradientValueData{accent},
                {.round = ringRound, .roundingPower = 2.0F, .borderSize = 2, .a = 0.9F, .outerRound = -1});
            continue;
        }
        renderContext().m_data.clipBox = cardClip;
        // Backdrop: the desktop region of the cached background framebuffer
        // (wallpaper and background-layer content like desktop dashboards),
        // aligned so every card — occupied, active or synthetic empty — shows
        // the same desk content the desktop itself does. The clip trims the
        // off-desktop part of the framebuffer.
        if (screen->background && screen->background->getTexture()) {
            const auto deskRect = desktopCanvas(*screen);
            if (clustered(*screen)) {
                // All columns share the monitor aspect ratio. Wallpaper fills
                // the card while the tile-local workspace is centered within it.
                Render::GL::gl()->renderTexture(renderContext(), screen->background->getTexture(), physical(box), {.a = 1.0F});
            } else if (deskRect.w > 0 && deskRect.h > 0) {
                const double sx = box.w / deskRect.w;
                const double sy = box.h / deskRect.h;
                const CBox backdropBox{box.x - (deskRect.x - monitor->m_position.x) * sx,
                                       box.y - (deskRect.y - monitor->m_position.y) * sy,
                                       monitor->m_size.x * sx, monitor->m_size.y * sy};
                Render::GL::gl()->renderTexture(renderContext(), screen->background->getTexture(), physical(backdropBox), {.a = 1.0F});
            }
        }
        if (!workspace) {
            renderContext().m_data.clipBox = stripClip;
            continue;
        }
        if (card.previewsReady) {
            const auto workspaceViewport=cardDesktopViewport(*screen,box);
            const auto workspaceClip=physical(workspaceViewport).intersection(cardClip);
            for (const auto& preview : card.previews) {
                const auto window = preview.window.lock();
                if (!window || !window->mapped() || window->isHidden() || static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED) || window->m_workspace != workspace || flying(*screen, window) || thumbnailDrag == window || (TilesController::get() && TilesController::get()->transferDragging() && TilesController::get()->transferMember(window)))
                    continue;
                const auto radius = previewRadii(preview.target);
                const CBox target = preview.target.copy().translate(box.pos());
                // Export the geometry actually drawn into this frame, including
                // slide/scroll offsets and card/output clipping. Consumers select
                // the preview but capture the native window by its address.
                const CBox logicalClip = workspaceClip.copy().scale(1.0 / monitor->m_scale).translate(monitor->m_position);
                const CBox visible = target.intersection(logicalClip);
                // An off-tape column has no pixels in this card. Do not enter
                // native surface/edge rendering for it (including CSD bounds).
                if (clustered(*screen) && previewFootprint(window,target).intersection(logicalClip).empty()) {
                    ++previewCulled;
                    continue;
                }
                double renderedRounding = 0;
                ++previewDraws;
                drawPreview(window, monitor, target, workspaceClip, radius,
                    (window->isFloating() || scrollingTiled(window)) ? std::optional{cardViewport(workspaceViewport)} : std::nullopt, &renderedRounding);
                if (previewLayer(window) != stage::PreviewLayer::Hidden && visible.w >= 1 && visible.h >= 1)
                    screen->capturePreviews.push_back({window, target, logicalClip, renderedRounding});
            }
            // The glow is centered on the card edges and clipped only by the
            // output: the sidebar clip would cut the desktop-facing edge.
            if (setting("stage_active_glow", 0) != 0 && workspace == screenWorkspace(*screen)) {
                const auto glow = CHyprColor(static_cast<uint64_t>(setting("focus_selected_color", 0xF23DC7FF)));
                const auto glowRound = previewRadii(box);
                const bool rounded = glowRound.isRounded();
                const auto ringRound = [&](int outset) {
                    return mapCornerRadii(glowRound, [&](float radius) {
                        // Keep the legacy outset when the entire card is square.
                        return radius > 0.F || !rounded ? std::lround(radius * monitor->m_scale) + outset : 0L;
                    });
                };
                const auto ringBox = physical(CBox{box.x - 2, box.y - 2, box.w + 4, box.h + 4});
                const auto haloBox = physical(CBox{box.x - 7, box.y - 7, box.w + 14, box.h + 14});
                renderContext().m_data.clipBox = outputClip;
                Render::GL::gl()->renderBorder(renderContext(), haloBox, Config::CGradientValueData{glow.modifyA(static_cast<float>(glow.a * 0.30))},
                    {.round = ringRound(5), .roundingPower = 2.0F, .borderSize = 5, .a = 0.5F, .outerRound = -1});
                Render::GL::gl()->renderBorder(renderContext(), ringBox, Config::CGradientValueData{glow},
                    {.round = ringRound(1), .roundingPower = 2.0F, .borderSize = 2, .a = 1.0F, .outerRound = -1});
                renderContext().m_data.clipBox = stripClip;
            }
            // Mark the original numbered slot while its drag ghost is away.
            if (screen->reorderHover == i && !screen->reorderTo) {
                const auto accent = CHyprColor(static_cast<uint64_t>(setting("focus_selected_color", 0xF23DC7FF)));
                const auto hoverRingRound = mapCornerRadii(previewRadii(box), [&](float radius) {
                    return std::lround(radius * monitor->m_scale);
                });
                renderContext().m_data.clipBox = outputClip;
                Render::GL::gl()->renderRect(renderContext(), physical(box), accent.modifyA(0.18F), {});
                Render::GL::gl()->renderBorder(renderContext(), physical(box), Config::CGradientValueData{accent},
                    {.round = hoverRingRound, .roundingPower = 2.0F, .borderSize = 2, .a = 0.9F, .outerRound = -1});
                renderContext().m_data.clipBox = stripClip;
            }
            renderContext().m_data.clipBox = stripClip;
        }
      }
    };
    const auto progress = sidebarProgress ? sidebarProgress(monitor) : std::nullopt;
    if (progress) {
        // Only-current-workspace overview does not own the sidebar's windows.
        // Slide that separate pane out beneath the overview's window passes.
        const double travel = screen->geometry.bandWidth + 8 + (screen->right ?
            monitor->m_position.x + monitor->m_size.x - (screen->base.x + screen->base.w) :
            screen->base.x - monitor->m_position.x);
        const double hidden = 1 - screen->shown * (1 - std::clamp(*progress, 0.0, 1.0));
        drawPane(screen->cards, screen->geometry, screen->scroll, screen->right,
            (screen->right ? 1 : -1) * travel * hidden);
    } else if (swipe && &swipe->visual == screen && swipe->sourceCovered) {
        if (!swipe->targetCovered) {
            const double travel = screen->right ? monitor->m_position.x + monitor->m_size.x - (screen->base.x + screen->base.w) + screen->geometry.bandWidth :
                screen->base.x - monitor->m_position.x + screen->geometry.bandWidth;
            drawPane(screen->cards, screen->geometry, screen->scroll, screen->right,
                (screen->right ? 1 : -1) * travel, swipe->progress);
        }
    } else if (swipe && &swipe->visual == screen && swipe->targetCovered) {
        const double p = stage::transitionProgress(swipe->progress, 1);
        const double width = screen->departingGeometry.bandWidth;
        const double travel = screen->departingRight ? monitor->m_position.x + monitor->m_size.x - (screen->base.x + screen->base.w) + width :
            screen->base.x - monitor->m_position.x + width;
        drawPane(screen->departingCards, screen->departingGeometry, screen->departingScroll, screen->departingRight,
            (screen->departingRight ? 1 : -1) * travel * p);
    } else if (screen->paneTransition) {
        const double elapsed = std::chrono::duration<double, std::milli>(Clock::now() - screen->paneStart).count();
        const double t = swipe && &swipe->visual == screen ? swipe->progress :
            screen->paneDuration > 0 ? std::clamp(elapsed / screen->paneDuration, 0.0, 1.0) : 1;
        const double p = stage::transitionProgress(t, 1);
        const auto travel = [&](bool right, double width) {
            return right ? monitor->m_position.x + monitor->m_size.x - (screen->base.x + screen->base.w) + width :
                           screen->base.x - monitor->m_position.x + width;
        };
        drawPane(screen->departingCards, screen->departingGeometry, screen->departingScroll, screen->departingRight,
            (screen->departingRight ? 1 : -1) * travel(screen->departingRight, screen->departingGeometry.bandWidth) * p);
        drawPane(screen->cards, screen->geometry, screen->scroll, screen->right,
            (screen->right ? 1 : -1) * travel(screen->right, screen->geometry.bandWidth) * (1 - p));
    } else {
        const double slide = (screen->right ? 1 : -1) * (1 - screen->shown * visibility) * screen->geometry.bandWidth;
        if (!screen->covered && screen->shown < 1 && visibility == 1) {
            const double duration = std::clamp(setting("stage_transition_ms", 300), 0L, 2000L);
            const double elapsed = std::chrono::duration<double, std::milli>(Clock::now() - screen->slideStart).count();
            const double t = duration > 0 ? std::clamp(elapsed / duration, 0.0, 1.0) : 1;
            drawPane(screen->cards, screen->geometry, screen->scroll, screen->right,
                (screen->right ? 1 : -1) * (1 - screen->slideFrom) * screen->geometry.bandWidth, t);
        } else
            drawPane(screen->cards, screen->geometry, screen->scroll, screen->right, slide);
    }
    renderContext().m_data.clipBox = previousClip;
    if (progress)
        return;
    if (!TilesController::get() || !TilesController::get()->available())
        drawFlights(*screen, monitor);
    if (!TilesController::get() || !TilesController::get()->available()) { drawDragHover(monitor); drawSidebarGhost(monitor); }
}

std::vector<PHLWINDOW> StageController::Impl::sidebarDragWindows() const {
    std::vector<PHLWINDOW> members;
    if (tileDragCandidate) {
        for (const auto& ref:tileDragMembers) if (auto window=ref.lock(); window && window->mapped() && !window->isHidden()) members.push_back(window);
    } else if (const auto workspace=pressed.lock()) {
        for (const auto& window:Desktop::windowState()->windows())
            if (window->mapped() && !window->isHidden() && window->m_workspace==workspace &&
                !static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED)) members.push_back(window);
    }
    return members;
}

std::vector<WindowSlot> StageController::Impl::sidebarGhostSlots(const std::vector<PHLWINDOW>& members, const Vector2D& point) const {
    std::vector<WindowInput> inputs;
    for (size_t i=0;i<members.size();++i) if (!members[i]->isHidden()) {
        const auto b=members[i]->getFullWindowBoundingBox();
        inputs.push_back({.index=i,.natural={b.x,b.y,b.w,b.h}});
    }
    LayoutConfig config; config.minWindowLength=24; config.outerPaddingTop=config.outerPaddingBottom=config.outerPaddingLeft=config.outerPaddingRight=4;
    MissionControlLayout layout;
    return layout.compute(inputs,{point.x-110,point.y-80,220,160},config);
}

void StageController::Impl::drawSidebarGhost(const PHLMONITOR& monitor) {
    auto* tiles=TilesController::get();
    const bool sidebarDrag=reorderArmed && !tileDragPending && !cancelDrop;
    const bool transfer=tiles && tiles->transferDragging();
    if (!sidebarDrag && !transfer) return;
    const auto members=sidebarDrag?sidebarDragWindows():tiles->transferMembers();
    const auto point=sidebarDrag?Input::mgr()->getMouseCoordsInternal():tiles->transferPoint();
    if (!monitor->logicalBox().containsPoint(point)) return;
    const CBox clip{{},monitor->m_transformedSize};
    for (const auto& slot:sidebarGhostSlots(members,point))
        drawPreview(members[slot.index],monitor,box(slot.target),clip,8,stage::edgeViewport(rect(monitor->logicalBox()),0,0));
}

void StageController::Impl::fitColumns(const PHLWORKSPACE& workspace, double scale) {
    std::erase_if(fittedColumns, [](const auto& entry) { return !entry.column.lock(); });
    if (scale == 1) {
        for (auto& entry : fittedColumns) {
            if (entry.workspace != workspace)
                continue;
            const auto column = entry.column.lock();
            entry.fraction = stage::foreignColumnNative(entry.fraction, column->getColumnWidth());
            column->setColumnWidth(static_cast<float>(entry.fraction.native));
            entry.fraction.written = column->getColumnWidth();
            entry.fraction.scale = 1;
        }
        return;
    }
    const bool starting = std::ranges::none_of(fittedColumns, [&](const auto& entry) { return entry.workspace == workspace; });
    for (const auto& column : scrollingColumns(workspace)) {
        const double current = column->getColumnWidth();
        auto known = std::ranges::find_if(fittedColumns, [&](const auto& entry) { return entry.column.lock() == column; });
        if (known == fittedColumns.end()) {
            fittedColumns.push_back({column, workspace, {starting ? current : stage::nativeColumnFraction(current, scale), current, scale, std::nullopt}});
            known = std::prev(fittedColumns.end());
        } else
            known->fraction = stage::foreignColumnNative(known->fraction, current);
        column->setColumnWidth(static_cast<float>(stage::pushedColumnFraction(known->fraction.native, scale)));
        known->fraction.written = column->getColumnWidth();
        known->fraction.scale = scale;
    }
}

// Also retain a user resize made since the last reservation recheck.
void StageController::Impl::restoreFittedColumns() {
    for (const auto& entry : std::exchange(fittedColumns, {})) {
        if (const auto column = entry.column.lock()) {
            const auto fraction = stage::foreignColumnNative(entry.fraction, column->getColumnWidth());
            // Closing at fill leaves width 1. Hyprland's private restore width
            // still holds our pre-fill scaled fraction; unmaximize after Stage
            // closes restores that scaled value. We cannot correct that here.
            column->setColumnWidth(static_cast<float>(fraction.native));
        }
    }
}

double StageController::Impl::previewDuration() const {
    if (!numberSetting("animations:enabled", 1))
        return 0;
    return std::min<double>(200, std::clamp(setting("stage_transition_ms", 300), 0L, 2000L));
}

double StageController::Impl::previewOffset(const Card& card) const {
    if (card.previewFrom == card.previewTo)
        return card.previewTo;
    const double elapsed = std::chrono::duration<double, std::milli>(Clock::now() - card.previewStart).count();
    return card.previewFrom + (card.previewTo - card.previewFrom) * stage::transitionProgress(elapsed, previewDuration());
}

void StageController::Impl::updateReorderPreview() {
    const auto workspace = pressed.lock();
    const bool active = reorderArmed && workspace && workspace->numberedID() && dragReorder();
    const auto point = Input::mgr()->getMouseCoordsInternal();
    for (auto& screen : screens) {
        std::optional<std::size_t> source, target;
        if (active && screen.monitor.lock() == pressMonitor.lock()) {
            const auto it = std::ranges::find_if(screen.cards, [&](const Card& card) { return card.workspace == workspace; });
            if (it != screen.cards.end())
                source = std::distance(screen.cards.begin(), it);
        }
        if (source) {
            // Numbered slots (real and synthetic) come first; named workspaces
            // follow them and never take part.
            std::size_t slots = 0;
            while (slots < screen.cards.size() && cardID(screen.cards[slots]) > 0)
                ++slots;
            const auto band = sidebar(screen);
            const bool inside = point.x >= band.x && point.x < band.x + band.w && point.y >= screen.base.y && point.y < screen.base.y + screen.base.h;
            target = source;
            if (inside && *source < slots) {
                std::vector<double> centres;
                for (std::size_t i = 0; i < slots; ++i)
                    centres.push_back(screen.base.y + screen.geometry.cardTop(i, screen.scroll) + screen.geometry.cardHeight / 2);
                const double pitch = slots > 1 ? centres[1] - centres[0] : screen.geometry.cardHeight;
                target = stage::reorderTarget(centres, point.y, screen.reorderTo ? screen.reorderTo : source, pitch * 0.15);
            }
        }
        screen.reorderTo = target;
        for (std::size_t i = 0; i < screen.cards.size(); ++i) {
            auto& card = screen.cards[i];
            const std::size_t slot = source && target ? stage::reorderSlot(i, *source, *target) : i;
            const double to = screen.geometry.cardTop(slot, 0) - screen.geometry.cardTop(i, 0);
            if (card.previewTo == to)
                continue;
            card.previewFrom = previewOffset(card);
            card.previewTo = to;
            card.previewStart = Clock::now();
            damage(screen);
            armMotion();
        }
    }
}

void StageController::Impl::clearReorderPreview() {
    for (auto& screen : screens) {
        screen.reorderTo.reset();
        for (auto& card : screen.cards) {
            if (card.previewTo == 0)
                continue;
            card.previewFrom = previewOffset(card);
            card.previewTo = 0;
            card.previewStart = Clock::now();
            damage(screen);
            armMotion();
        }
    }
}

// Workspace numbers belong to the sidebar slots: the dragged workspace takes
// the number of the slot it was dropped on and the workspaces in between take
// their neighbours' numbers. Workspace objects (windows, layout, scroll
// position) are kept; only their ids change.
bool StageController::Impl::commitReorder(Screen& screen, const PHLWORKSPACE& workspace) {
    if (!workspace || !screen.reorderTo || !dragReorder())
        return false;
    const auto source = std::ranges::find_if(screen.cards, [&](const Card& card) { return card.workspace == workspace; });
    if (source == screen.cards.end())
        return false;
    std::vector<int64_t> ids;
    std::vector<bool> occupied;
    for (const auto& card : screen.cards) {
        if (cardID(card) <= 0)
            break;
        ids.push_back(cardID(card));
        occupied.push_back(card.workspace.lock() != nullptr);
    }
    const auto from = static_cast<std::size_t>(std::distance(screen.cards.begin(), source));
    const auto to = *screen.reorderTo;
    if (ids.empty())
        return false;
    const WorkspaceKey temp = std::max<WorkspaceKey>(blankWorkspaceKey(), ids.back() + 1);
    const auto steps = stage::reorderSteps(ids, occupied, from, to, temp);
    if (steps.empty() || temp > std::numeric_limits<Workspace::WorkspaceIDContainer>::max())
        return false;
    const auto change = [](int64_t from, int64_t to) {
        const auto moving = workspaceForKey(from);
        if (!moving || !moving->numberedID() || workspaceForKey(to))
            return false;
        moving->changeID(Workspace::SWorkspaceNumberedID{static_cast<Workspace::WorkspaceIDContainer>(to)});
        return workspaceKey(moving) == to;
    };
    std::vector<stage::WorkspaceIdChange> done;
    for (const auto& step : steps) {
        if (!change(step.from, step.to)) {
            for (auto undo = done.rbegin(); undo != done.rend(); ++undo)
                change(undo->to, undo->from);
            dropTrace = {{{"event", "sidebar_reorder"}, {"success", false}, {"from", step.from}, {"to", step.to}}};
            return false;
        }
        done.push_back(step);
    }
    const auto mapping = stage::reorderMapping(steps);
    if (auto* tiles = TilesController::get()) {
        tiles::Renumbering renumbering;
        for (const auto& change : mapping)
            renumbering.emplace_back(change.from, change.to);
        tiles->renumberWorkspaces(screen.monitor.lock(), renumbering);
    }
    nlohmann::json changes = nlohmann::json::array();
    for (const auto& change : mapping)
        changes.push_back({change.from, change.to});
    dropTrace = {{{"event", "sidebar_reorder"}, {"success", true}, {"changes", changes}}};
    return true;
}

void StageController::Impl::returnSidebarCard(const PHLWORKSPACE& workspace, const PHLMONITOR& monitor, tiles::Id tile,
                                             const std::vector<WindowSlot>& ghosts, const std::vector<PHLWINDOW>& members) {
    auto* screen=screenFor(monitor,tile);
    const double duration=std::clamp(setting("stage_transition_ms",300),0L,2000L);
    if (!workspace || !screen || !interactive(*screen) || duration<=0 || !numberSetting("animations:enabled",1)) return;
    const auto card=std::ranges::find_if(screen->cards,[&](const Card& c) { return c.workspace==workspace; });
    if (card==screen->cards.end()) return;
    updatePreviews(*screen,*card);
    const CBox slot{sidebar(*screen).x+screen->geometry.padding,
        screen->base.y+screen->geometry.cardTop(std::distance(screen->cards.begin(),card),screen->scroll),screen->geometry.cardWidth,screen->geometry.cardHeight};
    const double progress=flightProgress(*screen);
    for (auto& flight:screen->flights) retargetFlight(flight,progress,monitor);
    for (const auto& ghost:ghosts) {
        const auto window=members[ghost.index];
        const auto preview=std::ranges::find_if(card->previews,[&](const Preview& p) { return p.window==window; });
        if (preview==card->previews.end()) continue;
        std::erase_if(screen->flights,[&](const Flight& f) { return f.preview.window==window; });
        const auto target=preview->target.copy().translate(slot.pos());
        screen->flights.push_back({*preview,box(ghost.target),target,8,previewRadii(target),true});
        screen->flights.back().nativeDestination=true; // Preserve the sampled ghost, clipping at the output only.
        screen->flights.back().previewOnly=true;
        if (scrollingTiled(window)) {
            screen->flights.back().fromViewport=stage::edgeViewport(ghost.target,0,0);
            screen->flights.back().toViewport=cardViewport(*screen,slot);
        }
    }
    screen->flightStart=Clock::now(); screen->flightDuration=duration;
    armMotion(); damage(*screen);
}

void StageController::Impl::drawDragHover(const PHLMONITOR& monitor) {
    const auto physical=[&](CBox area) { return area.translate(-monitor->m_position).scale(monitor->m_scale); };
    if (dragHover && dragHover->monitor == monitor) {
        if (const auto window = dragHover->window.lock()) {
            const auto frame = dragHoverFrame();
            const auto box = hymission::box(frame.window);
            const auto bounds = dragHover->onDesktop ? rect(CBox{monitor->m_position, monitor->m_size}) : flightBounds(monitor);
            const auto clip = physical(CBox{bounds.x, bounds.y, bounds.width, bounds.height});
            const auto radius = dragHover->onDesktop ? window->presentation().rounding() : previewRadii(box);
            if ((TilesController::get() && TilesController::get()->enabled(monitor)) || !dragHover->edgeTransfer)
                drawPreview(window, monitor, box, clip, radius, std::nullopt, nullptr, dragHover->onDesktop);
            else if (stage::overviewEndpointVisible({frame.window, frame.viewport, frame.viewport.box}))
                drawPreview(window, monitor, box, clip, radius, frame.viewport, nullptr, dragHover->onDesktop);
        }
    }
}

CBox StageController::Impl::sidebarFor(const Screen& screen,const stage::Geometry& geometry,bool right) const {
    if (clustered(screen)) {
        const auto monitor=screen.monitor.lock();
        double x=baseArea(monitor).x;
        for (const auto& v:TilesController::get()->views(monitor)) {
            if (v.id==screen.tile) return {x,screen.base.y,geometry.bandWidth,screen.base.h};
            const double scale=geometry.cardWidth/std::max(1.0,screen.base.w);
            x+=screenBase(monitor,v.id).w*scale+geometry.bandWidth-geometry.cardWidth;
        }
    }
    return box(stage::sidebarArea(rect(screen.base),geometry,right));
}
CBox StageController::Impl::sidebar(const Screen& screen) const { return sidebarFor(screen,screen.geometry,screen.right); }
double StageController::Impl::desktopReservation(const Screen& screen) const {
    if (!clustered(screen)) return screen.geometry.reservation;
    const auto monitor=screen.monitor.lock();
    const double width=baseArea(monitor).w;
    // tileLayout stores the same complete scene width in every column,
    // including empty/prepared columns. Do not consult stale live geometry
    // when an overview exit has already prepared a different reference count.
    return screen.geometry.desktopWidth>0?std::clamp(width-screen.geometry.desktopWidth,0.0,std::max(0.0,width-1)):0;
}

CBox StageController::Impl::desktopCanvas(const Screen& screen) const {
    if (!clustered(screen)) return desktop(screen);
    const auto monitor=screen.monitor.lock();
    return box(stage::scaleDesktopRect(rect(CBox{monitor->m_position,monitor->m_size}),rect(baseArea(monitor)),desktopReservation(screen),visibility));
}
CBox StageController::Impl::desktop(const Screen& screen) const {
    if (clustered(screen)) return box(stage::scaleDesktopRect(rect(screen.base),rect(baseArea(screen.monitor.lock())),desktopReservation(screen),visibility));
    auto geometry=screen.geometry;
    geometry.reservation=desktopReservation(screen);
    const auto box = stage::desktopArea(rect(screen.base), geometry, screen.right);
    const auto area = stage::visibilityDesktop(rect(screen.base), box, visibility);
    return {area.x, area.y, area.width, area.height};
}

double StageController::Impl::cardTop(const Screen& screen, std::size_t index) const {
    const auto& card = screen.cards[index];
    const double elapsed = std::chrono::duration<double, std::milli>(Clock::now() - card.shiftStart).count();
    const double p = stage::transitionProgress(elapsed, std::clamp(setting("stage_transition_ms", 300), 0L, 2000L));
    return screen.geometry.cardTop(index, screen.scroll) + card.shift * (1 - p) + previewOffset(card);
}

std::optional<std::size_t> StageController::Impl::cardHit(const Screen& screen, const Vector2D& point, bool activation) const {
    if (!screen.covered && screen.shown < 1)
        return std::nullopt;
    const auto& g = screen.geometry;
    if (activation) {
        auto bounds = sidebar(screen);
        if (const auto monitor = screen.monitor.lock();monitor && !screen.tile) {
            if (screen.right)
                bounds.w = monitor->m_position.x + monitor->m_size.x - bounds.x;
            else {
                bounds.w += bounds.x - monitor->m_position.x;
                bounds.x = monitor->m_position.x;
            }
        }
        std::vector<Rect> cards;
        for (std::size_t i = 0; i < screen.cards.size(); ++i) {
            const double top = screen.base.y + cardTop(screen, i);
            const double visibleTop = std::max(top, screen.base.y + g.paddingTop);
            const double visibleBottom = std::min(top + g.cardHeight, screen.base.y + screen.base.h - g.paddingBottom);
            cards.push_back({bounds.x, visibleTop, bounds.w, std::max(0.0, visibleBottom - visibleTop)});
        }
        return stage::activationCardAt(cards, rect(bounds), point.x, point.y);
    }
    const auto local = point - sidebar(screen).pos();
    if (local.x < g.padding || local.x >= g.padding + g.cardWidth || local.y < g.paddingTop || local.y >= screen.base.h - g.paddingBottom)
        return std::nullopt;
    // Last drawn card wins while animated bounds overlap.
    for (std::size_t i = screen.cards.size(); i > 0; --i) {
        const double top = cardTop(screen, i - 1);
        if (local.y >= top && local.y < top + g.cardHeight)
            return i - 1;
    }
    return std::nullopt;
}

double StageController::Impl::flightProgress(const Screen& screen) const {
    if (swipe && swipe->prepared && &swipe->visual == &screen)
        return swipe->released && swipe->committed ? swipe->settleProgress : swipe->progress;
    if (screen.flightDuration <= 0)
        return 1;
    return std::clamp(std::chrono::duration<double, std::milli>(Clock::now() - screen.flightStart).count() / screen.flightDuration, 0.0, 1.0);
}

bool StageController::Impl::flying(const Screen& screen, const PHLWINDOW& window) const {
    return window && !static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED) && std::ranges::any_of(screen.flights, [&](const auto& flight) { return flight.preview.window == window; });
}

void StageController::Impl::startFlights(Screen& screen, WorkspaceKey previous, const std::vector<Card>& oldCards,
                                       const stage::Geometry& oldGeometry, double oldScroll, bool oldRight,
                                       const std::vector<std::pair<PHLWINDOWREF, CBox>>& origins, PHLWORKSPACE visualActive, bool stopNative) {
    const auto monitor = screen.monitor.lock();
    const auto activeWorkspace = visualActive ? visualActive : clustered(screen)?workspaceForKey(screen.active):screenWorkspace(screen);
    const double duration = std::clamp(setting("stage_transition_ms", 300), 0L, 2000L);
    if (!monitor || duration == 0 || numberSetting("animations:enabled", 1) == 0 || !oldGeometry.enabled() || !screen.geometry.enabled()) {
        screen.flights.clear();
        return;
    }
    if (clustered(screen)) for (auto& card:screen.cards) updatePreviews(screen,card);
    const double oldProgress = flightProgress(screen);
    auto previousFlights = std::move(screen.flights);
    std::vector<PHLWORKSPACE> workspaces;
    const auto addWorkspace = [&](const PHLWORKSPACE& workspace) {
        if (workspace && workspace->m_monitor == monitor && !(workspace->type() == Workspace::eWorkspaceType::SPECIAL) && std::ranges::find(workspaces, workspace) == workspaces.end())
            workspaces.push_back(workspace);
    };
    addWorkspace(workspaceForKey(previous));
    addWorkspace(activeWorkspace);
    for (const auto& flight : previousFlights) {
        if (const auto window = flight.preview.window.lock())
            addWorkspace(window->m_workspace);
    }
    const auto miniature = [&](const PHLWORKSPACE& workspace, const CBox& natural, const std::vector<Card>& cards,
                               const stage::Geometry& geometry, double scroll, bool right, const PHLWINDOW& window, bool cached) -> std::optional<CBox> {
        const auto it = std::ranges::find_if(cards, [&](const Card& card) { return card.workspace == workspace; });
        if (it == cards.end())
            return std::nullopt;
        const double scale = geometry.cardWidth / geometry.desktopWidth;
        const double elapsed = std::chrono::duration<double, std::milli>(Clock::now() - it->shiftStart).count();
        const double shift = cached ? it->shift * (1 - stage::transitionProgress(elapsed, duration)) : 0;
        auto endpoint=screen; endpoint.geometry=geometry; endpoint.right=right;
        const auto band = clustered(screen)?rect(sidebar(endpoint)):stage::sidebarArea(rect(screen.base), geometry, right);
        const auto area = clustered(screen)?rect(desktop(endpoint)):stage::desktopArea(rect(screen.base), geometry, right);
        if (cached || clustered(screen)) {
            const auto preview = std::ranges::find_if(it->previews, [&](const Preview& preview) { return preview.window == window; });
            if (preview != it->previews.end())
                return preview->target.copy().translate(Vector2D{band.x + geometry.padding,
                    screen.base.y + geometry.cardTop(std::distance(cards.begin(), it), scroll) + shift});
        }
        return CBox{band.x + geometry.padding + (natural.x - area.x) * scale,
                    screen.base.y + geometry.cardTop(std::distance(cards.begin(), it), scroll) + shift + (natural.y - screen.base.y) * scale,
                    natural.w * scale, natural.h * scale};
    };
    for (const auto& workspace : workspaces) {
        Screen capture;
        capture.monitor = monitor;
        capture.tile = screen.tile;
        capture.workspace = workspace;
        capture.base = screen.base;
        capture.geometry = screen.geometry;
        capture.right = screen.right;
        // Collect window geometry for the flight. Content stays live throughout.
        capture.geometry.cardWidth = screen.geometry.desktopWidth;
        capture.geometry.cardHeight = screen.base.h;
        Card card;
        card.workspace = workspace;
        if (!updatePreviews(capture, card))
            continue; // Never hide a native window without a usable preview.
        for (auto& preview : card.previews) {
            const auto window = preview.window.lock();
            if (!window)
                continue;
            const auto old = std::ranges::find_if(previousFlights, [&](const Flight& flight) {
                // A visible desktop and its returning card ghost are distinct
                // presentations. A workspace switch starts from the desktop.
                return flight.preview.window == window && (!flight.previewOnly || workspaceKey(workspace)!=previous);
            });
            const auto origin = std::ranges::find_if(origins, [&](const auto& entry) { return entry.first == window; });
            const auto originalBox = origin == origins.end() ? preview.natural : origin->second;
            const auto from = old != previousFlights.end() ? std::optional<CBox>{box(flightFrame(*old, oldProgress, monitor).first)} :
                workspaceKey(workspace) == previous ? std::optional<CBox>{originalBox} : miniature(workspace, originalBox, oldCards, oldGeometry, oldScroll, oldRight, window, true);
            const auto goal = setting("stage_window_decorations", 0) ? preview.natural : CBox{window->positionAnimation()->goal(), window->sizeAnimation()->goal()};
            const auto to = workspace == activeWorkspace ? std::optional<CBox>{preview.natural} :
                miniature(workspace, goal, screen.cards, screen.geometry, screen.scroll, screen.right, window, false);
            if (!from || !to)
                continue;
            const auto nativeRadius = window->presentation().rounding();
            const auto fromRadius = old != previousFlights.end() ? old->roundingAt(oldProgress) :
                workspaceKey(workspace) == previous ? nativeRadius : previewRadii(*from);
            const auto toRadius = workspace == activeWorkspace ? nativeRadius : previewRadii(*to);
            screen.flights.push_back({std::move(preview), *from, *to, fromRadius, toRadius});
            auto& flight = screen.flights.back();
            // Tile-native gaps can differ from the output's gaps_out. Fitting
            // either endpoint to the latter moves the window at the handoff.
            flight.nativeDestination = clustered(screen) || (window->isFloating() && workspace == activeWorkspace);
            if (window->isFloating() && workspace == activeWorkspace && old == previousFlights.end()) {
                // Preserve the sidebar's bounded starting frame, but never fit
                // the real desktop destination. Interrupted flights are already sampled.
                flight.from = box(stage::transitionBoxWithin(rect(flight.from), rect(flight.from), 0, flightBounds(monitor)));
            }
            if (scrollingTiled(window)) {
                const auto miniatureView = [&](const std::vector<Card>& cards, const stage::Geometry& geometry, double scroll, bool right, bool sampled) -> std::optional<stage::EdgeViewport> {
                    auto endpoint=screen; endpoint.geometry=geometry; endpoint.right=right;
                    if (clustered(screen)) {
                        const auto it=std::ranges::find_if(cards,[&](const Card& card) { return card.workspace==workspace; });
                        if (it==cards.end()) return std::nullopt;
                        const double elapsed=std::chrono::duration<double,std::milli>(Clock::now()-it->shiftStart).count();
                        const double shift=sampled?it->shift*(1-stage::transitionProgress(elapsed,duration)):0;
                        // A window thumbnail is not the workspace aperture.
                        // Use the same complete slot as stationary card drawing,
                        // including its centered tile viewport and current shift.
                        const CBox slot{sidebar(endpoint).x+geometry.padding,
                            screen.base.y+geometry.cardTop(std::distance(cards.begin(),it),scroll)+shift,
                            geometry.cardWidth,geometry.cardHeight};
                        return cardViewport(endpoint,slot);
                    }
                    const auto area = clustered(screen)?rect(desktop(endpoint)):stage::desktopArea(rect(screen.base), geometry, right);
                    const auto view = miniature(workspace, box(area), cards, geometry, scroll, right, window, false);
                    return view ? std::optional{cardViewport(screen,*view)} : std::nullopt;
                };
                if (old != previousFlights.end())
                    flight.fromViewport = flightFrame(*old, oldProgress, monitor).second;
                if (!flight.fromViewport) {
                    if (workspaceKey(workspace) == previous) {
                        auto endpoint=screen; endpoint.geometry=oldGeometry; endpoint.right=oldRight;
                        const auto area = clustered(screen)?rect(desktop(endpoint)):stage::desktopArea(rect(screen.base), oldGeometry, oldRight);
                        const double width = blurFramebufferHook ? setting("stage_scrolling_desktop_edge_width", 32) * visibility : 0;
                        flight.fromViewport = stage::desktopEdgeViewport(area, width, oldRight, clustered(screen));
                    } else
                        flight.fromViewport = miniatureView(oldCards, oldGeometry, oldScroll, oldRight, true);
                }
                flight.toViewport = workspace == activeWorkspace ? std::optional{desktopViewport(screen)} :
                    miniatureView(screen.cards, screen.geometry, screen.scroll, screen.right, false);
            }
        }
    }
    if (screen.flights.empty())
        return;
    // Stable partition retains each workspace's stacking order while keeping
    // the new desktop above every departing workspace, including on retarget.
    std::stable_partition(screen.flights.begin(), screen.flights.end(), [&](const Flight& flight) {
        const auto window = flight.preview.window.lock();
        return !window || window->m_workspace != activeWorkspace;
    });
    // Our flight owns the visual switch. Stop the native workspace slide/fade
    // so it cannot resume behind the live preview or flash at the handoff.
    if (stopNative)
        for (const auto& workspace : workspaces) {
            workspace->m_renderOffset->setValueAndWarp(Vector2D{});
            workspace->m_alpha->setValueAndWarp(workspace == activeWorkspace ? 1.F : 0.F);
        }
    screen.flightStart = Clock::now();
    screen.flightDuration = duration;
    damage(screen);
    armMotion();
}

stage::EdgeViewport StageController::Impl::desktopViewport(const Screen& screen) const {
    const double width = blurFramebufferHook ? setting("stage_scrolling_desktop_edge_width", 32) * visibility : 0;
    return stage::desktopEdgeViewport(rect(desktop(screen)), width, screen.right, clustered(screen));
}

CBox StageController::Impl::previewFootprint(const PHLWINDOW& window,const CBox& target) const {
    if (!window) return {};
    const CBox source{window->positionAnimation()->value(),window->sizeAnimation()->value()};
    auto footprint=window->getFullWindowBoundingBox();
    const auto fittedSource=setting("stage_window_decorations",0)?footprint:source;
    const double scale=std::min(target.w/std::max(1.0,fittedSource.w),target.h/std::max(1.0,fittedSource.h));
    const auto fitted=target.middle()-fittedSource.size()*scale/2;
    return footprint.translate(-fittedSource.pos()).scale(scale).translate(fitted);
}

CBox StageController::Impl::cardDesktopViewport(const Screen& screen,const CBox& card) const {
    if (!clustered(screen)) return card;
    const auto area=desktop(screen);
    const double scale=std::min(card.w/area.w,card.h/area.h);
    const auto size=area.size()*scale;
    return CBox{card.middle()-size/2,size};
}

stage::EdgeViewport StageController::Impl::cardViewport(const CBox& card) const {
    const double width = blurFramebufferHook ? setting("stage_scrolling_preview_edge_width", 16) : 0;
    return stage::edgeViewport(rect(card), width, width, width, width);
}

stage::EdgeViewport StageController::Impl::cardViewport(const Screen& screen,const CBox& card) const {
    return cardViewport(cardDesktopViewport(screen,card));
}

std::pair<Rect, std::optional<stage::EdgeViewport>> StageController::Impl::flightFrame(const Flight& flight, double progress, const PHLMONITOR& monitor) const {
    if (flight.fromViewport && flight.toViewport) {
        const auto frame = flight.edgeTransfer ?
            stage::edgeTransferFrame(rect(flight.from), rect(flight.to), *flight.fromViewport, *flight.toViewport, progress) :
            stage::scrollingFlightFrame(rect(flight.from), rect(flight.to), *flight.fromViewport, *flight.toViewport, progress);
        return {frame.window, frame.viewport};
    }
    return {flight.offscreen || flight.desktopDecorations || flight.nativeDestination ? stage::transitionBox(rect(flight.from), rect(flight.to), progress) :
        stage::transitionBoxWithin(rect(flight.from), rect(flight.to), progress, flightBounds(monitor)), std::nullopt};
}

void StageController::Impl::retargetFlight(Flight& flight, double progress, const PHLMONITOR& monitor) {
    const auto [window, viewport] = flightFrame(flight, progress, monitor);
    flight.from = box(window);
    flight.fromViewport = viewport;
    flight.fromRadius = flight.roundingAt(progress);
}

void StageController::Impl::captureWindowPasses(Render::IHyprRenderer* renderer, const PHLMONITOR& monitor,
                                               const stage::EdgeViewport& viewport, const std::function<void()>& render, std::optional<Rect> overviewClip, bool separateFadeouts) {
    if (capturingWindowPasses) {
        ++nestedCaptures;
        render();
        return;
    }
    // Layout work-area bounds place windows, but must not trim their vertical
    // decorations. Keep the scrolling tape's horizontal clip; use the output
    // height for native desktop drawing only, not card/flight coordinate maps.
    const auto shadowViewport = overviewClip ? viewport : stage::desktopShadowViewport(viewport, rect(CBox{monitor->m_position, monitor->m_size}));
    const auto clip = overviewClip.value_or(shadowViewport.box);
    StageWindowPassElement::Elements elements;
    auto& passes = renderer->currentPass(renderContext()).m_passElements;
    const auto first = passes.size();
    capturingWindowPasses = true;
    {
        Hyprutils::Utils::CScopeGuard reset{[&] { capturingWindowPasses = false; }};
        render();
    }
    // Keep earlier desktop passes in place and preserve the native ordering of
    // every surface/decoration appended by this render, including direct adds.
    elements.reserve(passes.size() - first);
    for (size_t i = first; i < passes.size(); ++i)
        elements.push_back(std::move(passes[i].element));
    passes.resize(first);
    if (elements.empty())
        return;
    const PHLMONITORREF ref = monitor;
    const auto enqueue = [&](StageWindowPassElement::Elements batch, const stage::EdgeViewport& edge) {
        if (batch.empty())
            return;
        renderer->addPassElement(renderContext(), makeUnique<StageWindowPassElement>(std::move(batch), [this, ref, edge, clip](auto& passes) {
            if (const auto mon = ref.lock())
                drawWindowPasses(passes, mon, edge, clip);
            else
                for (auto& pass : passes) pass->discard(renderContext());
        }, box(clip).translate(-monitor->m_position)));
    };
    if (overviewClip && !viewport.revealDecorations) {
        // Overview's outer shadow is a separate decoration, not window content.
        // Keep native pass order, but do not put it inside the card's hard crop
        // or edge-gradient framebuffer. Its pass owns its output clipping.
        StageWindowPassElement::Elements batch;
        for (auto& element : elements) {
            if (element->passName() && std::string_view{element->passName()} == "OverviewShadowPassElement") {
                enqueue(std::move(batch), shadowViewport);
                batch.clear();
                renderer->addPassElement(renderContext(), std::move(element));
            } else
                batch.push_back(std::move(element));
        }
        enqueue(std::move(batch), shadowViewport);
        return;
    }
    if (!separateFadeouts) {
        enqueue(std::move(elements), shadowViewport);
        return;
    }
    // Native snapshots cover the whole output, even for a small window. Match
    // the texture to its fadeout and classify the actual animated window body,
    // not that framebuffer-sized render box. Keep each window's pre-blur/dim
    // passes together and preserve native order, alpha and animation geometry.
    StageWindowPassElement::Elements batch;
    for (auto& element : elements) {
        const auto* texture = dynamic_cast<CTexPassElement*>(element.get());
        std::optional<stage::EdgeViewport> edge;
        if (texture) {
            for (const auto& fadeout : Desktop::fadingOutState()->fadeouts()) {
                if (!fadeout)
                    continue;
                const auto fb = fadeout->framebuffer();
                if (fadeout->monitor() != monitor || fadeout->plane() != Desktop::FADEOUT_PLANE_WINDOW_TILED ||
                    !fb || fb->getTexture() != texture->m_data.tex)
                    continue;
                edge = stage::edgeViewportForWindow(shadowViewport, rect(fadeout->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT)));
                break;
            }
        }
        batch.push_back(std::move(element));
        if (edge) {
            enqueue(std::move(batch), *edge);
            batch.clear();
        }
    }
    // Unknown plugin passes have no trustworthy window geometry. Retain the
    // hard clip without inventing a blur classification for them.
    enqueue(std::move(batch), stage::edgeViewport(shadowViewport.box, 0, 0));
}

void StageController::Impl::drawWindowPasses(StageWindowPassElement::Elements& elements, const PHLMONITOR& monitor, const stage::EdgeViewport& viewport,
                                             const Rect& clipGlobal) {
    auto& state = renderContext().m_data;
    const auto previousModif = state.renderModif;
    Hyprutils::Utils::CScopeGuard restore{[&] { state.renderModif = previousModif; }};
    const CBox clip = box(clipGlobal).translate(-monitor->m_position).scale(monitor->m_scale);
    const bool drawn = edgeEffect.draw(monitor, viewport, clip, [&](const CBox& limit) {
        state.renderModif = previousModif;
        const auto damage = state.damage;
        for (auto& element : elements) {
            state.damage = damage;
            state.clipBox = limit;
            CBox* ownClip = nullptr;
            bool* optimize = nullptr;
            if (auto* surface = dynamic_cast<CSurfacePassElement*>(element.get())) {
                ownClip = &surface->m_data.clipBox;
                optimize = &surface->m_data.blockBlurOptimization;
            } else if (auto* texture = dynamic_cast<CTexPassElement*>(element.get()))
                ownClip = &texture->m_data.clipBox;
            else if (auto* rectangle = dynamic_cast<CRectPassElement*>(element.get()))
                ownClip = &rectangle->m_data.clipBox;
            const auto savedClip = ownClip ? *ownClip : CBox{};
            const bool savedOptimize = optimize && *optimize;
            Hyprutils::Utils::CScopeGuard restoreElement{[&] {
                if (ownClip) *ownClip = savedClip;
                if (optimize) *optimize = savedOptimize;
            }};
            if (ownClip) {
                *ownClip = savedClip.empty() ? limit : savedClip.intersection(limit);
                if (const auto* rectangle = dynamic_cast<CRectPassElement*>(element.get()); rectangle && rectangle->m_data.blur) {
                    // Native rect blur samples a full-output texture. Its texture
                    // draw uses clipBox instead of the box-limited damage, so a
                    // Stage-wide clip would paint blur outside a closing window
                    // (including stale pixels outside the blur's updated area).
                    auto blurBox = rectangle->m_data.box;
                    state.renderModif.applyToBox(blurBox);
                    *ownClip = ownClip->intersection(blurBox);
                }
                if (ownClip->empty()) {
                    element->discard(renderContext());
                    continue; // An empty native clip means UNCLIPPED, not invisible.
                }
            }
            // Only the transparent edge scratch layer needs a live backdrop.
            // A hard viewport clip retains native window coordinates and its
            // precomputed wallpaper blur. Forcing live blur there samples the
            // partially repainted window itself at disjoint damage boundaries.
            if (optimize && edgeEffect.backdrop())
                *optimize = true;
            Render::renderer()->draw(renderContext(), element, damage);
        }
    });
    if (auto* tiles=TilesController::get(); tiles && tiles->enabled(monitor)) {
        tiles->edgeError(edgeEffect.error());
        if (drawn && edgeEffect.error().empty() && (viewport.left>0 || viewport.right>0 || viewport.top>0 || viewport.bottom>0)) tiles->edgeActive();
    }
    if (!drawn)
        for (auto& element : elements)
            element->discard(renderContext());
}

void StageController::Impl::drawPreview(const PHLWINDOW& window, const PHLMONITOR& monitor, const CBox& target, const CBox& clip, Math::SCornerRadii radius,
                                       std::optional<stage::EdgeViewport> viewport, double* captureRounding, bool forceDecorations) {
    if (!hooksReady || !renderWindowHook || !renderWindowHook->enabled || !renderWindowHook->m_original || !renderWindow || !window)
        return;
    // Cached cards/flights can outlive a fullscreen change. Do not resurrect a
    // covered window (or its blur) before the next preview collection.
    if (previewLayer(window) == stage::PreviewLayer::Hidden)
        return;
    if (viewport) {
        edgeEffect.draw(monitor, stage::edgeViewportForWindow(*viewport, rect(target)), clip, [&](const CBox& limit) { drawPreview(window, monitor, target, limit, radius, std::nullopt, captureRounding, forceDecorations); });
        return;
    }
    const auto root = window->wlSurface()->resource();
    if (!root || target.w <= 0 || target.h <= 0)
        return;
    const CBox source{window->positionAnimation()->value(), window->sizeAnimation()->value()};
    if (source.w <= 0 || source.h <= 0)
        return;
    const bool includeDecorationBounds = setting("stage_window_decorations", 0) != 0;
    const bool decorations = includeDecorationBounds || forceDecorations;
    // Enabling desktop decorations must not rescale the already sampled content.
    const CBox footprint = includeDecorationBounds ? window->getFullWindowBoundingBox() : source;
    if (footprint.w <= 0 || footprint.h <= 0)
        return;
    const double scale = std::min(target.w / footprint.w, target.h / footprint.h);
    const CBox fitted{target.middle() - footprint.size() * scale / 2, footprint.size() * scale};
    radius = radius.clamped(source.size() * scale);
    auto& state = renderContext().m_data;
    const auto previousClip = state.clipBox;
    const auto previousWindow = state.currentWindow;
    const auto previousSurface = state.surface;
    const auto previousNearest = state.useNearestNeighbor;
    const auto previousUVTL = state.primarySurfaceUVTopLeft;
    const auto previousUVBR = state.primarySurfaceUVBottomRight;
    const auto previousTransform = surfaceTransform;
    const auto previousRendering = rendering;
    const auto previousModif = state.renderModif;
    const auto previousDecoration = drawingDecoration;
    const auto previousRadius = decorationRadius;
    const auto previousDecorationClip = decorationClip;
    Hyprutils::Utils::CScopeGuard restore{[&] {
        surfaceTransform = previousTransform;
        rendering = previousRendering;
        state.clipBox = previousClip;
        state.currentWindow = previousWindow;
        state.surface = previousSurface;
        state.useNearestNeighbor = previousNearest;
        state.primarySurfaceUVTopLeft = previousUVTL;
        state.primarySurfaceUVBottomRight = previousUVBR;
        state.renderModif = previousModif;
        drawingDecoration = previousDecoration;
        decorationRadius = previousRadius;
        decorationClip = previousDecorationClip;
    }};
    surfaceTransform = SurfaceTransform{footprint.copy().translate(-monitor->m_position), fitted.copy().translate(-monitor->m_position), scale};
    rendering = true;
    state.renderModif = {};
    const auto drawDecorations = [&](bool below) {
        if (!decorations)
            return;
        Render::SRenderModifData transform;
        const auto offset = window->m_workspace ? window->m_workspace->m_renderOffset->value() : Vector2D{};
        transform.modifs.emplace_back(Render::SRenderModifData::RMOD_TYPE_TRANSLATE,
            (monitor->m_position - footprint.pos() - offset - window->presentation().floatingOffset()) * monitor->m_scale);
        transform.modifs.emplace_back(Render::SRenderModifData::RMOD_TYPE_SCALE, static_cast<float>(scale));
        transform.modifs.emplace_back(Render::SRenderModifData::RMOD_TYPE_TRANSLATE, (fitted.pos() - monitor->m_position) * monitor->m_scale);
        state.renderModif = transform;
        state.currentWindow = window;
        drawingDecoration = true;
        decorationRadius = radius / scale;
        decorationClip = clip;
        for (const auto& decoration : window->presentation().decorations()) {
            const auto layer = decoration->getDecorationLayer();
            if (below == (layer == DECORATION_LAYER_BOTTOM || layer == DECORATION_LAYER_UNDER))
                decoration->draw(renderContext(), monitor, 1.F, window->presentation().renderPresentation());
        }
        drawingDecoration = false;
        state.renderModif = {};
    };
    drawDecorations(true);
    CSurfacePassElement::SRenderData data;
    data.pMonitor = monitor;
    data.pWindow = window;
    data.pos = source.pos();
    data.w = source.w;
    data.h = source.h;
    data.clipBox = clip;
    data.rounding = mapCornerRadii(radius, [&](float corner) {
        return corner > 0.F ? std::lround(corner * monitor->m_scale) + 1 : 0L;
    });
    data.dontRound = !radius.isRounded();
    // The capture API reports one logical radius. Use the largest corner
    // so a consumer can cover every rounded corner with that value.
    if (captureRounding)
        *captureRounding = data.rounding.max() / monitor->m_scale;
    data.roundingPower = window->presentation().roundingPower();
    data.blur = shouldBlur && shouldBlur(window.get(), window->presentation().renderPresentation());
    data.blockBlurOptimization = true;
    // Use the compositor's native surface path, including viewport/UV handling,
    // subsurfaces, buffer synchronization, and presentation/frame feedback.
    // No workspace visibility, animation, framebuffer or projection is changed.
    root->breadthfirst([&](SP<CWLSurfaceResource> surface, const Vector2D& offset, void*) {
        if (!surface->m_current.texture || surface->m_current.size.x < 1 || surface->m_current.size.y < 1)
            return;
        data.surface = surface;
        data.texture = surface->m_current.texture;
        data.localPos = offset;
        data.mainSurface = surface == root;
        Render::renderer()->draw(renderContext(), data, state.damage);
        ++data.surfaceCounter;
    }, nullptr);
    drawDecorations(false);
}

void StageController::Impl::drawFlights(Screen& screen, const PHLMONITOR& monitor) {
    if (screen.flights.empty() || screen.covered || screen.suspended)
        return;
    const auto previousClip = renderContext().m_data.clipBox;
    const double p = flightProgress(screen);
    const auto bounds = clustered(screen) ? rect(CBox{monitor->m_position,monitor->m_size}) : flightBounds(monitor);
    const CBox clip{(bounds.x - monitor->m_position.x) * monitor->m_scale,
                    (bounds.y - monitor->m_position.y) * monitor->m_scale,
                    bounds.width * monitor->m_scale, bounds.height * monitor->m_scale};
    for (auto& flight : screen.flights) {
        const auto window = flight.preview.window.lock();
        if (!window || !window->mapped() || window->isHidden() || static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED) || window->m_monitor != monitor)
            continue;
        if (!flight.dropToCard && (!swipe || &swipe->visual != &screen) && window->m_workspace == screenWorkspace(screen)) {
            flight.to = setting("stage_window_decorations", 0) ? window->getFullWindowBoundingBox() : CBox{window->positionAnimation()->value(), window->sizeAnimation()->value()};
            if (flight.toViewport)
                flight.toViewport = desktopViewport(screen);
        } else if (flight.dropToCard || (!flight.edgeTransfer && !flight.desktopDecorations && window->m_workspace!=screenWorkspace(screen))) {
            const auto card = std::ranges::find_if(screen.cards, [&](const auto& c) { return c.workspace == window->m_workspace; });
            if (card != screen.cards.end()) {
                const auto preview = std::ranges::find_if(card->previews, [&](const auto& p) { return p.window == window; });
                if (preview != card->previews.end()) {
                    flight.to = preview->target.copy().translate(Vector2D{sidebar(screen).x + screen.geometry.padding,
                        screen.base.y + screen.geometry.cardTop(std::distance(screen.cards.begin(), card), screen.scroll)});
                    if (flight.toViewport)
                        flight.toViewport = cardViewport(screen,CBox{sidebar(screen).x + screen.geometry.padding,
                            screen.base.y + screen.geometry.cardTop(std::distance(screen.cards.begin(), card), screen.scroll), screen.geometry.cardWidth, screen.geometry.cardHeight});
                }
            }
        }
        const auto [frame, viewport] = flightFrame(flight, p, monitor);
        if (flight.edgeTransfer && viewport && !stage::overviewEndpointVisible({frame, *viewport, viewport->box}))
            continue; // Do not leave a shadow visible during the hidden size change.
        const CBox drawClip = !screen.tile && flight.desktopDecorations ? CBox{0, 0, monitor->m_size.x * monitor->m_scale, monitor->m_size.y * monitor->m_scale} : clip;
        const auto radius = flight.desktopDecorations ? window->presentation().rounding() : flight.roundingAt(p);
        // Flights use the same output plane as native single-column Stage.
        // Keep the flight's own interpolated scrolling viewport, not tile or
        // sidebar scissors belonging to stationary content beneath it.
        drawPreview(window, monitor, box(frame), drawClip, radius, viewport, nullptr, flight.desktopDecorations);
    }
    renderContext().m_data.clipBox = previousClip;
}

void StageController::Impl::ensureBackground(Screen& screen, const PHLMONITOR& monitor) {
    if (!Render::renderer() || !Render::GL::gl() || !monitor)
        return;
    if (setting("stage_backdrop", 0) == 0) {
        screen.background.reset();
        screen.backgroundError.clear();
        return;
    }
    if (renderContext().m_data.pMonitor)
        return; // never render offscreen inside a live pass
    const auto size = monitor->m_transformedSize;
    // Re-render periodically so live background-layer content (dashboards)
    // stays honest in the previews; size changes force it immediately.
    if (screen.background && screen.background->isAllocated() && screen.background->m_size == size &&
        Clock::now() - screen.backgroundRendered < std::chrono::seconds(2))
        return;
    auto framebuffer = Render::renderer()->createFB("hymission stage background");
    if (!framebuffer || !framebuffer->alloc(std::max(1, static_cast<int>(std::lround(size.x))), std::max(1, static_cast<int>(std::lround(size.y))))) {
        screen.backgroundError = "framebuffer alloc failed";
        return;
    }
    framebuffer->setImageDescription(monitor->workBufferImageDescription());
    Render::GL::gl()->makeEGLCurrent();
    const auto previousBlockFeedback = renderContext().m_blockSurfaceFeedback;
    renderContext().m_blockSurfaceFeedback = true;
    const auto failure = OverviewController::renderBackgroundIntoFramebuffer(monitor, framebuffer);
    renderContext().m_blockSurfaceFeedback = previousBlockFeedback;
    if (!failure.empty()) {
        screen.backgroundError = failure;
        return;
    }
    screen.background = std::move(framebuffer);
    screen.backgroundRendered = Clock::now();
    screen.backgroundError.clear();
}

bool StageController::Impl::requestedVisibility() const {
    if (runtimeVisible)
        return *runtimeVisible;
    if (startupVisibility)
        return *startupVisibility;
    return setting("stage_enabled", 0) != 0;
}

void StageController::Impl::refreshPreviews(bool refreshVisible) {
    if (!enabled || blocked() || rendering || renderContext().m_data.pMonitor)
        return;
    for (auto& screen : screens) {
        if (screen.covered || screen.suspended || (visibility <= 0 && !visibilityGesture && !requestedVisibility()))
            continue;
        ensureBackground(screen, screen.monitor.lock());
        bool changed = false;
        for (std::size_t i = 0; i < screen.cards.size(); ++i) {
            auto& card = screen.cards[i];
            if (card.syntheticId || (!refreshVisible && !card.dirty))
                continue;
            const auto top = cardTop(screen, i);
            if (top + screen.geometry.cardHeight <= screen.geometry.paddingTop || top >= screen.base.h - screen.geometry.paddingBottom)
                continue;
            if (updatePreviews(screen, card)) {
                card.dirty = false;
                changed = true;
            }
        }
        if (changed) {
            if (!screen.flights.empty() || screen.paneTransition || (swipe && swipe->prepared && swipe->monitor == screen.monitor))
                damage(screen);
            else
                Monitor::Damage::box(sidebar(screen));
        }
    }
}

void StageController::Impl::updatePreviewLiveness() {
    std::vector<PHLWINDOWREF> visible;
    const auto add = [&](const PHLWINDOWREF& ref) {
        const auto window = ref.lock();
        if (!window || !window->mapped() || window->isHidden() || static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED))
            return;
        if (std::ranges::find(visible, ref) == visible.end()) {
            visible.push_back(ref);
            window->setSuspended(false);
        }
    };
    if (enabled && !blocked()) {
        if (swipe && swipe->prepared)
            for (const auto& flight : swipe->visual.flights)
                add(flight.preview.window);
        for (const auto& screen : screens) {
            if (screen.covered || screen.suspended || (visibility <= 0 && !visibilityGesture && !requestedVisibility()))
                continue;
            for (std::size_t i = 0; i < screen.cards.size(); ++i) {
                const auto& previews = screen.cards[i].previews;
                if (previews.empty())
                    continue;
                const auto top = cardTop(screen, i);
                if (top + screen.geometry.cardHeight <= screen.geometry.paddingTop || top >= screen.base.h - screen.geometry.paddingBottom)
                    continue;
                const auto viewport=cardDesktopViewport(screen,CBox{0,0,screen.geometry.cardWidth,screen.geometry.cardHeight});
                for (const auto& preview : previews)
                    if (!clustered(screen) || !previewFootprint(preview.window.lock(),preview.target).intersection(viewport).empty())
                        add(preview.window);
            }
            for (const auto& flight : screen.flights)
                add(flight.preview.window);
            if (screen.paneTransition)
                for (const auto& card : screen.departingCards)
                    for (const auto& preview : card.previews)
                        add(preview.window);
        }
    }
    for (const auto& ref : livePreviewWindows) {
        if (std::ranges::find(visible, ref) != visible.end())
            continue;
        if (const auto window = ref.lock())
            window->setSuspended(window->isHidden() || !window->m_workspace || !window->m_workspace->visible());
    }
    livePreviewWindows = std::move(visible);
}

bool StageController::Impl::updatePreviews(Screen& screen, Card& card) {
    return updatePreviews(screen, card, {});
}

bool StageController::Impl::updatePreviews(Screen& screen, Card& card, const Vector2D& tiledOffset) {
    card.previewsReady = false;
    const auto monitor = screen.monitor.lock();
    const auto workspace = card.workspace.lock();
    if (!monitor || !workspace || !Render::GL::gl() || !renderWindow)
        return false;
    const bool decorations = setting("stage_window_decorations", 0) != 0;
    std::vector<PHLWINDOW> windows;
    std::vector<CBox> boxes;
    std::vector<WindowInput> inputs;
    for (const auto& window : Desktop::windowState()->windows()) {
        if (!window->mapped() || window->isHidden() || window->onSpecialWorkspace() || static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED))
            continue;
        if (window->m_workspace == workspace && previewLayer(window) != stage::PreviewLayer::Hidden)
            windows.push_back(window);
    }
    // Hyprland renders tiled windows before floating windows regardless of
    // their position in the global list. Preserve order inside each layer.
    std::stable_sort(windows.begin(), windows.end(), [](const auto& a, const auto& b) { return previewLayer(a) < previewLayer(b); });
    boxes.resize(windows.size());
    for (std::size_t i = 0; i < windows.size(); ++i) {
        const auto& window = windows[i];
        const bool tileLayout=screen.tile && !window->isFloating();
        const auto box = tileLayout ? CBox{window->positionAnimation()->goal(),window->sizeAnimation()->goal()} :
            decorations ? window->getFullWindowBoundingBox() : CBox{window->positionAnimation()->value(), window->sizeAnimation()->value()};
        if (box.w <= 0 || box.h <= 0)
            continue;
        // A side change moves native tiled geometry. Hidden cards should
        // depict its destination, not bake the intermediate layout slide
        // into a thumbnail that persists until the next refresh.
        const auto offset = (smartisan && !tileLayout ? window->positionAnimation()->goal() - window->positionAnimation()->value() : Vector2D{}) +
            (window->isFloating() ? Vector2D{} : tiledOffset);
        inputs.push_back(WindowInput{.index = i, .natural = Rect{box.x + offset.x, box.y + offset.y, box.w, box.h}});
        boxes[i] = box;
    }
    // The card represents this workspace's viewport, irrespective of its
    // physical tile origin. Fit that viewport into the common monitor-aspect
    // card; using the full-output canvas leaves each tile in a different half.
    const auto area = desktop(screen);
    const auto slots = stage::arrangeWindows(inputs, screen.geometry, Rect{area.x, area.y, area.w, area.h});
    std::vector<Preview> previews;
    for (const auto& slot : slots)
        previews.push_back(Preview{windows[slot.index], CBox{slot.target.x, slot.target.y, slot.target.width, slot.target.height}, boxes[slot.index]});
    card.previews = std::move(previews);
    card.previewsReady = true;
    return true;
}

StageController::Impl::~Impl() {
    shuttingDown = true;
    enabled = false;
    restoreFittedColumns();
    clearSwipe();
    updatePreviewLiveness();
    deferred.reset();
    canvasRelease.reset();
    stopTimer(refreshTimer);
    stopTimer(motionTimer);
    listeners.clear();
    edgeEffect.reset();
    releaseHooks();
    if (Layout::mgr()) {
        for (const auto& screen : screens) {
            if (const auto monitor = screen.monitor.lock()) {
                Layout::mgr()->invalidateMonitorGeometries(monitor);
                damage(screen);
            }
        }
    }
    screens.clear();
    instance = nullptr;
}

std::string StageController::Impl::stateJson() const {
    nlohmann::json result{{"visible", requestedVisibility()}, {"visibility_progress", visibility}, {"enabled", enabled}, {"smartisan_mode", smartisan}, {"hooks_ready", hooksReady}, {"preview_renderer", "native_surfaces"},
        {"refresh_interval_ms", std::clamp(setting("stage_refresh_ms", 16), 1L, 16L)}, {"error", error},
        {"swipe_begin_count", swipeBegins}, {"swipe_update_count", swipeUpdates}, {"swipe_end_count", swipeEnds},
        {"raw_swipe_update_count", rawSwipeUpdates},
        {"scrolling_edge_blur_hook", blurFramebufferHook != nullptr}, {"scrolling_edge_error", edgeEffect.error()},
        {"drag_hover_active", dragHover.has_value()},
        {"thumbnail_drag_active", !!thumbnailDrag},
        {"tile_transfer_active",tileDragPending},{"tile_transfer_candidate",tileDragCandidate},{"reorder_armed",reorderArmed},
        {"last_drop_trace", dropTrace},
        {"captureVersion", 1}, {"captureWindows", nlohmann::json::array()},
        {"screens", nlohmann::json::array()}};
    const auto& effect=edgeEffect.metrics();
    result["render_metrics"]={{"sync_calls",syncCalls},{"draw_calls",drawCalls},{"preview_draws",previewDraws},{"preview_culled",previewCulled},
        {"nested_captures",nestedCaptures},{"draw_ns",drawNanos},{"draw_max_ns",drawMaxNanos},
        {"effect_calls",effect.calls},{"effect_soft_calls",effect.softCalls},{"effect_alias_calls",effect.aliasCalls},{"effect_soft_pixels",effect.softPixels}};
    for (const auto& screen : screens) {
        const auto monitor = screen.monitor.lock();
        if (!monitor)
            continue;
        const auto& rendered = swipe && swipe->prepared && swipe->monitor == monitor && swipe->tile==screen.tile ? swipe->visual : screen;
        if (enabled && !blocked() && !renderBlocked(monitor) && !rendered.covered && !rendered.suspended &&
            !monitor->m_activeSpecialWorkspace && rendered.shown > 0) {
            const auto geometryJson = [](const CBox& r) {
                return nlohmann::json{{"x", r.x}, {"y", r.y}, {"width", r.w}, {"height", r.h}};
            };
            for (const auto& preview : rendered.capturePreviews) {
                const auto window = preview.window.lock();
                if (!window || !window->mapped() || window->isHidden() || static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED) ||
                    previewLayer(window) == stage::PreviewLayer::Hidden)
                    continue;
                result["captureWindows"].push_back({{"address", std::format("0x{:x}", reinterpret_cast<uintptr_t>(window.get()))},
                    {"selectionGeometry", geometryJson(preview.selection)}, {"selectionClipGeometry", geometryJson(preview.clip)}, {"selectionRounding", preview.rounding}});
            }
        }
        const auto serializeCards = [&](const Screen& scene) {
            nlohmann::json cards = nlohmann::json::array();
            for (const auto& card : scene.cards) {
                if (const auto workspace = card.workspace.lock())
                {
                    const size_t index=&card-scene.cards.data();
                    const auto band=sidebar(scene);
                    const CBox frame{band.x+scene.geometry.padding,scene.base.y+cardTop(scene,index),scene.geometry.cardWidth,scene.geometry.cardHeight};
                    nlohmann::json previews=nlohmann::json::array();
                    for (const auto& preview:card.previews) if (auto window=preview.window.lock()) {
                        const auto b=preview.target.copy().translate(frame.pos());
                        previews.push_back({{"address",std::format("0x{:x}",reinterpret_cast<uintptr_t>(window.get()))},{"x",b.x},{"y",b.y},{"width",b.w},{"height",b.h}});
                    }
                    cards.push_back({{"workspace",workspaceKey(workspace)},{"name",workspace->displayName()},{"previews_ready",card.previewsReady},{"shift",card.shift},
                        {"x",frame.x},{"y",frame.y},{"width",frame.w},{"height",frame.h},{"windows",previews}});
                }
                else if (card.syntheticId > 0)
                    cards.push_back({{"workspace", card.syntheticId}, {"name", "empty:" + std::to_string(card.syntheticId)}, {"synthetic", true},
                        {"previews_ready", true}});
            }
            return cards;
        };
        const auto cards = serializeCards(screen);
        const auto prepared = std::ranges::find_if(overviewExitScreens, [&](const auto& candidate) { return candidate.monitor == monitor; });
        const auto owner = stage::overviewRenderOwner(overviewPhaseFor(monitor), prepared != overviewExitScreens.end());
        nlohmann::json preparedCards = nlohmann::json::array();
        if (prepared != overviewExitScreens.end())
            for (const auto& card : prepared->cards)
                preparedCards.push_back(cardID(card));
        nlohmann::json flights=nlohmann::json::array();
        const auto geometryJson=[](const CBox& b) { return nlohmann::json{{"x",b.x},{"y",b.y},{"width",b.w},{"height",b.h}}; };
        // One IPC snapshot must not mix per-flight geometry with a later clock
        // sample, especially when capture or a busy machine delays this loop.
        const double sampledFlightProgress=flightProgress(rendered);
        for (const auto& flight:rendered.flights) if (auto window=flight.preview.window.lock()) {
            const auto sample=flightFrame(flight,sampledFlightProgress,monitor);
            flights.push_back({{"workspace",workspaceKey(window->m_workspace)},{"from",geometryJson(flight.from)},{"to",geometryJson(flight.to)},{"frame",geometryJson(box(sample.first))},
                {"viewport",sample.second ? geometryJson(box(sample.second->box)) : nlohmann::json(nullptr)},
                {"viewport_edges",sample.second ? nlohmann::json{sample.second->left,sample.second->right,sample.second->top,sample.second->bottom} : nlohmann::json(nullptr)}});
        }
        result["screens"].push_back({{"monitor", monitor->m_name},{"tile_id",screen.tile},{"active_workspace",screen.active},{"base",{{"x",screen.base.x},{"y",screen.base.y},{"width",screen.base.w},{"height",screen.base.h}}}, {"card_width", screen.geometry.cardWidth}, {"card_height", screen.geometry.cardHeight},
                                     {"overview_render_owner", owner == stage::OverviewRenderOwner::Overview ? "overview" :
                                         owner == stage::OverviewRenderOwner::PreparedStage ? "prepared_stage" : "stage"},
                                     {"prepared_active_workspace", prepared != overviewExitScreens.end() ? prepared->active : WORKSPACE_INVALID},
                                     {"prepared_cards", preparedCards},
                                     {"preview_render_fps", Clock::now() - rendered.lastFrame < std::chrono::seconds(1) ? rendered.previewRenderFPS : 0},
                                     {"background_ready", !!(screen.background && screen.background->isAllocated())},
                                     {"background_error", screen.backgroundError},
                                     {"sidebar_side", screen.right ? "right" : "left"}, {"sidebar_transition", screen.paneTransition},
                                     {"swipe_active", swipe && swipe->monitor == monitor && swipe->tile==screen.tile},
                                     {"reorder_source", screen.reorderTo && screen.reorderHover ? nlohmann::json(*screen.reorderHover) : nlohmann::json()},
                                     {"reorder_target", screen.reorderTo ? nlohmann::json(*screen.reorderTo) : nlohmann::json()},
                                     {"swipe_progress", swipe && swipe->monitor == monitor && swipe->tile==screen.tile ? swipe->progress : 0},
                                     {"flights",flights},{"transition_windows", rendered.flights.size()}, {"transition_progress", rendered.flights.empty() ? 1.0 : sampledFlightProgress},
                                     {"sidebar",{{"x",sidebar(screen).x},{"y",sidebar(screen).y},{"width",sidebar(screen).w},{"height",sidebar(screen).h}}},{"desktop_geometry",{{"x",desktop(screen).x},{"y",desktop(screen).y},{"width",desktop(screen).w},{"height",desktop(screen).h}}},{"desktop_width", desktop(screen).w}, {"desktop_height", desktop(screen).h}, {"reservation", screen.geometry.reservation},
                                     {"scroll", screen.scroll}, {"max_scroll", screen.geometry.maxScroll}, {"covered", screen.covered}, {"suspended", screen.suspended},
                                     {"cards", cards}, {"presentation_cards", &rendered == &screen ? cards : serializeCards(rendered)}});
    }
    return dumpStateJson(result) + "\n";
}

StageController::StageController(HANDLE handle, std::function<bool()> suspended,
                                 std::function<stage::OverviewPhase(const PHLMONITOR&)> phase,
                                 std::function<std::optional<stage::EdgeFrame>(const PHLWINDOW&, const PHLMONITOR&)> frame, std::function<std::optional<double>(const PHLMONITOR&)> slide, std::function<bool()> suppressInput) :
    m_impl(std::make_unique<Impl>(handle, std::move(suspended), std::move(phase), std::move(frame), std::move(slide), std::move(suppressInput))) {}
StageController::~StageController() = default;
void StageController::Impl::applyVisibility(double progress) {
    visibility = std::clamp(progress, 0.0, 1.0);
    if (visibility == 0)
        restoreFittedColumns();
    for (auto& screen : screens) {
        screen.flights.clear();
        screen.paneTransition = false;
        screen.departingCards.clear();
    }
    // Every column already observes the same visibility. Recompute each
    // physical output once, rather than repeating the whole layout per tile.
    for (const auto& monitor:State::monitorState()->monitors()) {
        if (std::ranges::none_of(screens,[&](const auto& screen) { return screen.monitor==monitor; }))
            continue;
        Layout::mgr()->invalidateMonitorGeometries(monitor);
        // Finger progress owns this motion; native animations must not lag.
        for (const auto& window:Desktop::windowState()->windows()) {
            if (window->m_monitor==monitor && window->mapped() && !window->isFloating() && !static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED)) {
                window->positionAnimation()->warp();
                window->sizeAnimation()->warp();
            }
        }
        if (Render::renderer()) Monitor::Damage::monitor(monitor);
    }
    request();
}

void StageController::Impl::settleVisibility(bool visible) {
    visibilityGesture = false;
    visibilityFrom = visibility;
    visibilityTarget = visible ? 1 : 0;
    visibilityStart = Clock::now();
    armMotion();
}

bool StageController::toggleVisibility() {
    return setVisibility(!m_impl->requestedVisibility());
}

bool StageController::setVisibility(bool visible) {
    auto& self = *m_impl;
    if (!visible) cancelTileTransfer();
    if (self.blocked() || self.swipe || self.visibilityGesture)
        return false;
    const bool previous = self.requestedVisibility();
    self.runtimeVisible = visible;
    if (previous == visible && !visible)
        return true;
    self.sync();
    if (!self.enabled)
        return false;
    // Repeated requests must not restart an in-flight visibility animation.
    if (previous != visible)
        self.settleVisibility(visible);
    return true;
}

std::optional<Rect> StageController::holdRegion(const std::string& name) const {
    const auto& self = *m_impl;
    if (!self.enabled || self.blocked() || !self.requestedVisibility())
        return std::nullopt;
    for (const auto& screen : self.screens) {
        auto monitor = screen.monitor.lock();
        if (!monitor || monitor->m_name != name || screen.covered || screen.suspended ||
            self.renderBlocked(monitor) || monitor->m_activeSpecialWorkspace)
            continue;
        if (self.clustered(screen)) {
            auto region=self.sidebar(screen);
            for (const auto& column:self.screens) if (column.monitor==monitor) {
                const auto band=self.sidebar(column);
                region.w=std::max(region.x+region.w,band.x+band.w)-region.x;
            }
            return rect(region);
        }
        // Target geometry remains stable through the zero-progress opening frame.
        const auto region = stage::holdStrip({monitor->m_position.x, monitor->m_position.y,
                                             monitor->m_size.x, monitor->m_size.y},
                                            rect(screen.base), screen.geometry.reservation, screen.right);
        if (region.width <= 0 || region.height <= 0)
            return std::nullopt;
        return region;
    }
    return std::nullopt;
}

bool StageController::beginVisibilityGesture() {
    if (sessionLocked())
        return false;

    auto* self = Impl::instance;
    if (!self || self->blocked() || self->swipe || self->visibilityGesture)
        return false;
    self->visibilityGesture = true;
    self->sync();
    if (!self->enabled) {
        self->visibilityGesture = false;
        return false;
    }
    self->visibilityFrom = self->visibility;
    self->visibilityDelta = 0;
    return true;
}

void StageController::updateVisibilityGesture(double delta) {
    if (sessionLocked())
        return;

    auto* self = Impl::instance;
    if (!self || !self->visibilityGesture)
        return;
    if (self->blocked()) {
        endVisibilityGesture(true);
        return;
    }
    self->visibilityDelta += delta;
    const double distance = std::max(1.0, numberSetting("gestures:workspace_swipe_distance", 300));
    self->applyVisibility(stage::visibilityGestureProgress(self->visibilityFrom, self->visibilityDelta, distance));
}

void StageController::endVisibilityGesture(bool cancelled) {
    if (sessionLocked())
        return;

    auto* self = Impl::instance;
    if (!self || !self->visibilityGesture)
        return;
    if (!cancelled)
        self->runtimeVisible = self->visibility >= 0.5;
    self->settleVisibility(self->requestedVisibility());
}

void StageController::initialize() { m_impl->initialize(); }
void StageController::handleTilesChange() {
    m_impl->request();
    // Tile activation must prepare Stage's flights before its first rendered frame.
    if (m_impl->enabled && !m_impl->blocked() && !m_impl->syncing) m_impl->sync();
}
void StageController::renderInViewport(const PHLMONITOR& monitor, const stage::EdgeViewport& viewport, const Rect& clip, const std::function<void()>& render) {
    if (auto* self = Impl::instance)
        self->captureWindowPasses(Render::renderer().get(), monitor, viewport, render, clip);
    else
        render();
}
bool StageController::ensureEdgeService() { return Impl::instance && Impl::instance->ensureEdgeHook(); }
std::optional<Rect> StageController::nativeDesktop(const PHLWORKSPACE& workspace) {
    auto* self=Impl::instance;
    if (!self || !self->enabled || self->blocked()) return {};
    auto* screen=self->screenForWorkspace(workspace);
    if (!screen || screen->covered || screen->suspended || !screen->geometry.enabled()) return {};
    return rect(self->desktop(*screen));
}
std::optional<CBox> StageController::tilePresentation(const PHLMONITOR& monitor,const CBox& area) {
    auto* self=Impl::instance;
    if (!self || !monitor || !self->enabled || self->visibility<=0 || self->blocked()) return {};
    const auto screen=std::ranges::find_if(self->screens,[&](const auto& candidate) { return candidate.monitor==monitor && candidate.geometry.enabled(); });
    if (screen==self->screens.end() || !self->clustered(*screen)) return {};
    return box(stage::scaleDesktopRect(rect(area),rect(baseArea(monitor)),self->desktopReservation(*screen),self->visibility));
}
std::optional<stage::EdgeFrame> StageController::overviewPresentation(const PHLWINDOW& window,const PHLMONITOR& monitor) {
    auto* self=Impl::instance;
    return self && self->overviewFrame ? self->overviewFrame(window,monitor):std::nullopt;
}
std::string StageController::stateJson() const { return m_impl->stateJson(); }

std::optional<stage::OverviewEndpoint> StageController::Impl::cardEndpoint(const Screen& screen, const PHLWINDOW& window, bool settled) const {
    const auto monitor = screen.monitor.lock();
    if (!monitor || !window)
        return std::nullopt;
    double offset = 0;
    if (!settled && screen.paneTransition) {
        const double elapsed = std::chrono::duration<double, std::milli>(Clock::now() - screen.paneStart).count();
        const double t = swipe && &swipe->visual == &screen ? swipe->progress :
            screen.paneDuration > 0 ? std::clamp(elapsed / screen.paneDuration, 0.0, 1.0) : 1;
        const double travel = screen.right ? monitor->m_position.x + monitor->m_size.x - (screen.base.x + screen.base.w) + screen.geometry.bandWidth :
            screen.base.x - monitor->m_position.x + screen.geometry.bandWidth;
        offset = (screen.right ? 1 : -1) * travel * (1 - stage::transitionProgress(t, 1));
    } else if (!settled)
        offset = (screen.right ? 1 : -1) * (1 - screen.shown * visibility) * screen.geometry.bandWidth;
    const auto area = sidebar(screen);
    const CBox output{monitor->m_position,monitor->m_size};
    const CBox strip{area.x + offset, area.y + screen.geometry.paddingTop, area.w,
                     area.h - screen.geometry.paddingTop - screen.geometry.paddingBottom};
    for (std::size_t i = 0; i < screen.cards.size(); ++i) {
        const auto& card = screen.cards[i];
        if (card.workspace != window->m_workspace || !card.previewsReady)
            continue;
        const CBox cardBox{area.x + screen.geometry.padding + offset,
            screen.base.y + (settled ? screen.geometry.cardTop(i, screen.scroll) : cardTop(screen, i)),
            screen.geometry.cardWidth, screen.geometry.cardHeight};
        for (const auto& preview : card.previews) {
            if (preview.window != window)
                continue;
            const Rect target = rect(preview.target.copy().translate(cardBox.pos()));
            const auto workspaceViewport=cardDesktopViewport(screen,cardBox);
            auto viewport = (window->isFloating() || scrollingTiled(window)) ? stage::edgeViewportForWindow(cardViewport(workspaceViewport), target) :
                stage::edgeViewport(rect(workspaceViewport), 0, 0);
            if (screen.right ? viewport.right > 0 : viewport.left > 0) {
                viewport.fixedOuterEdge = screen.right ? stage::FixedOuterEdge::Right : stage::FixedOuterEdge::Left;
                viewport.fixedOuterX = screen.right ? workspaceViewport.x + workspaceViewport.w : workspaceViewport.x;
            }
            const CBox clip = workspaceViewport.intersection(strip).intersection(output);
            return stage::OverviewEndpoint{target, viewport, previewLayer(window) == stage::PreviewLayer::Hidden ? Rect{} : rect(clip)};
        }
    }
    return std::nullopt;
}

static std::optional<stage::OverviewEndpoint> nativeOverviewEndpoint(const PHLWINDOW& window, std::optional<Rect> frame = {}) {
    if (!window || !window->mapped() || !scrollingTiled(window) || !window->m_workspace || window->onSpecialWorkspace() ||
        static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED)) return {};
    const auto mon=window->m_monitor.lock();
    if (!mon) return {};
    auto* tiles=TilesController::get();
    const auto view=tiles?tiles->view(window->m_workspace):std::nullopt;
    if (!view && mon->m_activeWorkspace!=window->m_workspace) return {};
    const auto bounds=view?view->allocation:CBox{mon->m_position,mon->m_size};
    const auto target=frame.value_or(rect(CBox{window->positionAnimation()->value()+window->m_workspace->m_renderOffset->value(),window->sizeAnimation()->value()}));
    auto edge=stage::edgeViewportForWindow(stage::edgeViewport(rect(bounds),setting("stage_scrolling_desktop_edge_width",32),setting("stage_scrolling_desktop_edge_width",32)),target);
    edge.revealDecorations=true;
    return stage::OverviewEndpoint{target,edge,rect(bounds)};
}

std::optional<stage::OverviewEndpoint> StageController::overviewOrigin(const PHLWINDOW& window) {
    auto* self = Impl::instance;
    if (self && !self->enabled) return nativeOverviewEndpoint(window);
    if (!self || !self->enabled || self->visibility <= 0 || self->blocked() || !window || static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED))
        return std::nullopt;
    const auto monitor = window->m_monitor.lock();
    auto* screen = TilesController::get() && TilesController::get()->available()?self->screenForWorkspace(window->m_workspace):self->visualScreenFor(monitor);
    if (!monitor || !screen || (!screen->geometry.enabled() && !self->clustered(*screen)) || screen->covered || screen->suspended)
        return std::nullopt;
    const Rect output = rect(CBox{monitor->m_position,monitor->m_size});
    if (self->dragHover && self->dragHover->window == window) {
        const auto frame = self->dragHoverFrame();
        return stage::OverviewEndpoint{frame.window, frame.viewport, rect(box(frame.viewport.box).intersection(box(output)))};
    }
    for (const auto& flight : screen->flights) {
        if (flight.preview.window != window || (flight.previewOnly && window->m_workspace == self->screenWorkspace(*screen)))
            continue; // Overview starts from the real visible desktop, not its returning card copy.
        const auto [frame, viewport] = self->flightFrame(flight, self->flightProgress(*screen), monitor);
        const auto edge = viewport ? stage::edgeViewportForWindow(*viewport, frame) : stage::edgeViewport(output, 0, 0);
        return stage::OverviewEndpoint{frame, edge, rect(box(edge.box).intersection(box(output)))};
    }
    if (window->m_workspace == self->screenWorkspace(*screen)) {
        if (!scrollingTiled(window))
            return std::nullopt;
        const Rect frame = rect(CBox{window->positionAnimation()->value() + window->m_workspace->m_renderOffset->value(), window->sizeAnimation()->value()});
        auto viewport=stage::desktopShadowViewport(self->desktopViewport(*screen),output);
        if (self->clustered(*screen)) viewport.right=viewport.left=setting("stage_scrolling_desktop_edge_width",32)*self->visibility;
        auto edge = stage::edgeViewportForWindow(viewport, frame);
        edge.revealDecorations=true;
        return stage::OverviewEndpoint{frame, edge, rect(box(edge.box).intersection(box(output)))};
    }
    return self->cardEndpoint(*screen, window, false);
}

void StageController::prepareOverviewExit(const std::vector<PHLMONITOR>& monitors, const PHLWORKSPACE& activeWorkspace) {
    auto* self = Impl::instance;
    if (!self)
        return;
    self->overviewExitScreens.clear();
    if (!self->enabled || self->visibility <= 0)
        return;
    for (const auto& scene:self->screens) {
        const auto monitor=scene.monitor.lock();
        if (std::ranges::find(monitors,monitor)==monitors.end()) continue;
        const auto* source=&scene;
        if (!monitor || !source || (!source->geometry.enabled() && !self->clustered(*source)))
            continue;
        const auto target = activeWorkspace && activeWorkspace->m_monitor == monitor && (!source->tile || TilesController::get()->preferredTile(activeWorkspace,monitor)==source->tile) ? activeWorkspace : self->screenWorkspace(*source);
        if (!target || (target->type() == Workspace::eWorkspaceType::SPECIAL))
            continue;

        // One settled scene supplies every exit endpoint and the first Stage
        // frame. Never expose the live list while it still describes the old
        // active workspace or has outstanding card-shift animations.
        Impl::Screen destination = *source;
        destination.workspace=target;
        destination.active = workspaceKey(target);
        destination.cards = self->cardsForWorkspace(monitor, target);
        const auto settings=self->settingsForSide(destination.right);
        if (self->clustered(destination)) {
            destination.right=false;
            destination.geometry=stage::tileLayout(baseArea(monitor).w,destination.base.h,destination.base.w,
                TilesController::get()->views(monitor).size(),destination.cards.size(),self->referenceCardCount(monitor,activeWorkspace),settings);
        } else {
            destination.geometry=stage::layout(destination.base.w,destination.base.h,destination.cards.size(),
                settings,std::nullopt,destination.tile?destination.base.w:monitor->m_size.x);
        }
        destination.scroll = destination.geometry.clampScroll(source->scroll);
        destination.flights.clear();
        destination.departingCards.clear();
        destination.paneTransition = false;
        destination.hovered.reset();
        destination.reorderHover.reset();
        destination.reorderTo.reset();
        destination.suspended = false;
        const auto mode = Fullscreen::controller()->getFullscreenModes(target).internal;
        destination.covered = mode == Fullscreen::FSMODE_FULLSCREEN || (self->maximizeCover && mode == Fullscreen::FSMODE_MAXIMIZED);
        destination.shown = destination.covered || monitor->m_activeSpecialWorkspace ? 0 : 1;
        destination.slideFrom = destination.shown;
        for (auto& card : destination.cards) {
            if (card.workspace.lock())
                self->updatePreviews(destination, card);
        }
        self->overviewExitScreens.push_back(std::move(destination));
    }
}

std::optional<stage::OverviewEndpoint> StageController::overviewDestination(const PHLWINDOW& window, const PHLWORKSPACE& activeWorkspace, const Rect& desktopWindow) {
    auto* self = Impl::instance;
    if (self && !self->enabled) return nativeOverviewEndpoint(window,desktopWindow);
    if (!self || !self->enabled || !window || !window->mapped() || static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED) || !window->m_workspace || window->onSpecialWorkspace())
        return std::nullopt;
    const auto monitor = window->m_workspace->m_monitor.lock();
    const auto* destination = self->preparedOverviewScreen(monitor,TilesController::get() && TilesController::get()->available()?TilesController::get()->preferredTile(window->m_workspace,monitor):0);
    if (!monitor || !destination || destination->shown <= 0 || (!destination->geometry.enabled() && !self->clustered(*destination)))
        return std::nullopt;
    const auto target = destination->tile?self->screenWorkspace(*destination):
        activeWorkspace && activeWorkspace->m_monitor==monitor?activeWorkspace:monitor->m_activeWorkspace;
    if (!target || destination->active != workspaceKey(target))
        return std::nullopt;
    if (window->m_workspace == target) {
        if (!scrollingTiled(window))
            return std::nullopt;
        const Rect output = rect(CBox{monitor->m_position,monitor->m_size});
        auto viewport=stage::desktopShadowViewport(self->desktopViewport(*destination),output);
        if (self->clustered(*destination)) viewport.right=viewport.left=setting("stage_scrolling_desktop_edge_width",32)*self->visibility;
        auto edge = stage::edgeViewportForWindow(viewport, desktopWindow);
        edge.revealDecorations=true;
        return stage::OverviewEndpoint{desktopWindow, edge, rect(box(edge.box).intersection(box(output)))};
    }
    return self->cardEndpoint(*destination, window, true);
}

void StageController::finishOverview() {
    if (sessionLocked())
        return;

    auto* self = Impl::instance;
    if (!self)
        return;
    // Called from deferred overview teardown, outside rendering, after final
    // focus/fullscreen restoration. Publish current cards before another frame
    // can render; an idle refresh would leave one frame of the old workspace.
    self->finishingOverview = true;
    for (auto& screen : self->screens) {
        const auto monitor = screen.monitor.lock();
        const auto* prepared = self->preparedOverviewScreen(monitor,screen.tile);
        if (prepared && monitor && self->screenWorkspace(screen) && prepared->active == workspaceKey(self->screenWorkspace(screen))) {
            screen.cards = prepared->cards;
            screen.scroll = prepared->scroll;
        }
        screen.flights.clear();
        screen.departingCards.clear();
        screen.paneTransition = false;
        for (auto& card : screen.cards)
            card.shift = 0;
    }
    self->forceRefresh = true;
    self->sync();
    self->finishingOverview = false;
    self->overviewExitScreens.clear();
}

std::optional<bool> StageController::beginWorkspaceSwipe(void* gesture, PHLMONITOR monitor, bool (*original)(void*, PHLMONITOR)) {
    if (sessionLocked())
        return std::nullopt;

    auto* self = Impl::instance;
    if (!self || !original || !monitor || !self->ownsTransition(monitor->m_activeWorkspace, true))
        return std::nullopt;
    self->swipeBeginOriginal = reinterpret_cast<Impl::SwipeBeginFn>(original);
    return Impl::swipeBeginThunk(static_cast<Input::CUnifiedWorkspaceSwipeGesture*>(gesture), monitor);
}

bool StageController::updateWorkspaceSwipe(void* gesture, double delta) {
    if (sessionLocked())
        return false;

    auto* self = Impl::instance;
    if (!self || !self->swipe || self->swipe->native != gesture)
        return false;
    self->updateSwipe(delta);
    return true;
}

bool StageController::endWorkspaceSwipe(void* gesture) {
    if (sessionLocked())
        return false;

    auto* self = Impl::instance;
    if (!self || !self->swipe || self->swipe->native != gesture)
        return false;
    ++self->swipeEnds;
    self->endSwipe();
    return true;
}

bool StageController::beginTrackpadWorkspaceSwipe() {
    if (sessionLocked())
        return false;

    auto* self = Impl::instance;
    auto* native = Input::workspaceSwipe().get();
    if (!self || !native || (native->isGestureInProgress() && !self->swipe))
        return false;
    const auto monitor = Desktop::focusState()->monitor();
    if (!monitor || !self->ownsTransition(monitor->m_activeWorkspace, true))
        return false;
    // The monitored overload initializes session IDs, listeners and fullscreen
    // layer state. Its overview hook hands Stage the original native function.
    return native->begin(monitor);
}

void StageController::updateTrackpadWorkspaceSwipe(double delta) {
    if (sessionLocked())
        return;

    auto* self = Impl::instance;
    if (!self || !self->swipe || self->swipe->released)
        return;
    const double signedDelta = numberSetting("gestures:workspace_swipe_invert", 1) ? -delta : delta;
    self->updateSwipe(self->swipe->native->m_delta + signedDelta);
}

void StageController::endTrackpadWorkspaceSwipe(bool cancelled) {
    if (sessionLocked())
        return;

    auto* self = Impl::instance;
    if (!self || !self->swipe)
        return;
    self->swipe->cancelled = cancelled;
    endWorkspaceSwipe(self->swipe->native);
}

void StageController::rememberCanvasScroll(const PHLWORKSPACE& workspace, double offset) {
    auto* self = Impl::instance;
    if (!self || !self->enabled || !workspace || workspace->visible())
        return;
    std::erase_if(self->canvasScrolls, [&](const auto& saved) { return !saved.workspace || saved.workspace == workspace; });
    self->canvasScrolls.push_back({workspace, offset, false});
}

void StageController::Impl::restoreCanvasScroll(const PHLWORKSPACE& workspace) {
    if (sessionLocked())
        return;

    if (!enabled || !scrollingWorkspace(workspace))
        return;
    const auto saved = std::ranges::find_if(canvasScrolls, [&](const auto& entry) {
        return entry.activating && entry.workspace == workspace;
    });
    if (saved == canvasScrolls.end())
        return;
    auto* scrolling = dynamic_cast<Layout::Tiled::CScrollingAlgorithm*>(workspace->space()->algorithm()->tiledAlgo().get());
    if (!scrolling || !scrolling->m_scrollingData || !scrolling->m_scrollingData->controller)
        return;
    auto& data = scrolling->m_scrollingData;
    const auto area = scrolling->usableArea();
    auto* controller = data->controller.get();
    const double extent = controller->calculateMaxExtent(area, numberSetting("scrolling:fullscreen_on_one_column", 1) != 0);
    const double viewport = controller->isPrimaryHorizontal() ? area.w : area.h;
    const double offset = std::clamp(saved->offset, 0.0, std::max(0.0, extent - viewport));
    data->controller->setOffset(offset);
    data->recalculate(true);
}

void StageController::Impl::beginCanvasActivation(const PHLWORKSPACE& workspace) {
    if (sessionLocked())
        return;

    if (!enabled || blocked() || !workspace || !EventLoop::mgr())
        return;
    const auto saved = std::ranges::find_if(canvasScrolls, [&](const auto& entry) { return entry.workspace == workspace; });
    if (saved == canvasScrolls.end())
        return;
    saved->activating = true;
    restoreCanvasScroll(workspace);
    // Native activation restores the last focused window. Choose a window in
    // the newly scrolled viewport, without focusing the hidden workspace now.
    if (scrollingWorkspace(workspace)) {
        auto* scrolling = dynamic_cast<Layout::Tiled::CScrollingAlgorithm*>(workspace->space()->algorithm()->tiledAlgo().get());
        const auto column = scrolling ? scrolling->getColumnAtViewportCenter() : nullptr;
        if (column) {
            for (const auto& entry : column->targetDatas) {
                const auto target = entry->target.lock();
                const auto window = target ? target->window() : PHLWINDOW{};
                if (window && window->mapped() && !window->isHidden() && window->m_workspace == workspace) {
                    workspace->rememberFocusedWindow(window);
                    break;
                }
            }
        }
    }
    if (canvasRelease)
        return;
    // Keep the guard through the card click's post-activation focus, then
    // release it. Subsequent deliberate navigation must own the camera again.
    canvasRelease = IdleTask::later([this] {
        canvasRelease.reset();
        for (const auto& entry : canvasScrolls)
            if (entry.activating)
                restoreCanvasScroll(entry.workspace.lock());
        std::erase_if(canvasScrolls, [](const auto& entry) { return entry.activating || !entry.workspace; });
        request();
    });
}

std::optional<PHLWORKSPACE> StageController::hoveredScrollWorkspace() {
    auto* self = Impl::instance;
    if (!self || !self->enabled || self->blocked() || !Input::mgr() ||
        (self->inputSuppressed && self->inputSuppressed()))
        return std::nullopt;
    const auto [screen, index] = self->hit(Input::mgr()->getMouseCoordsInternal());
    if (!screen)
        return std::nullopt;
    return index ? screen->cards[*index].workspace.lock() : PHLWORKSPACE{};
}

bool StageController::renderingPreview() {
    return Impl::instance && Impl::instance->rendering && Impl::instance->surfaceTransform.has_value();
}

void StageController::withWindowRounding(const PHLWINDOW& window, Math::SCornerRadii radius, const std::function<void()>& draw) {
    auto* self = Impl::instance;
    if (!self || !self->hooksReady) {
        draw();
        return;
    }
    const auto savedWindow = self->roundingWindow;
    const auto savedRadius = self->roundingOverride;
    Hyprutils::Utils::CScopeGuard restore{[&] {
        self->roundingWindow = savedWindow;
        self->roundingOverride = savedRadius;
    }};
    self->roundingWindow = window;
    self->roundingOverride = radius;
    draw();
}

CBox StageController::transformPreviewBox(CBox box) {
    if (renderingPreview()) {
        const auto& transform = *Impl::instance->surfaceTransform;
        box.translate(-transform.source.pos()).scale(transform.scale).translate(transform.target.pos());
    }
    return box;
}

void StageController::setOverviewRendering(bool active) {
    if (Impl::overviewRendering == active)
        return;
    Impl::overviewRendering = active;
    auto* self = Impl::instance;
    // Overview's tape reveal also needs the shared native window layer while
    // Stage is disabled. Install only that renderer hook, not Stage input or
    // layout hooks, and reuse it if Stage is enabled later.
    if (self && active && !self->ensureOverviewRenderHook())
        LOG(Log::ERR,"[hymission] overview edge renderer hook unavailable");
    if (!self || !self->hooksReady)
        return;
    for (auto* hook : {self->surfaceBoxHook, self->surfaceVisibleHook, self->surfaceUVHook}) {
        if (active) {
            if (hook)
                hook->unhook();
        } else if (!hook || !hook->hook()) {
            self->error = "stage disabled: native surface hook reattach failed after overview";
            self->hookFailure = true;
            self->releaseHooks();
            self->request();
            break;
        }
    }
}

void StageController::cancelTileTransfer() {
    auto* self=Impl::instance;
    if (!self || (!self->tileDragPending && !self->tileDragCandidate && !self->legacyTileOwner)) return;
    if (auto* tiles=TilesController::get()) { tiles->finishTransfer(false); tiles->release(TilesController::Owner::StageDrag); }
    self->legacyTileOwner=false;
    self->tileDragPending=false;
    self->tileDragCandidate=false; self->tileDragMembers.clear();
    self->tileDragWorkspace.reset(); self->tileDragClicked.reset(); self->tileDragMonitor.reset();
    self->pressed.reset(); self->pressedSyntheticId=0; self->reorderArmed=false; self->clearReorderPreview();
    self->thumbnailDrag.reset(); self->clearDragHover();
    // Retain the consumed press until its release, including while overview owns input.
    self->request();
}

} // namespace hymission
