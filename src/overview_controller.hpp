#pragma once

#include "hook_broker.hpp"
#include "idle_task.hpp"

#include "workspace_key.hpp"
#include <hyprland/src/desktop/view/window/WindowPresentation.hpp>
#include <hyprland/src/actions/Actions.hpp>
#include "search_child_process.hpp"
#include "search_focus.hpp"
#include "deferred_snapshot.hpp"
#include <hyprland/src/config/shared/complex/ComplexDataTypes.hpp>

#include <array>
#include <chrono>
#include <cstdint>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <sys/types.h>

#include <hyprland/src/SharedDefs.hpp>
#include <hyprland/src/desktop/DesktopTypes.hpp>
#include <hyprland/src/desktop/view/Group.hpp>
#include <hyprland/src/devices/IKeyboard.hpp>
#include <hyprland/src/devices/IPointer.hpp>
#include <hyprland/src/devices/ITouch.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/helpers/AnimatedVariable.hpp>
#include <hyprland/src/helpers/signal/Signal.hpp>
#include <hyprland/src/helpers/time/Time.hpp>
#include <hyprland/src/layout/algorithm/Algorithm.hpp>
#include <hyprland/src/layout/algorithm/TiledAlgorithm.hpp>
#include <hyprland/src/layout/space/Space.hpp>
#include <hyprland/src/layout/supplementary/WorkspaceAlgoMatcher.hpp>
#include <hyprland/src/fullscreen/FullscreenController.hpp>
#include <hyprland/src/input/trackpad/GestureTypes.hpp>
#include <hyprland/src/input/trackpad/gestures/ITrackpadGesture.hpp>
#include <hyprland/src/plugins/HookSystem.hpp>
#include <hyprland/src/plugins/PluginAPI.hpp>
#include <hyprland/src/render/Framebuffer.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/render/pass/SurfacePassElement.hpp>

#include "mission_layout.hpp"
#include "overview_layout_session.hpp"
#include "overview_logic.hpp"
#include "stage_logic.hpp"

namespace EventLoop {
    class CEventLoopTimer;
}
namespace Render::GL {
    class CHyprGLRenderer;
}
struct wl_event_source;

namespace hymission {

using Fullscreen::eFullscreenMode;
using Fullscreen::FSMODE_NONE;

class OverviewOverlayPassElement;

class OverviewController {
  public:
    enum class WindowSetChangeKind {
        General,
        Open,
        MoveToWorkspace,
    };

    enum class ScopeOverride {
        Default,
        OnlyCurrentWorkspace,
        ForceAll,
    };

    explicit OverviewController(HANDLE handle);
    ~OverviewController();

    OverviewController(const OverviewController&) = delete;
    OverviewController& operator=(const OverviewController&) = delete;

    bool initialize();

    // Renders the monitor's background and bottom layer surfaces into
    // targetFramebuffer (monitor-transformed size). Used by the persistent
    // stage sidebar to give empty workspace slots a wallpaper backdrop.
    // Returns empty on success, a failure reason otherwise.
    static std::string renderBackgroundIntoFramebuffer(const PHLMONITOR& monitor, const SP<Render::IFramebuffer>& targetFramebuffer);

    [[nodiscard]] SDispatchResult open(const std::string& args = {});
    [[nodiscard]] SDispatchResult close();
    [[nodiscard]] SDispatchResult toggle(const std::string& args = {});
    [[nodiscard]] SDispatchResult fullscreen(const std::string& args = {});
    [[nodiscard]] SDispatchResult debugCurrentLayout() const;
    [[nodiscard]] std::string     overviewStateJson() const;
    [[nodiscard]] std::string     handleRawWindowRenderCommand(const std::string& args);
    [[nodiscard]] std::string     handleCaptureInputCommand(const std::string& args);
    [[nodiscard]] bool            rawWindowRenderActive() const;
    [[nodiscard]] bool            captureInputSuppressed() const;
    [[nodiscard]] std::optional<double> stageSidebarProgress(const PHLMONITOR& monitor) const;
    [[nodiscard]] stage::OverviewPhase stageOverviewPhase(const PHLMONITOR& monitor) const;
    [[nodiscard]] std::optional<stage::EdgeFrame> stageTransitionFrame(const PHLWINDOW& window, const PHLMONITOR& monitor) const;
    [[nodiscard]] bool            workspaceScoped() const { return m_state.collectionPolicy.onlyActiveWorkspace; }
    [[nodiscard]] bool            suspendsStage() const { return isVisible() || rawWindowRenderActive(); }
    [[nodiscard]] bool            allowsWorkspaceSwitchInOverviewForGestures() const;
    [[nodiscard]] bool            blocksWorkspaceSwitchInOverviewForGestures() const;
    [[nodiscard]] bool            beginOverviewWorkspaceSwipeGesture(eTrackpadGestureDirection direction);
    void                          updateOverviewWorkspaceSwipeGesture(double delta);
    void                          setOverviewWorkspaceSwipeGestureDelta(double delta);
    void                          endOverviewWorkspaceSwipeGesture(bool cancelled);
    [[nodiscard]] bool            beginScrollGesture(HymissionScrollMode mode, eTrackpadGestureDirection direction,
                                                     const IPointer::SSwipeUpdateEvent& event, float deltaScale);
    void                          updateScrollGesture(const IPointer::SSwipeUpdateEvent& event);
    void                          endScrollGesture(bool cancelled);
    [[nodiscard]] bool suppressScrollGestureHardFitForAlgorithm(void* algorithm, bool hardInput) const;
    void                          refreshAfterOfficialScrollMove(const char* source);

    void renderStage(eRenderStage stage);
    void handleMouseMove();
    bool handleMouseButton(const IPointer::SButtonEvent& event);
    bool handleMouseAxis(const IPointer::SAxisEvent& event);
    void handleKeyboard(const IKeyboard::SKeyEvent& event, Event::SCallbackInfo& info);
    void handleWindowSetChange(PHLWINDOW window, WindowSetChangeKind kind = WindowSetChangeKind::General, bool preferDeferredRebuild = false);
    void handleWorkspaceChange(PHLWORKSPACE workspace);
    void handleMonitorChange(PHLMONITOR monitor);
    void handleTilesChange();
    bool                shouldRenderWindowHook(const Desktop::View::CWindowPresentation* presentation, const PHLMONITOR& monitor);
    Render::SWindowRenderPresentation effectiveAlphaHook(const Desktop::View::CWindowPresentation* presentation, Render::eSceneMode mode);
    void                borderDrawHook(void* borderDecorationThisptr, const PHLMONITOR& monitor, const float& alpha, const Render::SWindowRenderPresentation& presentation);
    void                customShadowHook(Render::GL::CHyprGLRenderer*, const CBox&, Math::SCornerRadii, float, int, const Config::CGradientValueData&, float, const Render::SWindowRenderPresentation&);
    void                shadowDrawHook(void* shadowDecorationThisptr, const PHLMONITOR& monitor, const float& alpha, const Render::SWindowRenderPresentation& presentation);
    void                groupBarDrawHook(void* groupBarDecorationThisptr, const PHLMONITOR& monitor, const float& alpha, const Render::SWindowRenderPresentation& presentation);
    void                calculateUVForSurfaceHook(const PHLWINDOW& window, SP<CWLSurfaceResource> surface, const PHLMONITOR& monitor, bool main, const Vector2D& projSize,
                                                  const Vector2D& projSizeUnscaled, bool fixMisalignedFSV1);
    void                rendererDrawElementHook(void* rendererThisptr, WP<IPassElement> element, const CRegion& damage);
    bool                saveOverviewMirrorHook(Render::GL::CHyprOpenGLImpl*, Render::CRenderContext&, const CBox&);
    void                captureOverviewMonitorHook(Screenshare::CScreenshareFrame*, Render::CRenderContext&);
    void                renderLayerHook(Render::IHyprRenderer* rendererThisptr, PHLLS layer, PHLMONITOR monitor, const Time::steady_tp& now, bool popups, bool lockscreen, bool workspaceScene);
    std::optional<Actions::ActionResult> queueNativeFullscreenAction(std::function<Actions::ActionResult()> action);
    [[nodiscard]] SDispatchResult fullscreenDispatcherHook(std::string args);
    [[nodiscard]] SDispatchResult fullscreenStateDispatcherHook(std::string args);
    [[nodiscard]] SDispatchResult changeWorkspaceDispatcherHook(std::string args);
    [[nodiscard]] SDispatchResult focusWorkspaceOnCurrentMonitorDispatcherHook(std::string args);
    bool                surfaceNeedsLiveBlurHook(void* surfacePassThisptr);
    bool                surfaceNeedsPrecomputeBlurHook(void* surfacePassThisptr);
    std::vector<UP<IPassElement>> surfaceDrawHook(void* surfacePassThisptr);
    CBox                surfaceTexBoxHook(void* surfacePassThisptr);
    std::optional<CBox> surfaceBoundingBoxHook(void* surfacePassThisptr);
    CRegion             surfaceOpaqueRegionHook(void* surfacePassThisptr);
    CRegion             surfaceVisibleRegionHook(void* surfacePassThisptr, bool& cancel);
    std::optional<std::string> handleGestureConfigHook(const std::string& keyword, const std::string& value);
    [[nodiscard]] bool         beginTrackpadGesture(bool openOnly, ScopeOverride requestedScope, bool recommand, eTrackpadGestureDirection direction,
                                                    const IPointer::SSwipeUpdateEvent& event, float deltaScale);
    void                       updateTrackpadGesture(const IPointer::SSwipeUpdateEvent& event);
    void                       endTrackpadGesture(bool cancelled);
    void                       workspaceSwipeBeginHook(void* gestureThisptr, const ITrackpadGesture::STrackpadGestureBegin& e);
    void                       workspaceSwipeUpdateHook(void* gestureThisptr, const ITrackpadGesture::STrackpadGestureUpdate& e);
    void                       workspaceSwipeEndHook(void* gestureThisptr, const ITrackpadGesture::STrackpadGestureEnd& e);
    bool                       unifiedWorkspaceSwipeBeginHook(void* gestureThisptr, PHLMONITOR monitor);
    void                       unifiedWorkspaceSwipeUpdateHook(void* gestureThisptr, double delta);
    void                       unifiedWorkspaceSwipeEndHook(void* gestureThisptr);
    [[nodiscard]] bool         handleTouchDown(const ITouch::SDownEvent& event);
    [[nodiscard]] bool         handleTouchMotion(const ITouch::SMotionEvent& event);
    [[nodiscard]] bool         handleTouchUp(const ITouch::SUpEvent& event, bool cancelled = false);
    void                       scrollMoveGestureBeginHook(void* gestureThisptr, const ITrackpadGesture::STrackpadGestureBegin& e);
    void                       scrollMoveGestureUpdateHook(void* gestureThisptr, const ITrackpadGesture::STrackpadGestureUpdate& e);
    void                       scrollMoveGestureEndHook(void* gestureThisptr, const ITrackpadGesture::STrackpadGestureEnd& e);
  private:
    [[nodiscard]] bool nativeWindowRenderActive() const;
    void clearRawWindowRender();

    friend class OverviewOverlayPassElement;

    enum class Phase {
        Inactive,
        Opening,
        Active,
        ClosingSettle,
        Closing,
    };

    enum class CloseMode {
        Normal,
        ActivateSelection,
        Abort,
    };

    enum class PostCloseDispatcher {
        None,
        Fullscreen,
        FullscreenState,
    };

    struct CollectionPolicy {
        ScopeOverride requestedScope = ScopeOverride::Default;
        bool          onlyActiveWorkspace = false;
        bool          onlyActiveMonitor = true;
        bool          includeSpecial = false;
    };

    struct FullscreenWorkspaceBackup {
        PHLWORKSPACE    workspace;
        PHLWINDOW       originalFullscreenWindow;
        bool            hadFullscreenWindow = false;
        eFullscreenMode fullscreenMode = FSMODE_NONE;
        eFullscreenMode originalFullscreenMode = FSMODE_NONE;
    };

    struct FullscreenAlphaBackup {
        PHLWINDOW window;
        float     value = 1.0F;
        float     goal = 1.0F;
        bool      wasCovered = false;
    };

    struct ManagedWindow {
        PHLWINDOW    window;
        PHLMONITOR   targetMonitor;
        std::string  title;
        Rect         naturalGlobal;
        std::optional<Rect> stageOpeningGlobal;
        std::optional<stage::OverviewEndpoint> stageOpeningEndpoint;
        std::optional<stage::OverviewEndpoint> stageClosingEndpoint;
        std::optional<stage::OverviewEndpoint> stageTransitionStart;
        double       stageTransitionStartProgress = 0;
        bool         stageTransitionOpening = false;
        Rect         exitGlobal;
        Rect         relayoutFromGlobal;
        Rect         targetGlobal;
        WindowSlot   slot;
        // Snapshot animation/occlusion channels; apply the live active channel
        // during planning/drawing so focus does not freeze user opacity.
        float        previewAlphaWithoutActive = 1.0F;
        bool         isFloating = false;
        bool         isPinned = false;
        bool         isNiriFloatingOverlay = false;
        SP<Desktop::View::CGroup> group;
        std::vector<PHLWINDOWREF> groupMembers;
        std::size_t  groupCurrentIndex = 0;
        bool         collapsedGroup = false;
        bool         dragOnly = false;
    };

    struct WorkspaceStripEntry {
        struct Snapshot {
            SP<Render::IFramebuffer> framebuffer;
            // The previous image stays alive while a strip target changes so
            // the card can cross-fade instead of popping to its new layout.
            SP<Render::IFramebuffer> previousFramebuffer;
            std::chrono::steady_clock::time_point transitionStart = {};
            std::optional<Rect> dropPreviewRect;
            bool dropPreview = false;
        };

        struct WindowPreview {
            PHLWINDOW window;
            Rect  naturalGlobal;
            float alpha = 1.0F;
            bool  focused = false;
        };

        PHLMONITOR               monitor;
        PHLWORKSPACE             workspace;
        WorkspaceKey             workspaceId = WORKSPACE_INVALID;
        std::string              workspaceName;
        uint64_t                 tileId = 0;
        bool                     groupFocused = false;
        Rect                     rect;
        std::shared_ptr<Snapshot> snapshot;
        std::vector<WindowPreview> windows;
        bool                     syntheticEmpty = false;
        bool                     newWorkspaceSlot = false;
        bool                     specialWorkspace = false;
        bool                     active = false;
    };

    struct DragPreviewTarget {
        Rect   area;
        Rect   preview;
        double blend = 0.0;
    };

    struct DragSettlement {
        PHLWINDOW window;
        Rect      preview;
    };

    struct DropAnimation {
        PHLWINDOW                             window;
        PHLMONITOR                            monitor;
        SP<Render::IFramebuffer>              framebuffer;
        SP<Render::ITexture>                  texture;
        WorkspaceKey                          workspaceId = WORKSPACE_INVALID;
        Rect                                  from;
        Rect                                  to;
        double                                initialDim = 1.0;
        double                                decorationScale = 1.0;
        bool                                  returning = false;
        std::chrono::steady_clock::time_point start = {};
    };

    struct GroupDragSession {
        SP<Desktop::View::CGroup> group;
        std::vector<PHLWINDOWREF> members;
        std::vector<Rect>         sourceRects;
        std::size_t               frontMember = 0;
        double                    grabRatioX = 0.5;
        double                    grabRatioY = 0.5;
        bool                      injectedCollapsedMembers = false;
        bool                      settling = false;
        bool                      commitDrop = false;
        bool                      completionScheduled = false;
        PHLWORKSPACE              targetWorkspace;
        uint64_t                  targetTile=0;
        std::vector<Rect>         settleFrom;
        std::vector<Rect>         settleTo;
        std::chrono::steady_clock::time_point settleStart = {};
    };

    struct SpatialPickCache {
        std::vector<PHLWINDOWREF> windows;
        Rect                      canvas;
        SpatialPickMap            map;
    };

    struct LayoutIdentityOwners;

    struct State {
        struct TileLayout {
            PHLMONITOR   monitor;
            uint64_t     id = 0;
            PHLWORKSPACE workspace;
            Rect         content;
        };
        Phase                                  phase = Phase::Inactive;
        PHLMONITOR                             ownerMonitor;
        PHLWORKSPACE                           ownerWorkspace;
        CollectionPolicy                       collectionPolicy;
        LayoutEngine                           engine = LayoutEngine::Natural;
        OverviewLayoutSession                  layoutSession;
        std::shared_ptr<LayoutIdentityOwners>   layoutIdentityOwners;
        bool                                   suppressWorkspaceStrip = false;
        std::vector<PHLMONITOR>                participatingMonitors;
        std::vector<PHLWORKSPACE>              managedWorkspaces;
        std::vector<TileLayout>                tileLayouts;
        std::vector<WorkspaceStripEntry>       stripEntries;
        std::vector<FullscreenWorkspaceBackup> fullscreenBackups;
        PHLWINDOW                              focusBeforeOpen;
        PHLWINDOW                              focusDuringOverview;
        PHLWINDOW                              pendingExitFocus;
        CloseMode                              closeMode = CloseMode::Normal;
        bool                                   fullscreenOverrideActive = false;
        std::vector<ManagedWindow>             windows;
        std::vector<ManagedWindow>             transientClosingWindows;
        std::vector<WindowSlot>                slots;
        std::optional<std::size_t>             hoveredStripIndex;
        std::optional<std::size_t>             hoveredIndex;
        std::optional<std::size_t>             hoveredCloseIndex; // tile whose close button the cursor is on
        std::optional<std::size_t>             selectedIndex;
        double                                 animationProgress = 0.0;
        double                                 animationFromVisual = 0.0;
        double                                 animationToVisual = 0.0;
        double                                 relayoutProgress = 1.0;
        bool                                   relayoutActive = false;
        std::size_t                            settleStableFrames = 0;
        bool                                   settleHasSample = false;
        bool                                   exitFullscreenReapplied = false;
        bool                                   deferredFullscreenWorkspaceClear = false;
        bool                                   deferredHiddenFullscreenReapply = false;
        std::chrono::steady_clock::time_point  animationStart = {};
        std::chrono::steady_clock::time_point  relayoutStart = {};
        std::chrono::steady_clock::time_point  settleStart = {};
    };

    struct SurfaceRenderDataSnapshot {
        Vector2D pos;
        Vector2D localPos;
        double   w = 0.0;
        double   h = 0.0;
        Math::SCornerRadii rounding;
        bool     dontRound = true;
        float    roundingPower = 2.0F;
        float    alpha = 1.0F;
        float    fadeAlpha = 1.0F;
        bool     blur = false;
        bool     blockBlurOptimization = false;
        CBox     clipBox = {};
    };

    struct WindowTransform {
        Rect   actualGlobal;
        Rect   targetGlobal;
        double scaleX = 1.0;
        double scaleY = 1.0;
    };

    struct GestureRegistration {
        std::size_t               fingerCount = 0;
        eTrackpadGestureDirection direction = TRACKPAD_GESTURE_DIR_NONE;
        Input::ModifierMask       modMask = Input::HL_MODIFIER_NONE;
        float                     deltaScale = 1.0F;
        bool                      disableInhibit = false;
    };

    struct GestureSession {
        bool         active = false;
        bool         recommand = false;
        bool         startedVisible = false;
        bool         opening = true;
        bool         allowRecommandTransfer = false;
        ScopeOverride requestedScope = ScopeOverride::Default;
        ScopeOverride initialScope = ScopeOverride::Default;
        ScopeOverride compactScope = ScopeOverride::Default;
        eTrackpadGestureDirection direction = TRACKPAD_GESTURE_DIR_VERTICAL;
        int          directionSign = 1;
        double       openness = 0.0;
        double       signedProgress = 0.0;
        double       hiddenGapProgress = 0.0;
        double       lastAlignedSpeed = 0.0;
        float        deltaScale = 1.0F;
    };

    enum class ScrollGestureRoute {
        None,
        Layout,
    };

    struct ScrollGestureSession {
        bool                      active = false;
        HymissionScrollMode       mode = HymissionScrollMode::Layout;
        ScrollGestureRoute        route = ScrollGestureRoute::None;
        eTrackpadGestureDirection direction = TRACKPAD_GESTURE_DIR_HORIZONTAL;
        float                     deltaScale = 1.0F;
        std::size_t               debugSamples = 0;
        bool                      skipNextUpdate = false;
        bool                      restoreScrollingFollowFocus = false;
        bool                      stageTarget = false;
        PHLWORKSPACEREF            stageWorkspace;
        PHLWORKSPACEREF workspace;
    };

    struct WorkspaceNameBackup {
        PHLWORKSPACE workspace;
        std::string  name;
    };

    struct WorkspaceOverride {
        uint64_t     tileId = 0;
        MONITORID    monitorId = MONITOR_INVALID;
        PHLWORKSPACE workspace;
        WorkspaceKey workspaceId = WORKSPACE_INVALID;
        std::string  workspaceName;
        bool         syntheticEmpty = false;
    };

    enum class WorkspaceTransitionAxis {
        Horizontal,
        Vertical,
    };

    enum class WorkspaceTransitionMode {
        Gesture,
        TimedCommit,
        TimedRevert,
    };

    struct WorkspaceTransition {
        bool                                  active = false;
        PHLMONITOR                             monitor;
        uint64_t                               tileId = 0;
        eTrackpadGestureDirection              gestureDirection = TRACKPAD_GESTURE_DIR_NONE;
        WorkspaceTransitionAxis                axis = WorkspaceTransitionAxis::Horizontal;
        WorkspaceTransitionMode                mode = WorkspaceTransitionMode::Gesture;
        double                                 distance = 1.0;
        double                                 delta = 0.0;
        int                                    step = 0;
        int                                    initialDirection = 0;
        double                                 avgSpeed = 0.0;
        int                                    speedPoints = 0;
        WorkspaceKey                           targetWorkspaceId = WORKSPACE_INVALID;
        std::string                            targetWorkspaceName;
        bool                                   targetWorkspaceSyntheticEmpty = false;
        State                                  sourceState;
        State                                  targetState;
        double                                 animationFromDelta = 0.0;
        double                                 animationToDelta = 0.0;
        double                                 animationProgress = 0.0;
        std::chrono::steady_clock::time_point  animationStart = {};
    };

    struct WorkspaceTransitionRenderStateBackup {
        PHLWORKSPACE workspace;
        bool         visible = false;
        bool         forceRendering = false;
        Vector2D     renderOffsetValue;
        Vector2D     renderOffsetGoal;
        float        alphaValue = 1.0F;
        float        alphaGoal = 1.0F;
    };

    struct WorkspaceSwipeGestureContext {
        bool                      active = false;
        PHLMONITOR                monitor;
        eTrackpadGestureDirection direction = TRACKPAD_GESTURE_DIR_NONE;
        WorkspaceSwipeProgress    progress;
        bool                      touchActive = false;
        int32_t                   touchId = 0;
        bool                      touchVertical = false;
        bool                      touchFromHighEdge = false;
    };

    struct StripPreviewContext {
        bool       active = false;
        PHLMONITOR monitor;
        State      state;
        Vector2D   framebufferSize;
    };

    struct HiddenStripLayerProxy {
        PHLLS      layer;
        PHLMONITOR monitor;
        Rect       capturedRectGlobal;
        Rect       proxyRectGlobal;
        Vector2D   snapshotSize;
        SP<Render::IFramebuffer> framebuffer;
        std::array<SP<Render::IFramebuffer>, 4> blurredFramebuffers;
    };

    using SurfaceGetTexBoxFn = CBox (*)(void*);
    using SurfaceBoundingBoxFn = std::optional<CBox> (*)(void*, Render::CRenderContext&);
    using SurfaceOpaqueRegionFn = CRegion (*)(void*, Render::CRenderContext&);
    using SurfaceVisibleRegionFn = CRegion (*)(void*, Render::CRenderContext&, bool&);
    using SurfaceDrawFn = std::vector<UP<IPassElement>> (*)(void*, Render::CRenderContext&);
    using SurfaceBlurNeedsFn = bool (*)(void*, Render::CRenderContext&);
    using ShouldRenderWindowFn = bool (*)(const Desktop::View::CWindowPresentation*, PHLMONITOR);
    using EffectiveAlphaFn = Render::SWindowRenderPresentation (*)(const Desktop::View::CWindowPresentation*, Render::eSceneMode);
    using RendererDrawElementFn = void (*)(void*, Render::CRenderContext&, WP<IPassElement>, const CRegion&);
    using SaveOverviewMirrorFn = bool (*)(Render::GL::CHyprOpenGLImpl*, Render::CRenderContext&, const CBox&);
    using CaptureOverviewMonitorFn = void (*)(Screenshare::CScreenshareFrame*, Render::CRenderContext&);
    using RenderLayerFn = void (*)(Render::IHyprRenderer*, Render::CRenderContext&, PHLLS, PHLMONITOR, const Time::steady_tp&, bool, bool, bool);
    using CustomShadowFn = void (*)(Render::GL::CHyprGLRenderer*, Render::CRenderContext&, const CBox&, Math::SCornerRadii, float, int, const Config::CGradientValueData&, float, const Render::SWindowRenderPresentation&);
    using BorderDrawFn = void (*)(void*, Render::CRenderContext&, PHLMONITOR, const float&, const Render::SWindowRenderPresentation&);
    using CalculateUVForSurfaceFn = void (*)(void*, Render::CRenderContext&, PHLWINDOW, SP<CWLSurfaceResource>, PHLMONITOR, bool, const Vector2D&, const Vector2D&, bool);
    using DispatcherHandler = std::function<SDispatchResult(std::string)>;
    using WorkspaceSwipeBeginFn = void (*)(void*, const ITrackpadGesture::STrackpadGestureBegin&);
    using WorkspaceSwipeUpdateFn = void (*)(void*, const ITrackpadGesture::STrackpadGestureUpdate&);
    using WorkspaceSwipeEndFn = void (*)(void*, const ITrackpadGesture::STrackpadGestureEnd&);
    using UnifiedWorkspaceSwipeBeginFn = bool (*)(void*, PHLMONITOR);
    using UnifiedWorkspaceSwipeUpdateFn = void (*)(void*, double);
    using UnifiedWorkspaceSwipeEndFn = void (*)(void*);
    using ScrollMoveGestureBeginFn = void (*)(void*, const ITrackpadGesture::STrackpadGestureBegin&);
    using ScrollMoveGestureUpdateFn = void (*)(void*, const ITrackpadGesture::STrackpadGestureUpdate&);
    using ScrollMoveGestureEndFn = void (*)(void*, const ITrackpadGesture::STrackpadGestureEnd&);
    [[nodiscard]] LayoutConfig loadLayoutConfig() const;
    [[nodiscard]] LayoutConfig layoutConfigForState(const State& state) const;
    [[nodiscard]] CollectionPolicy loadCollectionPolicy(ScopeOverride requestedScope) const;
    [[nodiscard]] std::optional<ScopeOverride> parseScopeOverride(const std::string& args, std::string& error) const;
    [[nodiscard]] bool         expandSelectedWindowEnabled() const;
    [[nodiscard]] std::string  hoverRelayoutAnimationConfig() const;
    [[nodiscard]] double       hoverRelayoutDurationMs() const;
    [[nodiscard]] HoverRelayoutCurve hoverRelayoutCurve() const;
    [[nodiscard]] double       selectedExpandScale() const;
    [[nodiscard]] double       hoverExpandScale() const;
    [[nodiscard]] bool         focusFollowsMouseEnabled() const;
    [[nodiscard]] bool         multiWorkspaceSortRecentFirstEnabled() const;
    [[nodiscard]] bool         toggleSwitchModeEnabled() const;
    [[nodiscard]] bool         switchToggleAutoNextEnabled() const;
    [[nodiscard]] std::string  switchReleaseKeyConfig() const;
    [[nodiscard]] bool         gestureInvertVerticalEnabled() const;
    [[nodiscard]] bool         workspaceSwipeInvertEnabled() const;
    [[nodiscard]] bool         workspaceChangeKeepsOverviewEnabled() const;
    [[nodiscard]] bool         hideBarsWhenStripShownEnabled() const;
    [[nodiscard]] bool         hideHyprbarsDuringOverviewEnabled() const;
    [[nodiscard]] bool         hideHyprglassDuringOverviewEnabled() const;
    [[nodiscard]] bool         hideBarAnimationEffectsEnabled() const;
    [[nodiscard]] bool         hideBarAnimationBlurEnabled() const;
    [[nodiscard]] double       hideBarAnimationMoveMultiplier() const;
    [[nodiscard]] double       hideBarAnimationScaleDivisor() const;
    [[nodiscard]] double       hideBarAnimationAlphaEnd() const;
    [[nodiscard]] bool         barSingleMissionControlEnabled() const;
    [[nodiscard]] bool         showFocusIndicatorEnabled() const;
    [[nodiscard]] bool         vimKeysEnabled() const;
    [[nodiscard]] bool         pickLabelsEnabled() const;
    [[nodiscard]] bool         pickLabelsShown() const;
    [[nodiscard]] PickLabelsMode pickLabelsMode() const;
    [[nodiscard]] GroupedWindowsPolicy groupedWindowsPolicy() const;
    [[nodiscard]] bool         collapsedGroupLabelsEnabled() const;
    [[nodiscard]] bool         collapsedGroupScrollEnabled() const;
    [[nodiscard]] bool         pickLabelsDirectActivateEnabled() const;
    [[nodiscard]] double       focusHoverThickness() const;
    [[nodiscard]] double       focusSelectedThickness() const;
    [[nodiscard]] bool         backdropBlurEnabled() const;
    [[nodiscard]] CHyprColor   backdropColor() const;
    [[nodiscard]] CHyprColor   workspaceStripBackgroundColor() const;
    [[nodiscard]] CHyprColor   workspaceStripInactiveColor() const;
    [[nodiscard]] CHyprColor   workspaceStripActiveColor() const;
    [[nodiscard]] CHyprColor   workspaceStripEmptyColor() const;
    [[nodiscard]] CHyprColor   workspaceStripNewColor() const;
    [[nodiscard]] CHyprColor   workspaceStripHoverTintColor() const;
    [[nodiscard]] CHyprColor   workspaceStripActiveTintColor() const;
    [[nodiscard]] CHyprColor   workspaceStripInactiveTintColor() const;
    [[nodiscard]] CHyprColor   workspaceStripPlusColor() const;
    [[nodiscard]] CHyprColor   focusHoverColor() const;
    [[nodiscard]] CHyprColor   focusSelectedColor() const;
    [[nodiscard]] CHyprColor   focusTitleColor() const;
    [[nodiscard]] CHyprColor   closeButtonColor() const;
    [[nodiscard]] CHyprColor   closeButtonHoverColor() const;
    [[nodiscard]] CHyprColor   closeButtonGlyphColor() const;
    [[nodiscard]] bool         windowDecorationsEnabled() const;
    [[nodiscard]] bool         niriModeEnabled() const;
    [[nodiscard]] double       niriScrollPixelsPerDelta() const;
    [[nodiscard]] double       niriWorkspaceScale() const;
    [[nodiscard]] double       niriScrollingPreviewGap() const;
    [[nodiscard]] bool         debugLogsEnabled() const;
    [[nodiscard]] bool         gestureCloseRestoresFocus() const;
    [[nodiscard]] bool         debugSurfaceLogsEnabled() const;
    [[nodiscard]] PHLWORKSPACE activeLayoutWorkspace() const;
    [[nodiscard]] bool         isScrollingWorkspace(const PHLWORKSPACE& workspace) const;
    [[nodiscard]] bool         hasScrollingWorkspace() const;
    [[nodiscard]] GestureAxis  gestureAxisForDirection(eTrackpadGestureDirection direction) const;
    [[nodiscard]] PHLWORKSPACE scrollGestureWorkspace() const;
    [[nodiscard]] ScrollingLayoutDirection scrollingLayoutDirection() const;
    [[nodiscard]] bool         canScrollActiveLayoutWithGesture(eTrackpadGestureDirection direction) const;
    [[nodiscard]] double       scrollLayoutPixelsPerGestureDelta(ScrollingLayoutDirection direction) const;
    [[nodiscard]] double       scrollLayoutPrimaryDelta(const IPointer::SSwipeUpdateEvent& event, eTrackpadGestureDirection direction, float deltaScale) const;
    [[nodiscard]] bool         scrollActiveLayoutByGestureDelta(const IPointer::SSwipeUpdateEvent& event, eTrackpadGestureDirection direction, float deltaScale);
    void                       refreshNiriScrollingOverviewAfterLayoutScroll(const char* source);
    [[nodiscard]] bool         shouldSyncRealFocusDuringOverview() const;
    [[nodiscard]] bool         allowsWorkspaceSwitchInOverview() const;
    [[nodiscard]] bool         shouldBlockWorkspaceSwitchInOverview() const;
    [[nodiscard]] bool         shouldOverrideWorkspaceNames(const State& state) const;
    [[nodiscard]] std::string  workspaceStripAnchor() const;
    [[nodiscard]] WorkspaceStripEmptyMode workspaceStripEmptyMode() const;
    [[nodiscard]] double       workspaceStripThickness(const PHLMONITOR& monitor) const;
    [[nodiscard]] double       workspaceStripGap() const;
    [[nodiscard]] bool         workspaceStripEnabled(const State& state) const;
    [[nodiscard]] bool         isStripOnlyOverviewState(const State& state) const;
    [[nodiscard]] bool         shouldContinuouslyRefreshWorkspaceStripSnapshots() const;
    bool                         refreshWorkspaceStripActivity();
    [[nodiscard]] bool         isCurrentActiveWorkspaceStripEntry(const WorkspaceStripEntry& entry) const;
    [[nodiscard]] int          resolveOverviewWorkspaceSwipeStep(eTrackpadGestureDirection direction, double totalDelta, double lastDelta) const;
    [[nodiscard]] bool         switchOverviewWorkspaceByStep(int step);
    [[nodiscard]] double       gestureSwipeDistance() const;
    [[nodiscard]] double       gestureForceSpeedThreshold() const;
    [[nodiscard]] bool         gestureSwipeForeverEnabled() const;
    [[nodiscard]] bool         gestureSwipeCreateNewEnabled() const;
    [[nodiscard]] bool         gestureSwipeUseRelativeEnabled() const;
    [[nodiscard]] bool         gestureSwipeDirectionLockEnabled() const;
    [[nodiscard]] double       gestureSwipeDirectionLockThreshold() const;
    void                       setInputFollowMouseOverride(bool disable);
    void                       setScrollingFollowFocusOverride(bool disable);
    void                       setDamageTrackingOverride(bool disable);
    void                       setAnimationsEnabledOverride(bool disable, std::optional<std::chrono::milliseconds> restoreDelay = std::nullopt);
    void                       applyWorkspaceNameOverrides(const State& state);
    void                       restoreWorkspaceNameOverrides();
    void                       clearRegisteredTrackpadGestures();
    void                       rememberRegisteredTrackpadGesture(const GestureRegistration& gesture);
    void                       replaceNativeWorkspaceGestures(const char* source = "?");
    void                      releaseAllHooks();
    [[nodiscard]] bool         installHooks();
    [[nodiscard]] bool         activateHooks();
    void                       deactivateHooks();
    [[nodiscard]] bool         hookFunction(const std::string& symbolName, const std::string& demangledNeedle, hooks::Lease*& hook, void* destination);
    [[nodiscard]] bool         hookFunction(const std::string& symbolName, const std::vector<std::string>& demangledNeedles, hooks::Lease*& hook, void* destination);
    [[nodiscard]] void*        findFunction(const std::string& symbolName, const std::string& demangledNeedle) const;
    [[nodiscard]] void*        findFunction(const std::string& symbolName, const std::vector<std::string>& demangledNeedles) const;
    [[nodiscard]] bool         wrapDispatcher(const std::string& name, DispatcherHandler& original, DispatcherHandler replacement);
    void                       restoreWrappedDispatchers();

    [[nodiscard]] bool         isAnimating() const;
    [[nodiscard]] bool         isVisible() const;
    [[nodiscard]] bool         shouldHandleInput() const;
    [[nodiscard]] bool         insideRenderLifecycle() const;
    [[nodiscard]] std::vector<PHLMONITOR> ownedMonitors() const;
    [[nodiscard]] bool         ownsMonitor(const PHLMONITOR& monitor) const;
    [[nodiscard]] bool         ownsWorkspace(const PHLWORKSPACE& workspace) const;
    [[nodiscard]] bool         hasManagedWindow(const PHLWINDOW& window) const;
    [[nodiscard]] bool         sameOverviewItem(const ManagedWindow& lhs, const ManagedWindow& rhs) const;
    [[nodiscard]] bool         isWindowClosePending(const PHLWINDOW& window) const;
    [[nodiscard]] bool         shouldApplyOverviewTransform(const PHLWINDOW& window) const;
    void                       markWindowClosePending(const PHLWINDOW& window);
    void                       clearWindowClosePending(const PHLWINDOW& window = {});
    [[nodiscard]] bool         windowHasUsableStateGeometry(const PHLWINDOW& window) const;
    [[nodiscard]] bool         windowMatchesOverviewScope(const PHLWINDOW& window, const State& state, bool requireUsableGeometry) const;
    [[nodiscard]] bool         shouldAutoCloseFor(const PHLWINDOW& window) const;
    [[nodiscard]] bool         shouldManageWindow(const PHLWINDOW& window, const State& state) const;
    bool pointInWindowTile(const ManagedWindow&,double x,double y) const;
    std::unique_ptr<IdleTask> m_tilesRebuild;
    IdleTasks                 m_idleTasks;
    [[nodiscard]] std::string  collectionSummary(const PHLMONITOR& monitor) const;
    [[nodiscard]] std::vector<Rect> targetRects() const;
    [[nodiscard]] std::vector<std::size_t> pickOrderForCurrentState() const;
    [[nodiscard]] Rect         workspaceStripBandRectForMonitor(const PHLMONITOR& monitor, const State& state) const;
    [[nodiscard]] Rect         monitorAvailableRect(const PHLMONITOR& monitor) const;
    [[nodiscard]] Rect         overviewAvailableRectForMonitor(const PHLMONITOR& monitor, const State& state) const;
    [[nodiscard]] std::string  searchInputPlacement() const;
    [[nodiscard]] Rect         overviewContentRectForMonitor(const PHLMONITOR& monitor, const State& state) const;
    [[nodiscard]] Rect tileContentRect(const PHLMONITOR&, uint64_t, const State&) const;
    [[nodiscard]] Rect tileStripBand(const PHLMONITOR&, uint64_t, const State&) const;
    [[nodiscard]] std::vector<Rect> stripRects() const;
    [[nodiscard]] const ManagedWindow* managedWindowFor(const State& state, const PHLWINDOW& window, bool includeTransient = false) const;
    [[nodiscard]] const ManagedWindow* collapsedOverviewItemFor(const State& state, const PHLWINDOW& window) const;
    [[nodiscard]] const ManagedWindow* collapsedOverviewItemFor(const PHLWINDOW& window) const;
    [[nodiscard]] const ManagedWindow* managedWindowForWorkspaceTransition(const PHLWINDOW& window) const;
    [[nodiscard]] const ManagedWindow* managedWindowFor(const PHLWINDOW& window) const;
    [[nodiscard]] PHLWINDOW     selectedWindow() const;
    [[nodiscard]] float        managedPreviewAlphaFor(const PHLWINDOW& window, float fallback = 1.0F) const;
    [[nodiscard]] PHLMONITOR   preferredMonitorForWindow(const PHLWINDOW& window, const State& state) const;
    [[nodiscard]] PHLMONITOR   previewMonitorForWindow(const PHLWINDOW& window) const;
    [[nodiscard]] const FullscreenWorkspaceBackup* fullscreenBackupForWorkspace(const PHLWORKSPACE& workspace) const;
    [[nodiscard]] const FullscreenWorkspaceBackup* fullscreenBackupForWindow(const PHLWINDOW& window) const;
    [[nodiscard]] PHLWINDOW    hoveredWindow() const;
    [[nodiscard]] PHLWINDOW    preferredOverviewExitFocus() const;
    [[nodiscard]] Rect         liveGlobalRectForWindow(const PHLWINDOW& window) const;
    [[nodiscard]] Rect         goalGlobalRectForWindow(const PHLWINDOW& window) const;
    [[nodiscard]] bool         shouldUseGoalGeometryForStateSnapshot(const PHLWINDOW& window) const;
    void                       refreshWorkspaceLayoutSnapshot(const PHLWORKSPACE& workspace, bool force = false) const;
    [[nodiscard]] std::optional<Vector2D> predictedScrollingExitTranslation(const PHLWINDOW& window) const;
    [[nodiscard]] PHLWORKSPACE activeWorkspaceForAnimationEndpoint(const ManagedWindow& window, const PHLWORKSPACE& activeWorkspaceOverride = {}) const;
    [[nodiscard]] bool         shouldUseOffscreenAnimationEndpoint(const ManagedWindow& window, const State& state,
                                                                   const PHLWORKSPACE& activeWorkspaceOverride = {}) const;
    [[nodiscard]] Rect         offscreenAnimationEndpointFor(const ManagedWindow& window, const Rect& baseRect,
                                                            const PHLWORKSPACE& activeWorkspaceOverride = {}) const;
    void                       applyOffscreenOpenAnimationEndpoints(State& state) const;
    void                       applyOffscreenExitAnimationEndpoints(State& state, const PHLWORKSPACE& activeWorkspaceOverride = {}) const;
    void                       prepareGestureCloseExitGeometry();
    void                       settleGestureAnimation(bool opening, double openness);
    [[nodiscard]] double       overviewBorderOutsetForWindow(const PHLWINDOW& window) const;
    [[nodiscard]] Rect         overviewBorderOuterRectForWindow(const PHLWINDOW& window, const Rect& contentRect) const;
    [[nodiscard]] Rect         overviewContentRectForBorderOuter(const PHLWINDOW& window, const Rect& outerRect) const;
    [[nodiscard]] Rect         overviewContentTargetForSlot(const PHLWINDOW& window, const PHLMONITOR& monitor, const WindowSlot& slot) const;
    [[nodiscard]] bool         workspaceSwipeUsesVerticalAxis(const PHLWORKSPACE& workspace) const;
    [[nodiscard]] double       workspaceSwipeViewportDistance(const PHLMONITOR& monitor, WorkspaceTransitionAxis axis) const;
    [[nodiscard]] std::optional<Rect> workspaceTransitionRectForWindow(const PHLWINDOW& window) const;
    [[nodiscard]] bool         resolveOverviewWorkspaceTargetByStep(const PHLMONITOR& monitor, int step, WorkspaceKey& workspaceId, std::string& workspaceName,
                                                                    PHLWORKSPACE& workspace, bool& syntheticEmpty) const;
    [[nodiscard]] bool         beginOverviewWorkspaceTransition(const PHLMONITOR& monitor, WorkspaceKey workspaceId, std::string workspaceName, PHLWORKSPACE workspace,
                                                               bool syntheticEmpty, WorkspaceTransitionMode mode);
    [[nodiscard]] bool         beginExternalOverviewWorkspaceTransition(const PHLWORKSPACE& workspace);
    [[nodiscard]] bool         startOverviewWorkspaceTransitionByStep(const PHLMONITOR& monitor, int step, WorkspaceTransitionMode mode);
    [[nodiscard]] bool         canCreateOverviewWorkspace(const PHLMONITOR& monitor) const;
    void                       updateOverviewWorkspaceTransition();
    void                       requestOverviewWorkspaceTransitionCommit(bool followGesture = false);
    void                       commitOverviewWorkspaceTransition(bool followGesture = false);
    void                       clearOverviewWorkspaceTransition(const PHLWORKSPACE& committedWorkspace = {});
    void                       armWorkspaceTransitionRenderState();
    void                       restoreWorkspaceTransitionRenderState(const PHLWORKSPACE& committedWorkspace = {});
    void                       armOverviewRenderState(const State& state);
    void                       restoreOverviewRenderState();
    [[nodiscard]] SDispatchResult startOverviewWorkspaceTransitionForDispatcher(const std::string& args, bool currentMonitorOnly);
    [[nodiscard]] std::optional<WindowTransform> windowTransformFor(const PHLWINDOW& window, const PHLMONITOR& monitor) const;
    [[nodiscard]] double                        previewDecorationRoundingScale(const PHLMONITOR& monitor) const;
    void                                        renderOverviewBorderForRect(const PHLWINDOW& window, const PHLMONITOR& monitor, const Rect& previewRect, float alpha,
                                                                            double decorationScale, bool immediate) const;
    void                                        renderOverviewShadowForRect(const PHLWINDOW& window, const PHLMONITOR& monitor, const Rect& previewRect, float alpha,
                                                                            double decorationScale, bool immediate) const;
    void                                        renderOverviewBorderForWindow(const PHLWINDOW& window, const PHLMONITOR& monitor, float alpha) const;
    void                                        renderOverviewShadowForWindow(const PHLWINDOW& window, const PHLMONITOR& monitor, float alpha) const;
    [[nodiscard]] bool                          transformSurfaceRenderDataForWindow(const PHLWINDOW& window, const PHLMONITOR& monitor,
                                                                                   CSurfacePassElement::SRenderData& renderData) const;
    bool                                        adjustTransformedSurfaceBoxSize(const CSurfacePassElement::SRenderData& renderData, const PHLMONITOR& monitor,
                                                                               CBox& box) const;
    [[nodiscard]] double                        hiddenStripLayerProgress(const PHLLS& layer, const PHLMONITOR& monitor) const;
    void                                        clearHiddenStripLayerProxies();
    void                                        syncHiddenStripLayerProxies();
    void                                        scheduleHiddenStripLayerProxyRefresh();
    [[nodiscard]] bool                          captureHiddenStripLayerProxy(const PHLLS& layer, const PHLMONITOR& monitor);
    [[nodiscard]] HiddenStripLayerProxy*        hiddenStripLayerProxyFor(const PHLLS& layer, const PHLMONITOR& monitor);
    [[nodiscard]] const HiddenStripLayerProxy*  hiddenStripLayerProxyFor(const PHLLS& layer, const PHLMONITOR& monitor) const;
    [[nodiscard]] Rect                          hiddenStripLayerProxyRect(const HiddenStripLayerProxy& proxy) const;
    [[nodiscard]] bool                          shouldRenderHiddenStripLayerProxy(const PHLLS& layer, const PHLMONITOR& monitor) const;
    void                                        renderHiddenStripLayerProxies() const;
    [[nodiscard]] bool                          shouldSuppressSurfaceBlur(void* surfacePassThisptr) const;
    [[nodiscard]] bool                          prepareSurfaceRenderData(void* surfacePassThisptr, const char* context, CSurfacePassElement::SRenderData*& renderData,
                                                                         PHLMONITOR& monitor, SurfaceRenderDataSnapshot& snapshot) const;
    void                                        restoreSurfaceRenderData(CSurfacePassElement::SRenderData* renderData, const SurfaceRenderDataSnapshot& snapshot) const;
    [[nodiscard]] std::optional<std::size_t> hitTestStripTarget(double x, double y) const;
    [[nodiscard]] std::optional<std::size_t> hitTestTarget(double x, double y) const;
    [[nodiscard]] std::optional<std::size_t> hitTestPreviewTarget(double x, double y) const;
    [[nodiscard]] std::optional<std::size_t> hitTestThumbnailDropTarget(double x, double y, std::size_t draggedIndex) const;
    [[nodiscard]] PHLWORKSPACE               thumbnailWorkspaceAtPoint(double x, double y) const;
    [[nodiscard]] std::optional<DragPreviewTarget> draggedPreviewTargetFor(const PHLWINDOW& window) const;
    [[nodiscard]] std::optional<Rect>              draggedPreviewRectFor(const PHLWINDOW& window) const;
    void                                             latchDraggedPreviewRenderFrame();
    [[nodiscard]] std::optional<Rect>              draggedPreviewRenderRectFor(const PHLWINDOW& window) const;
    [[nodiscard]] std::optional<std::pair<std::size_t, std::size_t>> hitTestCollapsedGroupLabel(double x, double y) const;
    [[nodiscard]] Rect collapsedGroupLabelBarRect(const ManagedWindow& managed) const;
    bool switchCollapsedGroupMember(std::size_t windowIndex, std::size_t memberIndex, const char* source);
    void beginGroupDrag(std::size_t windowIndex, const Vector2D& pointer);
    void updateGroupDragSettlement();
    [[nodiscard]] double                           draggedPreviewTargetScaleForHover() const;
    [[nodiscard]] double                           draggedPreviewScale() const;
    [[nodiscard]] double                           dropAnimationProgress() const;
    [[nodiscard]] bool                             dropAnimationMatchesEntry(const WorkspaceStripEntry& entry) const;
    void                                           updateDropAnimation();
    [[nodiscard]] bool                       placeNewWindowInHoveredThumbnailWorkspace(const PHLWINDOW& window);
    [[nodiscard]] Rect         currentPreviewRect(const ManagedWindow& window) const;
    [[nodiscard]] double       visualProgress() const;
    [[nodiscard]] double       relayoutVisualProgress() const;
    void                       beginRelayoutAnimation();
    void                       setRelayoutInactive();
    void                       completeRelayoutAnimation(const char* debugMessage = nullptr);
    void                       clearRelayoutProgressAnimation();
    [[nodiscard]] bool         startNativeRelayoutAnimation();
    [[nodiscard]] bool         updateNativeRelayoutAnimation();
    [[nodiscard]] double       workspaceStripEnterProgress() const;
    [[nodiscard]] Vector2D     workspaceStripEnterOffset(const PHLMONITOR& monitor) const;
    [[nodiscard]] Rect         animatedWorkspaceStripRect(const Rect& rect, const PHLMONITOR& monitor) const;
    [[nodiscard]] bool         transformBoxForWindow(const PHLWINDOW& window, const PHLMONITOR& monitor, CBox& box, bool scaled) const;
    [[nodiscard]] CRegion      transformRegionForWindow(const PHLWINDOW& window, const PHLMONITOR& monitor, const CRegion& region, bool scaled) const;
    [[nodiscard]] PHLWINDOW    resolveExitFocus(CloseMode mode) const;
    [[nodiscard]] PHLWINDOW    resolveGestureCloseFocus() const;
    [[nodiscard]] bool         exitFocusChangedWorkspace(const PHLWINDOW& window) const;
    [[nodiscard]] bool         shouldPreferGoalExitGeometry(const PHLWINDOW& window) const;
    [[nodiscard]] std::optional<Vector2D> visiblePointForWindowOnMonitor(const PHLWINDOW& window, const PHLMONITOR& monitor, bool preferGoal = false) const;
    [[nodiscard]] bool         clearWorkspaceFullscreenForExitTarget(const PHLWINDOW& window);
    [[nodiscard]] bool         shouldClearWorkspaceFullscreenForExitTarget(const PHLWINDOW& window) const;
    [[nodiscard]] bool         activateWindowWorkspaceForFocus(const PHLWINDOW& window) const;
    void                       commitOverviewExitFocus(const PHLWINDOW& window);
    [[nodiscard]] bool         syncScrollingWorkspaceSpotOnWindow(const PHLWINDOW& window) const;
    void                       refreshExitLayoutForFocus(const PHLWINDOW& window) const;
    void                       syncRealFocusDuringOverview(const PHLWINDOW& window, bool syncScrollingSpot = true);
    void                       syncFocusDuringOverviewFromSelection(bool syncScrollingSpot = true, const char* source = "?");
    void                       recordWindowActivation(const PHLWINDOW& window, bool allowWhileVisible = false);
    void                       pruneWindowActivationHistory(const PHLWINDOW& removedWindow = {});
    [[nodiscard]] bool         shouldUseRecentWindowOrdering(const State& state) const;
    void                       queueSelectionRetargetDuringOverview(const PHLWINDOW& window, bool syncScrollingSpot = true, const char* source = "?");
    void                       flushQueuedSelectionRetargetDuringOverview();
    void                       queueRealFocusDuringOverview(const PHLWINDOW& window, bool syncScrollingSpot = true, const char* source = "?");
    void                       flushQueuedRealFocusDuringOverview();
    void                       updateSelectedWindowLayout(const PHLWINDOW& previousSelectedWindow, PHLWINDOW expansionTarget = {},
                                                          std::optional<double> expansionScale = std::nullopt, bool preserveBaseTargets = false);
    void                       clearPendingWindowGeometryRetry();
    void                       scheduleVisibleStateRebuild();
    void                       scheduleWorkspaceChangeHandling(const PHLWORKSPACE& workspace, OverviewWorkspaceChangeAction action, bool allowExternalTransition = false);
    void                       updateOverviewWorkspaceSwipeGestureAdjusted(double delta, bool absolute);
    void                       schedulePendingWindowGeometryRetry(const PHLWINDOW& window);
    void                       updatePendingWindowGeometryRetry(const PHLWINDOW& window);
    [[nodiscard]] bool         matchesPendingLiveFocusWorkspaceChange(const PHLWORKSPACE& workspace) const;
    void                       clearPostCloseForcedFocus();
    void                       clearPostCloseDispatcher();
    void                       queuePostCloseDispatcher(PostCloseDispatcher dispatcher, std::string args);
    [[nodiscard]] SDispatchResult runHookedDispatcher(PostCloseDispatcher dispatcher, std::string args);
    void                       setFullscreenRenderOverride(bool suppress);
    [[nodiscard]] bool         shouldSuppressHyprbarsPassElement(IPassElement* element) const;
    [[nodiscard]] bool         shouldSuppressHyprglassPassElement(IPassElement* element) const;

    void beginOpen(const PHLMONITOR& monitor, ScopeOverride requestedScope, PHLWINDOW preferredSelectedWindow = {},
                   const std::vector<WorkspaceOverride>& workspaceOverrides = {});
    void beginClose(CloseMode mode = CloseMode::Normal, std::optional<double> fromVisualOverride = std::nullopt, bool deferFullscreenMutations = false);
    [[nodiscard]] bool retargetGestureScope(ScopeOverride requestedScope);
    void handleSessionLock();
    void deactivate();
    void scheduleDeactivate();
    void damageOwnedMonitors() const;
    void updateAnimation();
    void updateHoveredFromPointer(bool syncSelection = true, bool syncRealFocus = true, bool syncScrollingSpot = true, bool allowSelectionRetarget = false,
                                  const char* source = "?");
    void rebuildVisibleState(PHLWINDOW preferredSelectedWindow = {}, bool forceRelayout = false);
    void moveSelection(Direction direction);
    [[nodiscard]] bool moveSelectionCircular(int step = 1, const char* source = "?");
    void activateSelection();
    [[nodiscard]] bool pickLabelsInteractionAllowed() const;
    [[nodiscard]] bool handlePickLabelKey(xkb_keysym_t keysym, uint32_t physicalKeycode);
    [[nodiscard]] bool handleSequentialPickLabelKey(xkb_keysym_t keysym);
    [[nodiscard]] bool handleSpatialPickLabelKey(std::size_t keyIndex);
    void               resolvePickSelection(std::size_t orderIndex);
    void               resolvePickWindow(std::size_t windowIndex, const char* source);
    void               armPickLabelPrefixTimeout();
    void               clearPickLabelPrefixState();
    void               clearSpatialPickCache();
    [[nodiscard]] bool startSearchInput();
    [[nodiscard]] bool ensureSearchInputFocus();
    void               stopSearchInput(bool clearSearchState = true);
    int                handleSearchInputFd(uint32_t mask);
    void               applySearchQuery(std::string query);
    void               sendSearchResultCount() const;
    void               notifySearchFailureOnce(const std::string& message);
    [[nodiscard]] bool windowMatchesActiveSearch(const PHLWINDOW& window) const;
    [[nodiscard]] const SpatialPickMap& spatialPickMapForCurrentState() const;
    void notify(const std::string& message, const CHyprColor& color, float durationMs) const;
    bool initFailed(const std::string& reason);
    void warnAboutDeprecatedExpansionConfig();
    void warnAboutVimLabels();
    void debugLog(const std::string& message) const;
    void debugSurfaceLog(const std::string& message) const;
    [[nodiscard]] std::string debugWorkspaceLabel(const PHLWORKSPACE& workspace) const;
    [[nodiscard]] std::string overviewWindowAddress(const PHLWINDOW& window) const;
    [[nodiscard]] std::string debugWindowLabel(const PHLWINDOW& window) const;
    void logOverviewLayoutState(const char* context, const State& state) const;
    void logScrollingWorkspaceSpotState(const char* context, const PHLWORKSPACE& workspace, const PHLWINDOW& focusWindow = {}) const;
    [[nodiscard]] SP<IKeyboard> inputKeyboardWithState() const;
    [[nodiscard]] bool          switchReleaseKeyHeld() const;
    [[nodiscard]] bool          isSwitchReleaseEvent(const IKeyboard::SKeyEvent& event, const SP<IKeyboard>& keyboard) const;
    void                        updateToggleSwitchSessionReleaseTracking(const char* source = "?");
    void                        scheduleToggleSwitchReleasePoll();
    void                        clearToggleSwitchReleasePollTimer();
    void                        clearToggleSwitchSession();
    void latchHoverSelectionAnchor(const Vector2D& pointer);
    [[nodiscard]] bool hoverSelectionRetargetLocked(const Vector2D& pointer, const std::optional<std::size_t>& hoveredIndex) const;

    // macOS-style close button on each preview tile.
    [[nodiscard]] bool                       closeButtonsEnabled() const;
    [[nodiscard]] double                     closeButtonSize() const;
    [[nodiscard]] double                     closeButtonInset() const;
    [[nodiscard]] Rect                       closeButtonRectFor(const ManagedWindow& window) const;
    [[nodiscard]] Rect                       thumbnailGroupRect(const PHLMONITOR& renderMonitor, std::size_t rowGroup) const;
    [[nodiscard]] std::optional<std::size_t> hitTestCloseButton(double x, double y) const;
    void                                     renderCloseButtons() const;
    void                                     requestCloseHoveredWindow();
    [[nodiscard]] bool workspaceStripEntriesMatchForSnapshot(const WorkspaceStripEntry& lhs, const WorkspaceStripEntry& rhs) const;
    void carryOverWorkspaceStripSnapshots(State& next, const State& previous) const;
    void renderWorkspaceStrip() const;
    [[nodiscard]] Rect workspaceStripThumbRect(const WorkspaceStripEntry& entry, const PHLMONITOR& monitor) const;
    void refreshWorkspaceStripSnapshots();
    void scheduleWorkspaceStripSnapshotRefresh();
    void armWorkspaceStripRefreshTimer();
    void renderWorkspaceStripSnapshot(WorkspaceStripEntry& entry);
    [[nodiscard]] bool shouldHideLayerSurface(const PHLLS& layer, const PHLMONITOR& monitor) const;
    void renderBackdrop() const;
    void renderSelectionChrome() const;
    void renderCollapsedGroupLabels() const;
    void renderDraggedWindowPreview() const;
    void captureDraggedWindowTexture();
    void refreshDraggedWindowCompositeTexture();
    void renderPickLabels() const;
    void renderOutline(const Rect& rect, const CHyprColor& color, double thickness) const;
    void renderPreviewOutline(const PHLWINDOW& window, const Rect& rect, const CHyprColor& color, double thickness) const;
    void activateStripTarget(std::size_t index);
    void clearStripWindowDragState();
    void clearPendingStripWorkspaceChange();
    [[nodiscard]] bool matchesPendingStripWorkspaceChange(const PHLWORKSPACE& workspace) const;
    void buildWorkspaceStripEntries(State& state) const;
    WindowInput layoutInputForWindow(State& state, const PHLWINDOW& window, const Rect& local, std::size_t index, std::size_t rowGroup = 0) const;
    State  buildState(const PHLMONITOR& monitor, ScopeOverride requestedScope, const std::vector<WorkspaceOverride>& workspaceOverrides = {},
                      bool keepEmptyParticipatingMonitors = false, bool suppressWorkspaceStrip = false, PHLWINDOW preferredSelectedWindow = {},
                      const State* previousLayoutState = nullptr) const;
    State  m_state;
    HANDLE m_handle = nullptr;
    void* m_stripRenderWindow = nullptr;

    hooks::Lease*            m_surfaceTexBoxHook = nullptr;
    hooks::Lease*            m_surfaceBoundingBoxHook = nullptr;
    hooks::Lease*            m_surfaceOpaqueRegionHook = nullptr;
    hooks::Lease*            m_surfaceVisibleRegionHook = nullptr;
    hooks::Lease*            m_surfaceDrawHook = nullptr;
    hooks::Lease*            m_surfaceNeedsLiveBlurHook = nullptr;
    hooks::Lease*            m_surfaceNeedsPrecomputeBlurHook = nullptr;
    hooks::Lease*            m_shouldRenderWindowHook = nullptr;
    hooks::Lease*            m_saveOverviewMirrorHook = nullptr;
    hooks::Lease*            m_captureOverviewMonitorHook = nullptr;
    SaveOverviewMirrorFn     m_saveOverviewMirrorOriginal = nullptr;
    CaptureOverviewMonitorFn m_captureOverviewMonitorOriginal = nullptr;
    bool                     m_overviewHasProtectedContent = false;
    PHLMONITORREF             m_protectedOverviewRenderMonitor;
    std::vector<PHLMONITORREF> m_protectedOverviewMirrors;
    bool overviewHasProtectedContent(const PHLMONITOR& monitor);
    bool mirrorHasProtectedOverview(const PHLMONITOR& monitor) const;
    hooks::Lease*            m_effectiveAlphaHook = nullptr;
    hooks::Lease*            m_decorationGradientHook = nullptr;
    hooks::Lease*            m_rendererDrawElementHook = nullptr;
    hooks::Lease*            m_renderLayerHook = nullptr;
    hooks::Lease*            m_borderDrawHook = nullptr;
    hooks::Lease*            m_shadowDrawHook = nullptr;
    hooks::Lease*            m_customShadowHook = nullptr;
    CustomShadowFn            m_customShadowOriginal = nullptr;
    bool                      m_drawingViewflowShadow = false;
    hooks::Lease*            m_groupBarDrawHook = nullptr;
    hooks::Lease*            m_calculateUVForSurfaceHook = nullptr;
    hooks::Lease*            m_workspaceSwipeBeginFunctionHook = nullptr;
    hooks::Lease*            m_workspaceSwipeUpdateFunctionHook = nullptr;
    hooks::Lease*            m_workspaceSwipeEndFunctionHook = nullptr;
    hooks::Lease*            m_unifiedWorkspaceSwipeBeginFunctionHook = nullptr;
    hooks::Lease*            m_unifiedWorkspaceSwipeUpdateFunctionHook = nullptr;
    hooks::Lease*            m_unifiedWorkspaceSwipeEndFunctionHook = nullptr;
    hooks::Lease*            m_scrollMoveGestureBeginFunctionHook = nullptr;
    hooks::Lease*            m_scrollMoveGestureUpdateFunctionHook = nullptr;
    hooks::Lease* m_scrollFocusFunctionHook = nullptr;
    hooks::Lease*            m_scrollMoveGestureEndFunctionHook = nullptr;
    SurfaceGetTexBoxFn        m_surfaceTexBoxOriginal = nullptr;
    SurfaceBoundingBoxFn      m_surfaceBoundingBoxOriginal = nullptr;
    SurfaceOpaqueRegionFn     m_surfaceOpaqueRegionOriginal = nullptr;
    SurfaceVisibleRegionFn    m_surfaceVisibleRegionOriginal = nullptr;
    SurfaceDrawFn             m_surfaceDrawOriginal = nullptr;
    SurfaceBlurNeedsFn        m_surfaceNeedsLiveBlurOriginal = nullptr;
    SurfaceBlurNeedsFn        m_surfaceNeedsPrecomputeBlurOriginal = nullptr;
    ShouldRenderWindowFn      m_shouldRenderWindowOriginal = nullptr;
    EffectiveAlphaFn          m_effectiveAlphaOriginal = nullptr;
    RendererDrawElementFn     m_rendererDrawElementOriginal = nullptr;
    RenderLayerFn             m_renderLayerOriginal = nullptr;
    BorderDrawFn              m_borderDrawOriginal = nullptr;
    BorderDrawFn              m_shadowDrawOriginal = nullptr;
    BorderDrawFn              m_groupBarDrawOriginal = nullptr;
    CalculateUVForSurfaceFn   m_calculateUVForSurfaceOriginal = nullptr;
    DispatcherHandler         m_fullscreenActiveOriginal;
    DispatcherHandler         m_fullscreenStateActiveOriginal;
    DispatcherHandler         m_changeWorkspaceOriginal;
    DispatcherHandler         m_focusWorkspaceOnCurrentMonitorOriginal;
    bool                      m_fullscreenActiveDispatcherWrapped = false;
    bool                      m_fullscreenStateDispatcherWrapped = false;
    bool                      m_changeWorkspaceDispatcherWrapped = false;
    bool                      m_focusWorkspaceOnCurrentMonitorDispatcherWrapped = false;
    WorkspaceSwipeBeginFn     m_workspaceSwipeBeginOriginal = nullptr;
    WorkspaceSwipeUpdateFn    m_workspaceSwipeUpdateOriginal = nullptr;
    WorkspaceSwipeEndFn       m_workspaceSwipeEndOriginal = nullptr;
    UnifiedWorkspaceSwipeBeginFn  m_unifiedWorkspaceSwipeBeginOriginal = nullptr;
    UnifiedWorkspaceSwipeUpdateFn m_unifiedWorkspaceSwipeUpdateOriginal = nullptr;
    UnifiedWorkspaceSwipeEndFn    m_unifiedWorkspaceSwipeEndOriginal = nullptr;
    ScrollMoveGestureBeginFn  m_scrollMoveGestureBeginOriginal = nullptr;
    ScrollMoveGestureUpdateFn m_scrollMoveGestureUpdateOriginal = nullptr;
    ScrollMoveGestureEndFn    m_scrollMoveGestureEndOriginal = nullptr;
    bool                      m_hooksActive = false;
    bool                      m_inputFollowMouseOverridden = false;
    long                      m_inputFollowMouseBackup = 1;
    bool                      m_restoreInputFollowMouseAfterPostClose = false;
    bool                      m_scrollingFollowFocusOverridden = false;
    long                      m_scrollingFollowFocusBackup = 1;
    bool                      m_restoreScrollingFollowFocusAfterScrollMouseMove = false;
    bool                      m_damageTrackingOverridden = false;
    long                      m_damageTrackingBackup = 2;
    bool                      m_animationsEnabledOverridden = false;
    long                      m_animationsEnabledBackup = 1;
    SP<EventLoop::CEventLoopTimer>       m_animationsEnabledRestoreTimer;
    SP<EventLoop::CEventLoopTimer>       m_toggleSwitchReleasePollTimer;
    SP<EventLoop::CEventLoopTimer>       m_pickLetterPrefixTimer;
    SP<EventLoop::CEventLoopTimer>       m_stripRefreshTimer;
    std::unordered_map<PHLWINDOW, std::uint64_t> m_windowMruSerials;
    std::uint64_t            m_nextWindowMruSerial = 1;
    bool                      m_deactivatePending = false;
    bool                      m_deactivateScheduled = false;
    std::size_t               m_surfaceRenderDataTransformDepth = 0;
    PHLWINDOWREF              m_lastLayoutSelectedWindow;
    PHLWINDOWREF              m_lastLayoutHoveredWindow;
    bool                      m_deprecatedExpansionConfigWarned = false;
    bool                      m_vimLabelsWarned = false;
    PHLWINDOWREF              m_queuedOverviewSelectionTarget;
    bool                      m_queuedOverviewSelectionSyncScrollingSpot = false;
    PHLWINDOWREF              m_queuedOverviewLiveFocusTarget;
    bool                      m_queuedOverviewLiveFocusSyncScrollingSpot = false;
    PHLWINDOWREF              m_pendingLiveFocusWorkspaceChangeTarget;
    PHLWINDOWREF              m_pendingWindowGeometryRetryTarget;
    PHLWORKSPACEREF           m_pendingWorkspaceChange;
    std::optional<OverviewWorkspaceChangeAction> m_pendingWorkspaceChangeAction;
    bool                      m_pendingWorkspaceChangeAllowExternalTransition = false;
    bool                      m_visibleStateRebuildScheduled = false;
    std::size_t               m_visibleStateRebuildGeneration = 0;
    bool                      m_workspaceChangeHandlingScheduled = false;
    std::size_t               m_workspaceChangeHandlingGeneration = 0;
    bool                      m_pendingWindowGeometryRetryScheduled = false;
    std::size_t               m_pendingWindowGeometryRetryRemaining = 0;
    std::size_t               m_pendingWindowGeometryRetryGeneration = 0;
    PHLWORKSPACEREF           m_pendingStripWorkspaceChangeTarget;
    PHLWINDOWREF              m_postCloseForcedFocus;
    std::vector<PHLWINDOWREF> m_closePendingWindows;
    bool                      m_postCloseForcedFocusLatched = false;
    std::size_t               m_ignorePostCloseMouseMoveCount = 0;
    std::function<Actions::ActionResult()> m_postCloseNativeAction;
    PostCloseDispatcher       m_postCloseDispatcher = PostCloseDispatcher::None;
    std::string               m_postCloseDispatcherArgs;
    std::vector<GestureRegistration> m_registeredGestures;
    std::vector<WorkspaceNameBackup> m_workspaceNameBackups;
    GestureSession            m_gestureSession;
    ScrollGestureSession      m_scrollGestureSession;
    WorkspaceSwipeGestureContext m_workspaceSwipeGesture;
    WorkspaceTransition      m_workspaceTransition;
    std::vector<WorkspaceTransitionRenderStateBackup> m_workspaceTransitionRenderStateBackups;
    std::vector<WorkspaceTransitionRenderStateBackup> m_overviewRenderStateBackups;
    std::vector<FullscreenAlphaBackup> m_fullscreenAlphaBackups;
    StripPreviewContext      m_stripPreviewContext;
    std::vector<HiddenStripLayerProxy> m_hiddenStripLayerProxies;
    DeferredSnapshotRefresh m_hiddenStripProxyRefresh;
    SP<EventLoop::CEventLoopTimer> m_hiddenStripProxyRefreshTimer;
    bool                     m_applyingWorkspaceTransitionCommit = false;
    bool                     m_applyingThumbnailNewWindowPlacement = false;
    bool                     m_rebuildVisibleStateAfterWorkspaceTransitionCommit = false;
    bool                     m_workspaceTransitionCommitScheduled = false;
    bool                     m_pendingWorkspaceTransitionCommitFollowGesture = false;
    std::size_t              m_workspaceTransitionCommitGeneration = 0;
    bool                     m_beginCloseInProgress = false;
    bool                     m_toggleSwitchSessionActive = false;
    bool                     m_toggleOpeningSwitchSession = false;
    bool                     m_toggleSwitchReleaseArmed = false;
    std::size_t              m_stripSnapshotRenderDepth = 0;
    std::size_t              m_externalRawWindowRenderDepth = 0;
    std::string              m_externalRawWindowRenderToken;
    SP<EventLoop::CEventLoopTimer>      m_externalRawWindowRenderTimer;
    std::string              m_externalCaptureInputToken;
    std::chrono::steady_clock::time_point m_externalCaptureInputSuppressUntil = {};
    bool                     m_stripSnapshotsDirty = false;
    bool                     m_stripSnapshotRefreshScheduled = false;
    bool                     m_primaryButtonPressed = false;
    std::unordered_set<uint32_t> m_consumedMouseButtons;
    bool                     m_closeButtonPressLatched = false; // swallow release after close-button click
    bool                     m_groupLabelPressLatched = false;
    void                     releaseCloseCursorOverride();
    bool                     m_closeCursorOverride = false;     // forcing the "pointer" cursor while hover
    std::optional<std::size_t> m_pressedStripIndex;
    std::optional<std::size_t>   m_pressedWindowIndex;
    std::optional<std::size_t>   m_draggedWindowIndex;
    std::optional<DragSettlement> m_dragSettlement;
    std::optional<DropAnimation>  m_dropAnimation;
    std::optional<GroupDragSession> m_groupDragSession;
    SP<Render::IFramebuffer>      m_draggedWindowFramebuffer;
    SP<Render::ITexture>          m_draggedWindowTexture;
    bool                          m_draggedWindowCompositeCapture = false;
    std::optional<std::size_t>    m_dragDimStripIndex;
    std::chrono::steady_clock::time_point m_dragDimStart = {};
    std::optional<int>         m_pendingPickLetterGroup; // 0=A, 1=B, ... 25=Z
    std::optional<std::size_t> m_pendingSpatialPickKeyIndex;
    mutable std::optional<SpatialPickCache> m_spatialPickCache;
    Vector2D                  m_pressedWindowPointer;
    Vector2D                  m_draggedWindowPointerOffset;
    PHLWINDOW                 m_draggedWindowRenderFrameWindow;
    std::optional<Rect>       m_draggedWindowRenderFrameRect;
    double                    m_draggedWindowScaleFrom = 1.0;
    double                    m_draggedWindowTargetScale = 0.65;
    std::chrono::steady_clock::time_point m_draggedWindowStart = {};
    std::chrono::steady_clock::time_point m_lastOverviewScroll = {};
    Vector2D                  m_hoverSelectionAnchorPointer;
    bool                      m_hoverSelectionAnchorValid = false;
    std::chrono::steady_clock::time_point m_hoverSelectionRetargetBlockedUntil = {};
    std::optional<std::size_t> m_hoverSelectionRetargetCandidateIndex;
    std::chrono::steady_clock::time_point m_hoverSelectionRetargetCandidateSince = {};
    bool                      m_hoverSelectionRetargetCandidatePrimed = false;
    bool                      m_suppressInitialHoverUpdate = false;
    PHLANIMVAR<float>         m_relayoutProgressAnimation;
    std::size_t               m_postOpenRefreshFrames = 0;

    CHyprSignalListener       m_renderStageListener;
    CHyprSignalListener       m_scanoutPreChecksListener;
    CHyprSignalListener       m_mouseMoveListener;
    CHyprSignalListener       m_mouseButtonListener;
    CHyprSignalListener       m_mouseAxisListener;
    CHyprSignalListener       m_touchDownListener;
    CHyprSignalListener       m_touchMotionListener;
    CHyprSignalListener       m_touchUpListener;
    CHyprSignalListener       m_touchCancelListener;
    CHyprSignalListener       m_keyboardListener;
    CHyprSignalListener       m_sessionLockListener;
    CHyprSignalListener       m_sessionUnlockListener;
    CHyprSignalListener       m_windowOpenListener;
    CHyprSignalListener       m_windowDestroyListener;
    CHyprSignalListener       m_windowCloseListener;
    CHyprSignalListener       m_windowActiveListener;
    CHyprSignalListener       m_windowMoveWorkspaceListener;
    CHyprSignalListener       m_workspaceActiveListener;
    CHyprSignalListener       m_specialWorkspaceActiveListener;
    CHyprSignalListener       m_monitorRemovedListener;
    CHyprSignalListener       m_monitorFocusedListener;
    CHyprSignalListener       m_configReloadedListener;
    int                       m_searchInputFd = -1;
    SearchChildReaper         m_searchChildReaper;
    pid_t                     m_searchInputPid = -1;
    wl_event_source*          m_searchInputSource = nullptr;
    std::string               m_searchQuery;
    std::string               m_searchNormalizedQuery;
    wl_event_source*          m_searchFocusTimer = nullptr;
    SearchFocusWait           m_searchFocusWait;
    struct PendingSearchKey {
        IKeyboard::SKeyEvent event;
        uint32_t depressed = 0, latched = 0, locked = 0, group = 0;
    };
    std::vector<PendingSearchKey> m_searchPendingKeys;
    bool                      m_searchActive = false;
    bool                      m_searchPreeditActive = false;
    bool                      m_searchFailureNotified = false;
    std::string               m_initError;
};

} // namespace hymission
