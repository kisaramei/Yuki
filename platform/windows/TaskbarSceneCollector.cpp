#include "TaskbarSceneCollector.h"

#include <dwmapi.h>
#include <shellapi.h>

#include <algorithm>
#include <cwchar>
#include <limits>
#include <optional>
#include <utility>

namespace yuki::windows
{
namespace
{
struct VisibleTaskbarObservation
{
    bool                               succeeded = false;
    DWORD                              error     = ERROR_SUCCESS;
    std::vector<RECT>                  rects;
    std::vector<RECT>                  primaryRects;
    std::vector<TaskbarGeometryRecord> geometries;
};

struct VisibleTaskbarEnumerationContext
{
    std::span<const NativeDisplayRecord> displays;
    std::vector<RECT>                    rects;
    std::vector<RECT>                    primaryRects;
    std::vector<TaskbarGeometryRecord>   geometries;
    DWORD                                error = ERROR_SUCCESS;
    TaskbarRegionDiagnostic              diagnostic;
};

class UniqueRegion
{
  public:
    explicit UniqueRegion(HRGN region) noexcept : region_(region) {}
    UniqueRegion(const UniqueRegion &)            = delete;
    UniqueRegion &operator=(const UniqueRegion &) = delete;
    ~UniqueRegion()
    {
        if (region_)
            DeleteObject(region_);
    }

    [[nodiscard]] HRGN get() const noexcept { return region_; }

    [[nodiscard]] bool close(DWORD &error) noexcept
    {
        const HRGN region = std::exchange(region_, nullptr);
        if (!region || DeleteObject(region))
            return true;
        error = GetLastError();
        if (error == ERROR_SUCCESS)
            error = ERROR_GEN_FAILURE;
        return false;
    }

  private:
    HRGN region_ = nullptr;
};

[[nodiscard]] bool RectsEqual(const RECT &first, const RECT &second) noexcept
{
    return first.left == second.left && first.top == second.top &&
           first.right == second.right && first.bottom == second.bottom;
}

[[nodiscard]] TaskbarRegionKind TaskbarRegionKindFromNative(int kind) noexcept
{
    switch (kind)
    {
    case NULLREGION:
        return TaskbarRegionKind::nullRegion;
    case SIMPLEREGION:
        return TaskbarRegionKind::simpleRegion;
    case COMPLEXREGION:
        return TaskbarRegionKind::complexRegion;
    case ERROR:
    default:
        return TaskbarRegionKind::error;
    }
}

[[nodiscard]] std::optional<DWORD> TrustedShellTaskbarProcess(
    HWND window,
    bool primary) noexcept
{
    const HWND desktopShell = GetShellWindow();
    if (window == nullptr || desktopShell == nullptr)
        return std::nullopt;
    if (primary && FindWindowW(L"Shell_TrayWnd", nullptr) != window)
        return std::nullopt;

    DWORD taskbarProcess = 0;
    DWORD shellProcess   = 0;
    if (GetWindowThreadProcessId(window, &taskbarProcess) == 0 ||
        GetWindowThreadProcessId(desktopShell, &shellProcess) == 0)
    {
        return std::nullopt;
    }
    if (taskbarProcess == 0 || taskbarProcess != shellProcess)
        return std::nullopt;
    return shellProcess;
}

void SetTaskbarRegionFailure(VisibleTaskbarEnumerationContext &context,
                             bool                              primary,
                             DWORD                             error,
                             TaskbarRegionKind                 kind,
                             TaskbarCarrierStatus              status,
                             RECT                              outerRect,
                             RECT                              localRegionRect,
                             RECT                              effectiveRect = {})
{
    context.error      = error == ERROR_SUCCESS ? ERROR_RETRY : error;
    context.diagnostic = {true,
                          primary,
                          context.error,
                          kind,
                          status,
                          outerRect,
                          localRegionRect,
                          effectiveRect};
}

[[nodiscard]] const NativeDisplayRecord *FindTaskbarDisplay(
    std::span<const NativeDisplayRecord> displays,
    DisplayId                            displayId) noexcept
{
    const auto found = std::find_if(
        displays.begin(), displays.end(), [displayId](const auto &display) {
            return display.id == displayId;
        });
    return found == displays.end() ? nullptr : &*found;
}

[[nodiscard]] UINT AppBarEdgeFromTaskbarEdge(TaskbarDockEdge edge) noexcept
{
    switch (edge)
    {
    case TaskbarDockEdge::top:
        return ABE_TOP;
    case TaskbarDockEdge::bottom:
        return ABE_BOTTOM;
    case TaskbarDockEdge::left:
        return ABE_LEFT;
    case TaskbarDockEdge::right:
        return ABE_RIGHT;
    case TaskbarDockEdge::none:
        break;
    }
    return (std::numeric_limits<UINT>::max)();
}

[[nodiscard]] bool IsWindowAboveInNativeZOrder(HWND candidate,
                                               HWND reference) noexcept
{
    if (candidate == nullptr || reference == nullptr || candidate == reference)
        return false;
    for (HWND current = GetTopWindow(nullptr); current != nullptr;
         current      = GetWindow(current, GW_HWNDNEXT))
    {
        if (current == candidate)
            return true;
        if (current == reference)
            return false;
    }
    return false;
}

[[nodiscard]] bool ForegroundCoversDisplay(
    HWND                       foreground,
    const NativeDisplayRecord &display) noexcept
{
    if (foreground == nullptr || IsWindowVisible(foreground) == FALSE ||
        IsIconic(foreground) != FALSE)
    {
        return false;
    }
    BOOL cloaked = FALSE;
    if (FAILED(DwmGetWindowAttribute(foreground,
                                     DWMWA_CLOAKED,
                                     &cloaked,
                                     static_cast<DWORD>(sizeof(cloaked)))) ||
        cloaked != FALSE)
    {
        return false;
    }
    RECT frame{};
    if (FAILED(DwmGetWindowAttribute(foreground,
                                     DWMWA_EXTENDED_FRAME_BOUNDS,
                                     &frame,
                                     static_cast<DWORD>(sizeof(frame)))))
    {
        return false;
    }

    constexpr LONG tolerance = 2;
    const RECT     monitor   = display.monitorRect;
    if (frame.left > monitor.left + tolerance ||
        frame.top > monitor.top + tolerance ||
        frame.right < monitor.right - tolerance ||
        frame.bottom < monitor.bottom - tolerance)
    {
        return false;
    }
    const LONG   intersectionLeft   = (std::max)(frame.left, monitor.left);
    const LONG   intersectionTop    = (std::max)(frame.top, monitor.top);
    const LONG   intersectionRight  = (std::min)(frame.right, monitor.right);
    const LONG   intersectionBottom = (std::min)(frame.bottom, monitor.bottom);
    const double coveredWidth       = static_cast<double>(
        (std::max)(0L, intersectionRight - intersectionLeft));
    const double coveredHeight = static_cast<double>(
        (std::max)(0L, intersectionBottom - intersectionTop));
    const double monitorWidth =
        static_cast<double>(monitor.right - monitor.left);
    const double monitorHeight =
        static_cast<double>(monitor.bottom - monitor.top);
    return monitorWidth > 0.0 && monitorHeight > 0.0 &&
           coveredWidth * coveredHeight >=
               monitorWidth * monitorHeight * 0.99;
}

[[nodiscard]] TaskbarAutoHideRegistrationState QueryTaskbarAutoHideRegistration(
    HWND                       taskbar,
    const NativeDisplayRecord &display,
    TaskbarDockEdge            edge) noexcept
{
    using State          = TaskbarAutoHideRegistrationState;
    const UINT appBarEdge = AppBarEdgeFromTaskbarEdge(edge);
    if (taskbar == nullptr ||
        appBarEdge == (std::numeric_limits<UINT>::max)())
    {
        return State::unknown;
    }

    APPBARDATA stateData{};
    stateData.cbSize = static_cast<DWORD>(sizeof(stateData));
    stateData.hWnd   = taskbar;
    if ((SHAppBarMessage(ABM_GETSTATE, &stateData) & ABS_AUTOHIDE) == 0U)
        return State::fixed;

    APPBARDATA ownerData{};
    ownerData.cbSize = static_cast<DWORD>(sizeof(ownerData));
    ownerData.uEdge  = appBarEdge;
    ownerData.rc     = display.monitorRect;
    const HWND owner =
        reinterpret_cast<HWND>(SHAppBarMessage(ABM_GETAUTOHIDEBAREX, &ownerData));
    return owner == taskbar ? State::registeredAutoHide : State::unknown;
}

struct NativeTaskbarSnowSurfaceEvidence
{
    TaskbarSnowSurfaceState snowSurfaceState =
        TaskbarSnowSurfaceState::unavailable;
    bool explicitlyVisibleAboveFullscreen = false;
};

[[nodiscard]] NativeTaskbarSnowSurfaceEvidence EvaluateNativeTaskbarSnowSurface(
    HWND                                 taskbar,
    const TaskbarGeometryRecord         &geometry,
    std::span<const NativeDisplayRecord> displays) noexcept
{
    NativeTaskbarSnowSurfaceEvidence result;
    const NativeDisplayRecord       *display =
        FindTaskbarDisplay(displays, geometry.displayId);
    const HWND foreground = GetForegroundWindow();
    const TaskbarFullscreenExposureResult exposure =
        display != nullptr
            ? EvaluateTaskbarFullscreenExposure(geometry, *display)
            : TaskbarFullscreenExposureResult{};
    const TaskbarAutoHideRegistrationState autoHideState =
        display != nullptr
            ? QueryTaskbarAutoHideRegistration(taskbar, *display, geometry.edge)
            : TaskbarAutoHideRegistrationState::unknown;
    const bool autoHideRegistered =
        autoHideState == TaskbarAutoHideRegistrationState::registeredAutoHide;
    result.snowSurfaceState = ClassifyTaskbarSnowSurface(
        autoHideState, geometry.hasCarrier, exposure.fullyExposed());
    const TaskbarFullscreenPopupEvidence evidence{
        autoHideRegistered,
        IsWindowVisible(taskbar) != FALSE,
        geometry.hasCarrier,
        exposure.fullyExposed(),
        display != nullptr && ForegroundCoversDisplay(foreground, *display),
        IsWindowAboveInNativeZOrder(taskbar, foreground)};
    result.explicitlyVisibleAboveFullscreen =
        result.snowSurfaceState ==
            TaskbarSnowSurfaceState::autoHideFullyExposed &&
        IsExplicitTaskbarPopupAboveFullscreen(evidence);
    return result;
}

BOOL CALLBACK EnumerateVisibleTaskbarWindow(HWND window, LPARAM contextValue)
{
    if (!IsWindowVisible(window))
        return TRUE;

    auto &context =
        *reinterpret_cast<VisibleTaskbarEnumerationContext *>(contextValue);
    wchar_t className[64] = {};
    if (GetClassNameW(window, className, ARRAYSIZE(className)) == 0)
    {
        const DWORD error = GetLastError();
        context.error     = error == ERROR_SUCCESS ? ERROR_GEN_FAILURE : error;
        return FALSE;
    }
    const bool primary = std::wcscmp(className, L"Shell_TrayWnd") == 0;
    const bool secondary =
        std::wcscmp(className, L"Shell_SecondaryTrayWnd") == 0;
    if (!primary && !secondary)
        return TRUE;

    const std::optional<DWORD> shellProcessBefore =
        TrustedShellTaskbarProcess(window, primary);
    if (!shellProcessBefore.has_value())
    {
        SetTaskbarRegionFailure(context,
                                primary,
                                ERROR_RETRY,
                                TaskbarRegionKind::error,
                                TaskbarCarrierStatus::regionError,
                                {},
                                {});
        return FALSE;
    }

    RECT outerBefore = {};
    if (!GetWindowRect(window, &outerBefore))
    {
        const DWORD error = GetLastError();
        SetTaskbarRegionFailure(
            context,
            primary,
            error == ERROR_SUCCESS ? ERROR_GEN_FAILURE : error,
            TaskbarRegionKind::error,
            TaskbarCarrierStatus::regionError,
            outerBefore,
            {});
        return FALSE;
    }

    UniqueRegion region(CreateRectRgn(0, 0, 0, 0));
    if (!region.get())
    {
        const DWORD error = GetLastError();
        SetTaskbarRegionFailure(
            context,
            primary,
            error == ERROR_SUCCESS ? ERROR_NOT_ENOUGH_MEMORY : error,
            TaskbarRegionKind::error,
            TaskbarCarrierStatus::regionError,
            outerBefore,
            {});
        return FALSE;
    }

    const int               nativeRegionKind = GetWindowRgn(window, region.get());
    const TaskbarRegionKind rawRegionKind =
        TaskbarRegionKindFromNative(nativeRegionKind);
    std::optional<RECT> nativeSimpleBounds;
    DWORD               regionError = ERROR_SUCCESS;
    if (nativeRegionKind == SIMPLEREGION)
    {
        RECT      localRegion{};
        const int boxKind = GetRgnBox(region.get(), &localRegion);
        if (boxKind == SIMPLEREGION)
            nativeSimpleBounds = localRegion;
        else
            regionError = ERROR_INVALID_DATA;
    }
    else if (nativeRegionKind != ERROR && nativeRegionKind != NULLREGION &&
             nativeRegionKind != COMPLEXREGION)
    {
        regionError = ERROR_INVALID_DATA;
    }
    DWORD deleteError = ERROR_SUCCESS;
    if (!region.close(deleteError) && regionError == ERROR_SUCCESS)
        regionError = deleteError;

    RECT outerAfter = {};
    if (!GetWindowRect(window, &outerAfter))
    {
        const DWORD error = GetLastError();
        SetTaskbarRegionFailure(
            context,
            primary,
            error == ERROR_SUCCESS ? ERROR_GEN_FAILURE : error,
            rawRegionKind,
            TaskbarCarrierStatus::regionError,
            outerBefore,
            nativeSimpleBounds.value_or(RECT{}));
        return FALSE;
    }
    if (!RectsEqual(outerBefore, outerAfter))
    {
        SetTaskbarRegionFailure(context,
                                primary,
                                ERROR_RETRY,
                                rawRegionKind,
                                TaskbarCarrierStatus::regionError,
                                outerAfter,
                                nativeSimpleBounds.value_or(RECT{}));
        return FALSE;
    }
    const std::optional<DWORD> shellProcessAfter =
        TrustedShellTaskbarProcess(window, primary);
    if (!shellProcessAfter.has_value() ||
        shellProcessAfter != shellProcessBefore)
    {
        SetTaskbarRegionFailure(context,
                                primary,
                                ERROR_RETRY,
                                rawRegionKind,
                                TaskbarCarrierStatus::regionError,
                                outerAfter,
                                nativeSimpleBounds.value_or(RECT{}));
        return FALSE;
    }

    const TaskbarRegionResolution resolvedRegion =
        ResolveShellTaskbarRegion(outerAfter,
                                  nativeRegionKind,
                                  nativeSimpleBounds,
                                  true,
                                  regionError == ERROR_SUCCESS);
    const TaskbarRegionKind regionKind  = resolvedRegion.kind;
    const RECT              localRegion = resolvedRegion.localRegionRect;
    if (!resolvedRegion.succeeded())
    {
        SetTaskbarRegionFailure(
            context,
            primary,
            regionError == ERROR_SUCCESS ? ERROR_INVALID_DATA : regionError,
            rawRegionKind,
            resolvedRegion.status,
            outerAfter,
            nativeSimpleBounds.value_or(RECT{}));
        return FALSE;
    }

    const TaskbarCarrierGeometryResult carrier = EvaluateTaskbarCarrierGeometry(
        outerAfter, localRegion, regionKind, context.displays);
    if (!carrier.succeeded())
    {
        SetTaskbarRegionFailure(context,
                                primary,
                                ERROR_RETRY,
                                regionKind,
                                carrier.status,
                                outerAfter,
                                localRegion,
                                carrier.effectiveRect);
        return FALSE;
    }

    context.rects.push_back(outerAfter);
    if (primary)
        context.primaryRects.push_back(outerAfter);
    TaskbarGeometryRecord geometry{primary,
                                   outerAfter,
                                   regionKind,
                                   localRegion,
                                   carrier.effectiveRect,
                                   carrier.displayId,
                                   carrier.edge,
                                   carrier.hasCarrier,
                                   false};
    const NativeTaskbarSnowSurfaceEvidence snowSurface =
        EvaluateNativeTaskbarSnowSurface(window, geometry, context.displays);
    geometry.snowSurfaceState = snowSurface.snowSurfaceState;
    geometry.explicitlyVisibleAboveFullscreen =
        snowSurface.explicitlyVisibleAboveFullscreen;
    context.geometries.push_back(geometry);
    return TRUE;
}

[[nodiscard]] VisibleTaskbarObservation EnumerateVisibleTaskbarRects(
    std::span<const NativeDisplayRecord> displays,
    TaskbarRegionDiagnostic             &diagnostic)
{
    VisibleTaskbarEnumerationContext context;
    context.displays = displays;
    SetLastError(ERROR_SUCCESS);
    const BOOL succeeded = EnumWindows(
        EnumerateVisibleTaskbarWindow, reinterpret_cast<LPARAM>(&context));

    VisibleTaskbarObservation result;
    result.succeeded = succeeded != FALSE;
    result.error     = result.succeeded
                           ? ERROR_SUCCESS
                           : (context.error != ERROR_SUCCESS ? context.error
                                                             : GetLastError());
    if (!result.succeeded && result.error == ERROR_SUCCESS)
        result.error = ERROR_GEN_FAILURE;
    result.rects        = std::move(context.rects);
    result.primaryRects = std::move(context.primaryRects);
    result.geometries   = std::move(context.geometries);
    diagnostic          = context.diagnostic;
    if (result.succeeded)
    {
        const TaskbarObservationValidationResult validation =
            ValidateTaskbarGeometryObservation(result.geometries, displays);
        if (!validation.succeeded())
        {
            result.succeeded = false;
            result.error     = ERROR_RETRY;
            if (validation.index < result.geometries.size())
            {
                const TaskbarGeometryRecord &geometry =
                    result.geometries[validation.index];
                diagnostic = {true,
                              geometry.primary,
                              ERROR_RETRY,
                              geometry.regionKind,
                              validation.status,
                              geometry.outerRect,
                              geometry.localRegionRect,
                              geometry.effectiveCarrierRect};
            }
        }
    }
    return result;
}

[[nodiscard]] const wchar_t *VerifiedObstacleFailureName(
    VerifiedObstacleFailure failure) noexcept
{
    switch (failure)
    {
    case VerifiedObstacleFailure::none:
        return L"none";
    case VerifiedObstacleFailure::beforeEnumeration:
        return L"before_enumeration";
    case VerifiedObstacleFailure::beforeGeometry:
        return L"before_geometry";
    case VerifiedObstacleFailure::afterEnumeration:
        return L"after_enumeration";
    case VerifiedObstacleFailure::afterGeometry:
        return L"after_geometry";
    case VerifiedObstacleFailure::changedDuringCapture:
        return L"changed_during_capture";
    case VerifiedObstacleFailure::continuity:
        return L"continuity";
    case VerifiedObstacleFailure::primaryContinuity:
        return L"primary_continuity";
    }
    return L"unknown";
}

[[nodiscard]] const wchar_t *TaskbarRegionKindName(
    TaskbarRegionKind kind) noexcept
{
    switch (kind)
    {
    case TaskbarRegionKind::error:
        return L"error";
    case TaskbarRegionKind::nullRegion:
        return L"null";
    case TaskbarRegionKind::simpleRegion:
        return L"simple";
    case TaskbarRegionKind::complexRegion:
        return L"complex";
    case TaskbarRegionKind::implicitRectangle:
        return L"implicit_rect";
    }
    return L"unknown";
}

[[nodiscard]] const wchar_t *TaskbarRegionSourceName(
    TaskbarRegionKind kind) noexcept
{
    return kind == TaskbarRegionKind::implicitRectangle ? L"shell_implicit_rect"
                                                        : L"window_region";
}

[[nodiscard]] const wchar_t *TaskbarCarrierStatusName(
    TaskbarCarrierStatus status) noexcept
{
    switch (status)
    {
    case TaskbarCarrierStatus::success:
        return L"success";
    case TaskbarCarrierStatus::regionError:
        return L"region_error";
    case TaskbarCarrierStatus::nullRegion:
        return L"null_region";
    case TaskbarCarrierStatus::complexRegion:
        return L"complex_region";
    case TaskbarCarrierStatus::invalidOuter:
        return L"invalid_outer";
    case TaskbarCarrierStatus::emptyRegion:
        return L"empty_region";
    case TaskbarCarrierStatus::regionOutOfBounds:
        return L"region_out_of_bounds";
    case TaskbarCarrierStatus::noMonitor:
        return L"no_monitor";
    case TaskbarCarrierStatus::multipleMonitors:
        return L"multiple_monitors";
    case TaskbarCarrierStatus::notFullSpanEdge:
        return L"not_full_span_edge";
    case TaskbarCarrierStatus::offscreenEdgeReserved:
        return L"offscreen_edge_reserved";
    case TaskbarCarrierStatus::duplicateEffectiveCarrier:
        return L"duplicate_effective_carrier";
    case TaskbarCarrierStatus::duplicateDisplayRecord:
        return L"duplicate_display_record";
    case TaskbarCarrierStatus::duplicatePrimary:
        return L"duplicate_primary";
    case TaskbarCarrierStatus::invalidPrimaryOwner:
        return L"invalid_primary_owner";
    case TaskbarCarrierStatus::invalidObservation:
        return L"invalid_observation";
    }
    return L"unknown";
}

[[nodiscard]] const wchar_t *TaskbarSnowSurfaceStateName(
    TaskbarSnowSurfaceState state) noexcept
{
    switch (state)
    {
    case TaskbarSnowSurfaceState::unavailable:
        return L"unavailable";
    case TaskbarSnowSurfaceState::fixedVisible:
        return L"fixed_visible";
    case TaskbarSnowSurfaceState::autoHideFullyExposed:
        return L"autohide_exposed";
    }
    return L"unknown";
}

[[nodiscard]] const wchar_t *TaskbarDockEdgeName(TaskbarDockEdge edge) noexcept
{
    switch (edge)
    {
    case TaskbarDockEdge::none:
        return L"none";
    case TaskbarDockEdge::top:
        return L"top";
    case TaskbarDockEdge::bottom:
        return L"bottom";
    case TaskbarDockEdge::left:
        return L"left";
    case TaskbarDockEdge::right:
        return L"right";
    }
    return L"unknown";
}

[[nodiscard]] TaskbarRegionDiagnostic DiagnosticFromGeometry(
    const TaskbarGeometryRecord &geometry)
{
    return {true,
            geometry.primary,
            ERROR_SUCCESS,
            geometry.regionKind,
            TaskbarCarrierStatus::success,
            geometry.outerRect,
            geometry.localRegionRect,
            geometry.effectiveCarrierRect};
}

[[nodiscard]] std::uint64_t TaskbarGeometryFingerprint(
    std::span<const TaskbarGeometryRecord> geometries)
{
    constexpr std::uint64_t offset = 14695981039346656037ULL;
    constexpr std::uint64_t prime  = 1099511628211ULL;
    const auto mix = [](std::uint64_t hash, std::uint64_t value) noexcept {
        return (hash ^ value) * prime;
    };
    const auto coordinate = [](LONG value) noexcept {
        return static_cast<std::uint64_t>(static_cast<std::int64_t>(value));
    };

    std::vector<std::uint64_t> records;
    records.reserve(geometries.size());
    for (const TaskbarGeometryRecord &geometry : geometries)
    {
        std::uint64_t hash = offset;
        hash               = mix(hash, geometry.primary ? 1u : 0u);
        hash               = mix(hash, coordinate(geometry.outerRect.left));
        hash               = mix(hash, coordinate(geometry.outerRect.top));
        hash               = mix(hash, coordinate(geometry.outerRect.right));
        hash               = mix(hash, coordinate(geometry.outerRect.bottom));
        hash               = mix(hash, static_cast<std::uint64_t>(geometry.regionKind));
        hash               = mix(hash, coordinate(geometry.localRegionRect.left));
        hash               = mix(hash, coordinate(geometry.localRegionRect.top));
        hash               = mix(hash, coordinate(geometry.localRegionRect.right));
        hash               = mix(hash, coordinate(geometry.localRegionRect.bottom));
        hash = mix(hash, coordinate(geometry.effectiveCarrierRect.left));
        hash = mix(hash, coordinate(geometry.effectiveCarrierRect.top));
        hash = mix(hash, coordinate(geometry.effectiveCarrierRect.right));
        hash = mix(hash, coordinate(geometry.effectiveCarrierRect.bottom));
        hash = mix(hash, geometry.displayId.value);
        hash = mix(hash, static_cast<std::uint64_t>(geometry.edge));
        hash = mix(hash, geometry.hasCarrier ? 1u : 0u);
        hash = mix(hash, geometry.explicitlyVisibleAboveFullscreen ? 1u : 0u);
        hash = mix(hash, static_cast<std::uint64_t>(geometry.snowSurfaceState));
        records.push_back(hash);
    }
    std::sort(records.begin(), records.end());

    std::uint64_t fingerprint = mix(offset, geometries.size());
    for (const std::uint64_t record : records)
        fingerprint = mix(fingerprint, record);
    return fingerprint;
}

[[nodiscard]] TaskbarCarrierLogContext TaskbarCarrierContextFrom(
    const VerifiedObstacleCapture &capture) noexcept
{
    const std::size_t carrierCount =
        capture.currentTaskbarsVerified
            ? static_cast<std::size_t>(std::count_if(
                  capture.taskbarGeometries.begin(),
                  capture.taskbarGeometries.end(),
                  [](const auto &geometry) {
                      return IsTaskbarSnowSurfaceVisible(
                          geometry.snowSurfaceState);
                  }))
            : 0;
    return {capture.captureSequence,
            capture.fingerprint,
            carrierCount,
            capture.error,
            !capture.currentTaskbarsVerified,
            VerifiedObstacleFailureName(capture.failure)};
}
}  // namespace

void TaskbarSceneCollector::reset() noexcept
{
    systemObstacles_.clear();
    verifiedTaskbarRects_.clear();
    verifiedPrimaryTaskbarRects_.clear();
    verifiedObservedCount_ = 0;
    readiness_             = {};
    lastUpdate_            = {};
    carrierLogContext_     = {};
    lastPeriodicRegionFingerprint_.reset();
    eventGate_.clear();
}

std::uint64_t TaskbarSceneCollector::logRegionCapture(
    const wchar_t                         *context,
    std::span<const TaskbarGeometryRecord> geometries,
    std::uint64_t                           fingerprint,
    WindowsLogger                         &logger)
{
    const bool periodic = std::wcscmp(context, L"periodic") == 0;
    if (periodic && lastPeriodicRegionFingerprint_ == fingerprint)
        return lastPeriodicRegionSequence_;

    const std::uint64_t capture = ++regionCaptureSequence_;
    if (periodic)
    {
        lastPeriodicRegionFingerprint_ = fingerprint;
        lastPeriodicRegionSequence_ = capture;
    }
    if (geometries.empty())
    {
        logger.write(
            L"taskbar_region session=%llu capture=%llu index=0 total=0 "
            L"stage=verified context=%ls source=none class=none kind=none "
            L"status=empty error=0 carrier=0 edge=none "
            L"snow_surface=unavailable fullscreen_popup=0 "
            L"outer=(0,0)-(0,0) local=(0,0)-(0,0) "
            L"effective=(0,0)-(0,0) inset=(0,0,0,0) display=0",
            static_cast<unsigned long long>(logger.sessionToken()),
            static_cast<unsigned long long>(capture),
            context);
        return capture;
    }

    for (std::size_t index = 0; index < geometries.size(); ++index)
    {
        const TaskbarGeometryRecord &geometry = geometries[index];
        const LONG outerWidth =
            geometry.outerRect.right - geometry.outerRect.left;
        const LONG outerHeight =
            geometry.outerRect.bottom - geometry.outerRect.top;
        logger.write(
            L"taskbar_region session=%llu capture=%llu index=%zu total=%zu "
            L"stage=verified context=%ls source=%ls class=%ls "
            L"kind=%ls status=success error=0 carrier=%u edge=%ls "
            L"snow_surface=%ls fullscreen_popup=%u "
            L"outer=(%ld,%ld)-(%ld,%ld) "
            L"local=(%ld,%ld)-(%ld,%ld) "
            L"effective=(%ld,%ld)-(%ld,%ld) inset=(%ld,%ld,%ld,%ld) "
            L"display=%llu",
            static_cast<unsigned long long>(logger.sessionToken()),
            static_cast<unsigned long long>(capture),
            index,
            geometries.size(),
            context,
            TaskbarRegionSourceName(geometry.regionKind),
            geometry.primary ? L"primary" : L"secondary",
            TaskbarRegionKindName(geometry.regionKind),
            geometry.hasCarrier ? 1u : 0u,
            TaskbarDockEdgeName(geometry.edge),
            TaskbarSnowSurfaceStateName(geometry.snowSurfaceState),
            geometry.explicitlyVisibleAboveFullscreen ? 1u : 0u,
            geometry.outerRect.left,
            geometry.outerRect.top,
            geometry.outerRect.right,
            geometry.outerRect.bottom,
            geometry.localRegionRect.left,
            geometry.localRegionRect.top,
            geometry.localRegionRect.right,
            geometry.localRegionRect.bottom,
            geometry.effectiveCarrierRect.left,
            geometry.effectiveCarrierRect.top,
            geometry.effectiveCarrierRect.right,
            geometry.effectiveCarrierRect.bottom,
            geometry.localRegionRect.left,
            geometry.localRegionRect.top,
            outerWidth - geometry.localRegionRect.right,
            outerHeight - geometry.localRegionRect.bottom,
            static_cast<unsigned long long>(geometry.displayId.value));
    }
    return capture;
}

VerifiedObstacleCapture TaskbarSceneCollector::captureVerifiedObstacles(
    std::span<const NativeDisplayRecord> displays,
    std::span<const NativeDisplayRecord> previousDisplays,
    const wchar_t                       *logContext,
    WindowsLogger                       &logger)
{
    VerifiedObstacleCapture capture;
    TaskbarRegionDiagnostic beforeDiagnostic;
    const VisibleTaskbarObservation before =
        EnumerateVisibleTaskbarRects(displays, beforeDiagnostic);
    capture.beforeTaskbarCount = before.rects.size();
    if (!before.succeeded)
    {
        capture.error            = before.error;
        capture.failure          = VerifiedObstacleFailure::beforeEnumeration;
        capture.regionDiagnostic = beforeDiagnostic;
        return capture;
    }
    if (!TaskbarRectsAreConsistentWithDisplays(before.rects, displays))
    {
        capture.error   = ERROR_RETRY;
        capture.failure = VerifiedObstacleFailure::beforeGeometry;
        return capture;
    }

    TaskbarRegionDiagnostic afterDiagnostic;
    const VisibleTaskbarObservation after =
        EnumerateVisibleTaskbarRects(displays, afterDiagnostic);
    capture.afterTaskbarCount = after.rects.size();
    if (!after.succeeded)
    {
        capture.error            = after.error;
        capture.failure          = VerifiedObstacleFailure::afterEnumeration;
        capture.regionDiagnostic = afterDiagnostic;
        return capture;
    }
    if (!TaskbarRectsAreConsistentWithDisplays(after.rects, displays))
    {
        capture.error   = ERROR_RETRY;
        capture.failure = VerifiedObstacleFailure::afterGeometry;
        return capture;
    }
    if (!TaskbarGeometrySetsEqual(before.geometries, after.geometries))
    {
        capture.error   = ERROR_RETRY;
        capture.failure = VerifiedObstacleFailure::changedDuringCapture;
        if (!after.geometries.empty())
            capture.regionDiagnostic =
                DiagnosticFromGeometry(after.geometries.front());
        return capture;
    }

    capture.currentTaskbarsVerified = true;
    capture.taskbarRects            = after.rects;
    capture.primaryTaskbarRects     = after.primaryRects;
    capture.taskbarGeometries       = after.geometries;
    capture.fingerprint =
        TaskbarGeometryFingerprint(capture.taskbarGeometries);
    capture.systemObstacles.reserve(capture.taskbarGeometries.size());
    for (const TaskbarGeometryRecord &taskbar : capture.taskbarGeometries)
    {
        if (!IsTaskbarSnowSurfaceVisible(taskbar.snowSurfaceState))
            continue;
        capture.systemObstacles.push_back(
            {1U,
             taskbar.displayId,
             taskbar.effectiveCarrierRect,
             true,
             taskbar.explicitlyVisibleAboveFullscreen});
    }
    capture.captureSequence =
        logRegionCapture(logContext, capture.taskbarGeometries,
                         capture.fingerprint, logger);

    if (!TaskbarContinuityIsConsistentWithDisplays(verifiedTaskbarRects_,
                                                   previousDisplays,
                                                   after.rects,
                                                   displays))
    {
        capture.error   = ERROR_RETRY;
        capture.failure = VerifiedObstacleFailure::continuity;
        if (!after.geometries.empty())
            capture.regionDiagnostic =
                DiagnosticFromGeometry(after.geometries.front());
        return capture;
    }
    if (!PrimaryTaskbarContinuityIsConsistentWithDisplays(
            verifiedPrimaryTaskbarRects_, after.primaryRects, displays))
    {
        capture.error   = ERROR_RETRY;
        capture.failure = VerifiedObstacleFailure::primaryContinuity;
        if (!after.geometries.empty())
            capture.regionDiagnostic =
                DiagnosticFromGeometry(after.geometries.front());
        return capture;
    }

    capture.succeeded = true;
    return capture;
}

void TaskbarSceneCollector::logVerifiedObstacleFailure(
    const wchar_t                 *stage,
    const VerifiedObstacleCapture &capture,
    std::size_t                    displayCount,
    const wchar_t                 *action,
    bool                           epochValid,
    WindowsLogger                 &logger)
{
    ++geometryMismatchCount_;
    const TaskbarRegionDiagnostic &region = capture.regionDiagnostic;
    const LONG outerWidth = region.outerRect.right - region.outerRect.left;
    const LONG outerHeight = region.outerRect.bottom - region.outerRect.top;
    logger.write(
        L"WARNING: taskbar_geometry stage=%ls status=%ls error=%lu "
        L"before_observed=%zu after_observed=%zu displays=%zu "
        L"scene_epoch_valid=%u mismatch=%llu action=%ls "
        L"region_source=%ls region_class=%ls region_kind=%ls "
        L"region_status=%ls region_error=%lu "
        L"region_outer=(%ld,%ld)-(%ld,%ld) "
        L"region_local=(%ld,%ld)-(%ld,%ld) "
        L"region_effective=(%ld,%ld)-(%ld,%ld) "
        L"region_inset=(%ld,%ld,%ld,%ld)",
        stage,
        VerifiedObstacleFailureName(capture.failure),
        capture.error,
        capture.beforeTaskbarCount,
        capture.afterTaskbarCount,
        displayCount,
        epochValid ? 1u : 0u,
        static_cast<unsigned long long>(geometryMismatchCount_),
        action,
        region.available ? TaskbarRegionSourceName(region.kind) : L"none",
        region.available ? (region.primary ? L"primary" : L"secondary")
                         : L"none",
        TaskbarRegionKindName(region.kind),
        TaskbarCarrierStatusName(region.status),
        region.error,
        region.outerRect.left,
        region.outerRect.top,
        region.outerRect.right,
        region.outerRect.bottom,
        region.localRegionRect.left,
        region.localRegionRect.top,
        region.localRegionRect.right,
        region.localRegionRect.bottom,
        region.effectiveRect.left,
        region.effectiveRect.top,
        region.effectiveRect.right,
        region.effectiveRect.bottom,
        region.localRegionRect.left,
        region.localRegionRect.top,
        outerWidth - region.localRegionRect.right,
        outerHeight - region.localRegionRect.bottom);
}

void TaskbarSceneCollector::commitTopologyObstacles(
    bool                     topologyChanged,
    VerifiedObstacleCapture &&capture,
    std::uint64_t            nowMs)
{
    lastUpdate_ = readiness_.topologyCommitted(topologyChanged,
                                               capture.currentTaskbarsVerified,
                                               capture.succeeded,
                                               capture.taskbarRects.size(),
                                               capture.fingerprint);
    carrierLogContext_ = TaskbarCarrierContextFrom(capture);
    systemObstacles_   = std::move(capture.systemObstacles);
    if (lastUpdate_.useCurrentCapture)
    {
        verifiedTaskbarRects_ = std::move(capture.taskbarRects);
        verifiedPrimaryTaskbarRects_ =
            std::move(capture.primaryTaskbarRects);
    }
    else
    {
        verifiedTaskbarRects_.clear();
        verifiedPrimaryTaskbarRects_.clear();
    }
    verifiedObservedCount_ = readiness_.observed();
    lastCaptureAtMs_       = nowMs;
    eventGate_.clear();
}

void TaskbarSceneCollector::logCarrierState(
    std::uint64_t                  sequence,
    const wchar_t                 *status,
    const wchar_t                 *source,
    const TaskbarCarrierLogContext &context,
    WindowsLogger                 &logger) const
{
    logger.write(
        L"taskbar_carrier_state session=%llu sequence=%llu generation=%llu "
        L"status=%ls source=%ls observed=%zu taskbar_carriers=%zu "
        L"stale=0 error_carrier=%u fingerprint=%016llX "
        L"capture=%llu failure=%ls error=%lu",
        static_cast<unsigned long long>(logger.sessionToken()),
        static_cast<unsigned long long>(sequence),
        static_cast<unsigned long long>(readiness_.generation()),
        status,
        source,
        readiness_.observed(),
        context.carrierCount,
        context.errorCarrier ? 1u : 0u,
        static_cast<unsigned long long>(context.fingerprint),
        static_cast<unsigned long long>(context.captureSequence),
        context.failure,
        context.error);
}

void TaskbarSceneCollector::logCommittedCarrierState(
    std::uint64_t  committedSequence,
    WindowsLogger &logger) const
{
    logCarrierState(committedSequence,
                    readinessStateName(),
                    L"topology_commit",
                    carrierLogContext_,
                    logger);
}

bool TaskbarSceneCollector::refreshForCurrentTopology(
    std::span<const NativeDisplayRecord> displays,
    std::uint64_t                        committedSequence,
    std::uint64_t                        observedAtMs,
    bool                                 epochValid,
    WindowsLogger                       &logger)
{
    VerifiedObstacleCapture verifiedObstacles =
        captureVerifiedObstacles(displays, displays, L"periodic", logger);
    const TaskbarSceneUpdate taskbarUpdate =
        readiness_.periodicCapture(verifiedObstacles.currentTaskbarsVerified,
                                   verifiedObstacles.succeeded,
                                   verifiedObstacles.taskbarRects.size(),
                                   verifiedObstacles.fingerprint);
    const TaskbarCarrierLogContext carrierContext =
        TaskbarCarrierContextFrom(verifiedObstacles);

    systemObstacles_ = std::move(verifiedObstacles.systemObstacles);
    if (taskbarUpdate.useCurrentCapture)
    {
        verifiedTaskbarRects_ = std::move(verifiedObstacles.taskbarRects);
        verifiedPrimaryTaskbarRects_ =
            std::move(verifiedObstacles.primaryTaskbarRects);
    }
    else
    {
        verifiedTaskbarRects_.clear();
        verifiedPrimaryTaskbarRects_.clear();
    }
    verifiedObservedCount_ = readiness_.observed();
    carrierLogContext_     = carrierContext;
    lastCaptureAtMs_       = observedAtMs;
    eventGate_.clear();

    if (!verifiedObstacles.succeeded)
    {
        logVerifiedObstacleFailure(L"periodic",
                                   verifiedObstacles,
                                   displays.size(),
                                   L"taskbar_pending",
                                   epochValid,
                                   logger);
        logCarrierState(
            committedSequence, L"pending", L"periodic", carrierContext, logger);
    }
    else if (taskbarUpdate.recovered())
    {
        logCarrierState(committedSequence,
                        L"recovered",
                        L"periodic",
                        carrierContext,
                        logger);
    }
    else if (taskbarUpdate.captureChanged())
    {
        logCarrierState(
            committedSequence, L"ready", L"periodic", carrierContext, logger);
    }
    return verifiedObstacles.succeeded;
}

TaskbarSnapshotHealth TaskbarSceneCollector::snapshotHealth() const noexcept
{
    return readiness_.state() == TaskbarSceneState::ready
               ? TaskbarSnapshotHealth::ready
               : TaskbarSnapshotHealth::pending;
}

std::vector<DisplayTaskbarSceneState> TaskbarSceneCollector::displayStates(
    std::span<const NativeDisplayRecord> displays) const
{
    std::vector<DisplayTaskbarSceneState> states;
    states.reserve(displays.size());
    const TaskbarSnapshotHealth health = snapshotHealth();
    for (const NativeDisplayRecord &display : displays)
        states.push_back({display.id, health});
    return states;
}

const wchar_t *TaskbarSceneCollector::readinessStateName() const noexcept
{
    return readiness_.state() == TaskbarSceneState::ready ? L"ready"
                                                          : L"pending";
}

bool TaskbarSceneCollector::isCoherent() const noexcept
{
    const bool countsAreCoherent =
        carrierLogContext_.carrierCount <= readiness_.observed();
    const bool fingerprintIsCurrent =
        carrierLogContext_.fingerprint == readiness_.fingerprint();
    const bool errorIsSafe =
        !carrierLogContext_.errorCarrier ||
        (readiness_.state() == TaskbarSceneState::pending &&
         readiness_.observed() == 0 && carrierLogContext_.carrierCount == 0 &&
         carrierLogContext_.fingerprint == 0);
    return countsAreCoherent && fingerprintIsCurrent && errorIsSafe;
}

}  // namespace yuki::windows
