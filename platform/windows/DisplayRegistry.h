#pragma once

#include "yuki/geometry/Types.h"
#include "yuki/scene/SceneTypes.h"

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace yuki::windows
{

struct NativeDisplayRecord
{
    DisplayId    id;
    HMONITOR     monitor = nullptr;
    RECT         monitorRect{};
    RECT         workRect{};
    UINT         dpi          = USER_DEFAULT_SCREEN_DPI;
    SceneUnit    scale        = 1.0f;
    Size         logicalSize{};
    bool         primary      = false;
    std::wstring deviceName;
    std::wstring stableKey;
};

struct DisplayLocalPoint
{
    DisplayId displayId;
    Vec2      position;
};

struct DisplayTopologyDiff
{
    std::vector<NativeDisplayRecord> added;
    std::vector<NativeDisplayRecord> updated;
    std::vector<NativeDisplayRecord> removed;

    [[nodiscard]] bool empty() const noexcept
    {
        return added.empty() && updated.empty() && removed.empty();
    }
};

struct DisplayEnumerationResult
{
    bool                             succeeded = false;
    DWORD                            error     = ERROR_SUCCESS;
    std::vector<NativeDisplayRecord> records;
};

enum class DisplayRollbackState
{
    failed,
    lastKnownGood,
    empty,
};

// Classifies a topology transaction rollback without coupling the decision to
// HWND operations. Initial startup has no LKG: restoring an empty registry and
// overlay set is a successful rollback even though the caller must return
// false so the bounded initial loop performs another attempt.
[[nodiscard]] DisplayRollbackState ClassifyDisplayRollbackState(
    bool mutationsRestored,
    bool hadLastKnownGood,
    bool lastKnownGoodTopologyExact,
    bool registryEmpty,
    bool overlaysEmpty) noexcept;

// One QueryDisplayConfig result captured for the complete refresh. This
// platform-only value is public so the atomic merge contract can be tested
// without depending on mutable machine topology.
struct DisplayConfigSourceRecord
{
    std::wstring deviceName;
    std::wstring sourceKey;
    RECT         desktopRect{};
    bool         hasDesktopRect = false;
};

struct DisplayConfigSourceSnapshot
{
    bool                                   querySucceeded = false;
    DWORD                                  error = ERROR_SUCCESS;
    std::vector<DisplayConfigSourceRecord> records;
};

// Active CCD paths observed during M3 report source-surface dimensions in the
// target's unrotated axes. Convert quarter-turn targets to desktop-axis size
// before comparing with EnumDisplayMonitors' physical rectangle.
struct DisplayConfigDesktopExtent
{
    UINT32 width  = 0;
    UINT32 height = 0;
};

[[nodiscard]] DisplayConfigDesktopExtent DisplayConfigDesktopSize(
    UINT32                         sourceWidth,
    UINT32                         sourceHeight,
    DISPLAYCONFIG_ROTATION         targetRotation) noexcept;

// A failed DisplayConfig query permits the GDI fallback identity. A successful
// query is accepted only when every CCD source group and every GDI alias maps
// atomically to exactly one unique desktop rectangle. Several source/device
// groups may share one rectangle in clone mode; incomplete, cross-rectangle,
// or contradictory snapshots fail instead of mixing two topology moments.
[[nodiscard]] DisplayEnumerationResult MergeDisplayConfigSourceSnapshot(
    DisplayEnumerationResult      monitorObservation,
    DisplayConfigSourceSnapshot   sourceSnapshot);

[[nodiscard]] bool IsValidDisplayRecord(
    const NativeDisplayRecord &display) noexcept;

// A visible shell taskbar is coherent with a native display snapshot only
// when every positive-area monitor fragment is docked along that monitor's
// complete top/bottom width or complete left/right height. Empty observations
// are valid (for example while Explorer is not running), but a stale
// mid-monitor rectangle must reject the whole topology transition.
[[nodiscard]] bool TaskbarRectsAreConsistentWithDisplays(
    std::span<const RECT>                taskbarRects,
    std::span<const NativeDisplayRecord> displays) noexcept;

enum class TaskbarRegionKind
{
    error = ERROR,
    nullRegion = NULLREGION,
    simpleRegion = SIMPLEREGION,
    complexRegion = COMPLEXREGION,
    // GetWindowRgn returns ERROR both for a genuine failure and when a window
    // has no explicit Region. The native taskbar collector uses this value
    // only for an already identified Shell_TrayWnd/SecondaryTrayWnd whose
    // Region resource lifetime and before/after outer rectangle are sound.
    // It is still only a candidate: EvaluateTaskbarCarrierGeometry must prove
    // a unique, full-span display edge before the observation can commit.
    implicitRectangle,
};

enum class TaskbarCarrierStatus
{
    success,
    regionError,
    nullRegion,
    complexRegion,
    invalidOuter,
    emptyRegion,
    regionOutOfBounds,
    noMonitor,
    multipleMonitors,
    notFullSpanEdge,
    offscreenEdgeReserved,
    duplicateEffectiveCarrier,
    duplicateDisplayRecord,
    duplicatePrimary,
    invalidPrimaryOwner,
    invalidObservation,
};

struct TaskbarRegionResolution
{
    TaskbarCarrierStatus status = TaskbarCarrierStatus::regionError;
    TaskbarRegionKind    kind = TaskbarRegionKind::error;
    RECT                 localRegionRect{};

    [[nodiscard]] bool succeeded() const noexcept
    {
        return status == TaskbarCarrierStatus::success;
    }
};

// Resolve the raw GetWindowRgn result for an already class-validated Shell
// taskbar. `trustedShellWindow` means its HWND has been tied to the desktop
// Shell process (and the primary HWND matched exactly).
// `regionOperationsSucceeded` covers the independently observable Region
// allocation, GetRgnBox (when required), and Region destruction steps; their
// failures remain hard errors.
// ERROR itself cannot be disambiguated by GetLastError, so a stable trusted
// Shell outer rectangle becomes an implicit local rectangle. The later carrier
// evaluator remains the authority for display ownership, full-span docking,
// clipping, and transition rejection.
[[nodiscard]] TaskbarRegionResolution ResolveShellTaskbarRegion(
    RECT                 stableOuterRect,
    int                  nativeRegionKind,
    std::optional<RECT>  nativeSimpleBounds,
    bool                 trustedShellWindow,
    bool                 regionOperationsSucceeded) noexcept;

enum class TaskbarDockEdge
{
    none,
    top,
    bottom,
    left,
    right,
};

struct TaskbarCarrierGeometryResult
{
    TaskbarCarrierStatus status = TaskbarCarrierStatus::regionError;
    RECT                 effectiveRect{};
    DisplayId            displayId{};
    TaskbarDockEdge      edge = TaskbarDockEdge::none;
    bool                 hasCarrier = false;

    [[nodiscard]] bool succeeded() const noexcept
    {
        return status == TaskbarCarrierStatus::success;
    }
};

// A visible taskbar HWND can expose only a one- or two-pixel auto-hide wake
// strip. That geometry is a valid Shell observation but is not a landing
// surface. Keep this independent of hasCarrier so the raw clipped geometry can
// still participate in the atomic epoch without moving snow when it expands.
enum class TaskbarSnowSurfaceState
{
    unavailable,
    fixedVisible,
    autoHideFullyExposed,
};

enum class TaskbarAutoHideRegistrationState
{
    unknown,
    fixed,
    registeredAutoHide,
};

// GetWindowRgn returns coordinates relative to GetWindowRect's upper-left.
// M3 accepts a non-empty native SIMPLE region, or the complete implicit local
// rectangle resolved for a trusted Shell taskbar, only when it maps to exactly
// one full-span monitor edge. A partially hidden auto-hide region is clipped
// to that edge. A wholly off-desktop region remains a successful raw
// observation without a carrier only when its outer geometry proves one
// owner/edge and that edge is not reserved by rcWork. Complex, empty, and
// genuinely failed Region observations are never bbox fallbacks.
[[nodiscard]] TaskbarCarrierGeometryResult EvaluateTaskbarCarrierGeometry(
    RECT                                   outerRect,
    RECT                                   localRegionRect,
    TaskbarRegionKind                      regionKind,
    std::span<const NativeDisplayRecord>   displays) noexcept;

struct TaskbarGeometryRecord
{
    bool              primary = false;
    RECT              outerRect{};
    TaskbarRegionKind regionKind = TaskbarRegionKind::error;
    RECT              localRegionRect{};
    RECT              effectiveCarrierRect{};
    DisplayId         displayId{};
    TaskbarDockEdge   edge = TaskbarDockEdge::none;
    bool              hasCarrier = false;
    // Windows-only proof that this auto-hide Shell surface is currently
    // exposed above the foreground fullscreen window on its own display.
    // False is the safe default for normal, hidden, transitional, or
    // unprovable taskbars. It participates in the atomic taskbar epoch.
    bool              explicitlyVisibleAboveFullscreen = false;
    TaskbarSnowSurfaceState snowSurfaceState =
        TaskbarSnowSurfaceState::unavailable;
};

enum class TaskbarExposureState
{
    invalid,
    hiddenWakeStrip,
    transitional,
    fullyExposed,
};

struct TaskbarFullscreenExposureResult
{
    TaskbarExposureState state = TaskbarExposureState::invalid;
    LONG                 nominalThicknessPixels = 0;
    LONG                 visibleThicknessPixels = 0;

    [[nodiscard]] constexpr bool fullyExposed() const noexcept
    {
        return state == TaskbarExposureState::fullyExposed;
    }
};

// Auto-hide taskbars keep their complete SIMPLE window region while moving
// almost entirely off-screen. The carrier intersection can therefore be a
// 1-2 physical-pixel wake strip even though hasCarrier is true. This pure
// geometry gate compares the complete dock-axis Region thickness with the
// thickness currently inside the owning monitor. At most two physical pixels
// of DPI/rounding error are tolerated; wake strips and animation intermediates
// never prove an expanded popup.
[[nodiscard]] TaskbarFullscreenExposureResult
EvaluateTaskbarFullscreenExposure(
    const TaskbarGeometryRecord &record,
    const NativeDisplayRecord   &display,
    LONG                         tolerancePixels = 2) noexcept;

// Fixed and auto-hide taskbars publish a snow surface only after the physical
// geometry gate has proved the full nominal dock-axis thickness. The native
// AppBar result then distinguishes a fixed surface from an expanded auto-hide
// surface. Wake strips, animation frames, owner-query uncertainty, invalid
// geometry, and carrier-less observations remain unavailable.
[[nodiscard]] constexpr TaskbarSnowSurfaceState ClassifyTaskbarSnowSurface(
    TaskbarAutoHideRegistrationState autoHideState,
    bool hasVisibleCarrier,
    bool carrierFullyExposed) noexcept
{
    if (!hasVisibleCarrier || !carrierFullyExposed)
        return TaskbarSnowSurfaceState::unavailable;
    if (autoHideState == TaskbarAutoHideRegistrationState::fixed)
        return TaskbarSnowSurfaceState::fixedVisible;
    return autoHideState ==
                   TaskbarAutoHideRegistrationState::registeredAutoHide &&
            carrierFullyExposed
        ? TaskbarSnowSurfaceState::autoHideFullyExposed
        : TaskbarSnowSurfaceState::unavailable;
}

[[nodiscard]] constexpr bool IsTaskbarSnowSurfaceVisible(
    TaskbarSnowSurfaceState state) noexcept
{
    return state == TaskbarSnowSurfaceState::fixedVisible ||
        state == TaskbarSnowSurfaceState::autoHideFullyExposed;
}

struct TaskbarFullscreenPopupEvidence
{
    bool autoHideRegistered = false;
    bool shellWindowVisible = false;
    bool hasVisibleCarrier = false;
    bool carrierFullyExposed = false;
    bool foregroundCoversDisplay = false;
    bool taskbarAboveForeground = false;
};

[[nodiscard]] constexpr bool IsExplicitTaskbarPopupAboveFullscreen(
    const TaskbarFullscreenPopupEvidence &evidence) noexcept
{
    return evidence.autoHideRegistered && evidence.shellWindowVisible &&
        evidence.hasVisibleCarrier && evidence.carrierFullyExposed &&
        evidence.foregroundCoversDisplay && evidence.taskbarAboveForeground;
}

struct TaskbarObservationValidationResult
{
    TaskbarCarrierStatus status = TaskbarCarrierStatus::invalidObservation;
    std::size_t          index = 0;

    [[nodiscard]] bool succeeded() const noexcept
    {
        return status == TaskbarCarrierStatus::success;
    }
};

// Reject contradictory Shell observations before they can become a verified
// epoch. Effective carriers are unique, one logical display has at most one
// Shell taskbar record, and Shell_TrayWnd may only belong to the current
// primary display.
[[nodiscard]] TaskbarObservationValidationResult
ValidateTaskbarGeometryObservation(
    std::span<const TaskbarGeometryRecord> records,
    std::span<const NativeDisplayRecord>   displays) noexcept;

// Order-independent equality used by the outer before/after transaction gate.
// Region metadata is part of the epoch: a stable outer HWND rectangle with a
// changed clip region must roll back rather than commit mixed geometry.
[[nodiscard]] bool TaskbarGeometrySetsEqual(
    std::span<const TaskbarGeometryRecord> first,
    std::span<const TaskbarGeometryRecord> second);

// Preserve only the Shell edge relationship that can be proven across a
// stable display identity. If an old display had a verified Shell taskbar and
// the same edge remains reserved by the new work area, the new observation
// must contain a Shell fragment on that moved/resized edge. Displays without
// an old Shell fragment and work areas equal to their monitors impose no
// continuity requirement (for example third-party appbars or disabled trays).
[[nodiscard]] bool TaskbarContinuityIsConsistentWithDisplays(
    std::span<const RECT>                previousTaskbarRects,
    std::span<const NativeDisplayRecord> previousDisplays,
    std::span<const RECT>                currentTaskbarRects,
    std::span<const NativeDisplayRecord> currentDisplays) noexcept;

// Shell_TrayWnd ownership follows the current primary display rather than a
// stable DisplayId (primary ownership can transfer and clone survivors can be
// re-identified). Every on-desktop Shell_TrayWnd rectangle must itself dock on
// the current primary; that direct geometry proof takes precedence over rcWork
// because another appbar may reserve a different edge. When no current primary
// tray is docked, a retained work-area edge rejects a missing prior Shell tray.
// With a full work area an absent or wholly off-desktop tray remains legal.
[[nodiscard]] bool PrimaryTaskbarContinuityIsConsistentWithDisplays(
    std::span<const RECT>                previousPrimaryTaskbarRects,
    std::span<const RECT>                currentPrimaryTaskbarRects,
    std::span<const NativeDisplayRecord> currentDisplays) noexcept;

// Desktop points use half-open monitor ownership: the right and bottom edges
// belong to an adjacent display (if any), never to both.
[[nodiscard]] bool DisplayContainsDesktopPoint(
    const NativeDisplayRecord &display,
    POINT                      desktopPoint) noexcept;

[[nodiscard]] Vec2 DesktopPointToLocal(
    const NativeDisplayRecord &display,
    POINT                      desktopPoint) noexcept;

// Returns the corresponding desktop position in physical pixels. The result
// remains floating-point so fractional-DIP inputs round-trip without an
// implicit pixel rounding policy.
[[nodiscard]] Vec2 LocalPointToDesktop(
    const NativeDisplayRecord &display,
    Vec2                       localPoint) noexcept;

// Projects the complete rectangle without clipping. Callers that consume
// platform rectangles must intersect with monitorRect first when clipping is
// part of their contract.
[[nodiscard]] Rect DesktopRectToLocal(
    const NativeDisplayRecord &display,
    RECT                       desktopRect) noexcept;

[[nodiscard]] std::optional<Rect> ClipDesktopRectToLocal(
    const NativeDisplayRecord &display,
    RECT                       desktopRect) noexcept;

[[nodiscard]] std::optional<DisplayLocalPoint> LocateDesktopPoint(
    std::span<const NativeDisplayRecord> displays,
    POINT                                desktopPoint) noexcept;

[[nodiscard]] DisplaySnapshot ToDisplaySnapshot(
    const NativeDisplayRecord &display) noexcept;

[[nodiscard]] std::vector<DisplaySnapshot> BuildDisplaySnapshots(
    std::span<const NativeDisplayRecord> displays);

[[nodiscard]] std::vector<DisplayTransition> BuildDisplayTransitions(
    std::span<const NativeDisplayRecord> displays);

[[nodiscard]] std::optional<Vec2> MapAcrossDisplayTransition(
    const DisplayTransition &transition,
    Vec2                     sourcePosition) noexcept;

class DisplayRegistry
{
  public:
    [[nodiscard]] static DisplayEnumerationResult EnumerateNativeDisplays();

    // Enumerates and atomically replaces the logical topology only on success.
    [[nodiscard]] DisplayEnumerationResult refresh(DisplayTopologyDiff &diff);

    // Injectable native-enumeration commit seam. Failed, empty, and entirely
    // invalid native observations never replace the last known-good topology.
    [[nodiscard]] DisplayEnumerationResult applyEnumerationResult(
        DisplayEnumerationResult result,
        DisplayTopologyDiff     &diff);

    // Injectable reconciliation seam used by deterministic, HWND-free tests.
    // Invalid records are ignored. Identical desktop rectangles are one
    // logical target, including clone/mirror paths.
    [[nodiscard]] DisplayTopologyDiff reconcile(
        std::vector<NativeDisplayRecord> observedDisplays);

    [[nodiscard]] const std::vector<NativeDisplayRecord> &records() const
        noexcept
    {
        return records_;
    }

    [[nodiscard]] std::vector<DisplayTransition> transitions() const;

    [[nodiscard]] std::vector<DisplaySnapshot> snapshots() const;

    [[nodiscard]] std::optional<DisplayLocalPoint> locateDesktopPoint(
        POINT desktopPoint) const noexcept;

  private:
    struct StableIdBinding
    {
        std::wstring key;
        DisplayId    id;
        std::uint64_t lastSeenRevision = 0;
        bool          sourceIdentity   = false;
    };

    [[nodiscard]] std::optional<DisplayId> findBoundId(
        const std::wstring &stableKey) const noexcept;
    [[nodiscard]] bool hasSourceIdentity(DisplayId id) const noexcept;
    [[nodiscard]] std::wstring preferredStableKey(DisplayId id) const;
    void touchStableKey(const std::wstring &stableKey) noexcept;
    void bindStableKey(const std::wstring &stableKey,
                       DisplayId           id,
                       bool                sourceIdentity);
    void pruneInactiveStableIds(
        std::span<const NativeDisplayRecord> activeDisplays);

    static constexpr std::size_t kMaximumDisplayRecords = 256;
    // Each display may retain one exact DisplayConfig source key and one GDI
    // fallback alias. The alias cache remains bounded across topology churn.
    static constexpr std::size_t kMaximumStableIdBindings =
        kMaximumDisplayRecords * 2;
    std::vector<NativeDisplayRecord> records_;
    std::vector<StableIdBinding>     stableIds_;
    std::uint64_t                    nextDisplayId_ = 1;
    std::uint64_t                    reconcileRevision_ = 0;
};

}  // namespace yuki::windows
