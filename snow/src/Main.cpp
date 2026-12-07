// Main.cpp : 定义应用程序的入口点。

#include "framework.h"
#include "snow.h"
#include "AppSettings.h"
#include "D2DParticleRenderer.h"
#include "DisplayRefreshRetry.h"
#include "DisplayRegistry.h"
#include "DreamySnowRenderer.h"
#include "FullscreenPausePolicy.h"
#include "LegacySceneAdapter.h"
#include "TaskbarSceneReadiness.h"
#include "ThemeConsoleWindow.h"
#include "UpdateChecker.h"
#include "WindowSceneProvider.h"
#include "yuki/config/SnowConfig.h"
#include "yuki/dreamy/DreamySnowEngine.h"
#include "yuki/scene/SceneTracker.h"
#include "yuki/scene/WindowScene.h"
#include "yuki/simulation/FixedStepScheduler.h"
#include "yuki/simulation/SnowSimulation.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <wtsapi32.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <cwchar>
#include <limits>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dcomp.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "wtsapi32.lib")

// --- 托盘图标相关的定义 ---
#define WM_TRAYICON             (WM_USER + 1)
#define WM_OPEN_SETTINGS_REMOTE (WM_USER + 2)
#define ID_TRAY_ICON            1001
#define IDM_TRAY_EXIT           1002
#define IDT_TIMER_SNOW          1004
#define IDT_TIMER_DISPLAY_RETRY 1005
#define IDT_TIMER_WINDOW_SCENE  1006

using SteadyClock = std::chrono::steady_clock;

// M2 core/platform pipeline. The renderer only receives immutable RenderFrame
// data and owns all Direct2D device resources.
yuki::SnowConfig                    g_snowConfig;
yuki::SceneTracker                  g_sceneTracker;
yuki::SnowSimulation                g_simulation;
yuki::FixedStepScheduler            g_fixedStepScheduler;
yuki::windows::LegacySceneAdapter   g_sceneAdapter;
yuki::TrackedScene                   g_trackedScene;
SteadyClock::time_point              g_previousFrameTime = {};
bool                                 g_hasPreviousFrameTime = false;

#define MAX_LOADSTRING 100

// 全局变量:
HINSTANCE             hInst;
WCHAR                 szTitle[MAX_LOADSTRING];
WCHAR                 szWindowClass[MAX_LOADSTRING];
std::vector<yuki::windows::SystemSceneObstacle> g_systemSceneObstacles;
NOTIFYICONDATA g_nid = {};  // --- 露露叶新增：托盘图标数据结构 ---

struct OverlayWindow
{
    yuki::DisplayId                    displayId;
    HWND                               window = nullptr;
    yuki::windows::D2DParticleRenderer renderer;
    yuki::RenderFrame                  frame;
    yuki::windows::DreamySnowRenderer  dreamyRenderer;
    yuki::DreamyRenderFrame            dreamyFrame;
    bool                               suppressedCleared = false;
};

yuki::windows::DisplayRegistry              g_displayRegistry;
std::vector<std::unique_ptr<OverlayWindow>> g_overlays;
HWND                                         g_controllerWindow = nullptr;
yuki::windows::D2DParticleRendererStats      g_retiredRendererStats;
std::unique_ptr<yuki::windows::WindowSceneProvider> g_windowSceneProvider;
yuki::WindowSceneSnapshot                    g_windowSceneSnapshot;
std::uint64_t                                 g_windowSceneCaptureCount = 0;
std::uint64_t                                 g_windowSceneFailureCount = 0;
std::atomic<std::uint64_t>                    g_windowSceneEventWakeCount{0};
std::size_t                                   g_windowSceneWindowCount = 0;
std::size_t                                   g_windowSceneFragmentCount = 0;
std::size_t                                   g_windowSceneVisibleSpanCount = 0;
std::uint64_t                                 g_windowSceneHookStartCount = 0;
std::uint64_t                                 g_windowSceneHookStopCount = 0;
bool                                          g_windowSceneHookActive = false;
std::size_t                                   g_windowSceneFinalIdentityBindings = 0;
std::size_t                                   g_windowSceneFinalQueuedHints = 0;
std::uint64_t                                 g_lastTaskbarSceneCaptureAtMs = 0;
yuki::windows::TaskbarEventRefreshGate        g_taskbarEventRefreshGate;

struct AppOptions
{
    bool          hasRandomSeed      = false;
    std::uint32_t randomSeed         = 0;
    std::uint32_t soakSeconds        = 0;
    bool          showM3DebugOverlay = false;
    bool          legacySnow         = false;
    bool          silentStart        = false;
    std::uint32_t quitAfterSeconds   = 0;

    [[nodiscard]] bool IsM1Soak() const noexcept { return soakSeconds > 0; }
    [[nodiscard]] bool useDreamyMode() const noexcept
    {
        return !IsM1Soak() && !legacySnow;
    }
};

struct FrameStatistics
{
    LARGE_INTEGER frequency       = {};
    std::uint64_t frameCount      = 0;
    double        totalWorkMs     = 0.0;
    double        maximumWorkMs   = 0.0;
    ULONGLONG     intervalStartMs = 0;
    ULONGLONG     previousTickMs  = 0;
    ULONGLONG     maximumTickMs   = 0;
};

AppOptions                 g_appOptions;
yuki::DreamySnowEngine     g_dreamyEngine;
yuki::windows::AppSettings g_appSettings;
yuki::windows::AppSettings g_savedSettingsBaseline;
std::filesystem::path             g_settingsPath;
yuki::windows::ThemeConsoleWindow g_themeConsole;
yuki::windows::AsyncUpdateCoordinator g_updateCoordinator;
bool                              g_sessionLocked        = false;
bool                       g_displayPoweredOff    = false;
bool                       g_wtsSessionRegistered = false;
HPOWERNOTIFY               g_displayPowerNotify   = nullptr;
UINT                       g_taskbarCreatedMessage = 0;
HANDLE                     g_singleInstanceMutex   = nullptr;
FrameStatistics g_frameStatistics;
HANDLE         g_logFile       = INVALID_HANDLE_VALUE;
std::uint64_t  g_logBytes      = 0;
std::wstring   g_logPath;
int            g_exitCode      = 0;
bool           g_failureSeen   = false;
bool           g_soakCompleted = false;
bool           g_logWriteFailed = false;
bool           g_resourceResetPending = false;
ULONGLONG      g_runStartMs    = 0;
ULONGLONG      g_nextCycleMs   = 5000;
ULONGLONG      g_nextResetMs   = 30000;
std::size_t    g_cycleIndex    = 0;
std::size_t    g_forcedResourceResetCount = 0;
int            g_expectedSoakParticleCount = 1000;
std::uint64_t  g_totalFrameCount = 0;
ULONGLONG      g_largestTickGapMs = 0;
std::uint64_t  g_overlayCreateCount = 0;
std::uint64_t  g_overlayDestroyCount = 0;
DWORD          g_initialGdiObjects = 0;
DWORD          g_initialUserObjects = 0;
DWORD          g_initialProcessHandles = 0;
bool           g_systemResourceBaselineCaptured = false;
bool           g_systemResourceBaselineAttempted = false;
DWORD          g_finalActiveGdiObjects = 0;
DWORD          g_finalActiveUserObjects = 0;
DWORD          g_finalActiveProcessHandles = 0;
bool           g_systemResourceFinalCaptured = false;
bool           g_systemResourcesStable = false;
bool           g_displayRefreshRetryPending = false;
bool           g_sceneEpochVerified = false;
std::size_t    g_verifiedTaskbarObservedCount = 0;
std::vector<RECT> g_verifiedTaskbarRects;
std::vector<RECT> g_verifiedPrimaryTaskbarRects;
std::uint64_t  g_taskbarGeometryMismatchCount = 0;
yuki::windows::DisplayRefreshRetry g_displayRefreshRetry;
yuki::windows::TaskbarSceneReadiness g_taskbarSceneReadiness;
std::uint64_t  g_topologyRefreshLogSequence = 0;
std::uint64_t  g_lastCommittedTopologySequence = 0;
std::uint64_t  g_sessionToken = 0;
std::uint64_t  g_taskbarRegionCaptureSequence = 0;

struct TaskbarCarrierLogContext
{
    std::uint64_t captureSequence = 0;
    std::uint64_t fingerprint = 0;
    std::size_t   carrierCount = 0;
    DWORD         error = ERROR_SUCCESS;
    bool          errorCarrier = false;
    const wchar_t *failure = L"none";
};

TaskbarCarrierLogContext g_taskbarCarrierLogContext;
yuki::windows::TaskbarSceneUpdate g_lastTaskbarSceneUpdate;

struct PendingTopologySettled
{
    bool          active = false;
    bool          initial = false;
    std::uint64_t refreshSequence = 0;
    ULONGLONG     committedAtMs = 0;
    yuki::windows::TaskbarSceneState taskbarState =
        yuki::windows::TaskbarSceneState::pending;
    std::size_t taskbarObserved = 0;
};

PendingTopologySettled g_pendingTopologySettled;

struct DisplayRefreshDiffCounts
{
    std::size_t added = 0;
    std::size_t updated = 0;
    std::size_t removed = 0;
};

DisplayRefreshDiffCounts g_lastDisplayRefreshDiff;

// 前向声明:
ATOM             MyRegisterClass(HINSTANCE hInstance);
BOOL             InitInstance(HINSTANCE, int);
LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
LRESULT CALLBACK OverlayWndProc(HWND, UINT, WPARAM, LPARAM);
INT_PTR CALLBACK About(HWND, UINT, WPARAM, LPARAM);

void    InitializeLogging();
void    ShutdownLogging();
bool    LogMessage(const wchar_t *format, ...);
bool    ParseOptions();
void    DiscardDeviceResources();
void    DiscardAllGraphicsResources();
HRESULT RenderOverlays();
void    RecordFrame(HWND hWnd, double workMilliseconds, ULONGLONG tick);
void    ApplySnowConfig();
bool    RefreshDisplayOverlays(bool initial);
void    ReconcileCurrentDesktop();
bool    RefreshWindowSceneForTopology(std::uint64_t nowMilliseconds,
                                      const wchar_t *source);
bool    RefreshWindowSceneIfDue(std::uint64_t nowMilliseconds,
                                const wchar_t *source);
void    StopWindowSceneProvider() noexcept;
void    DestroyAllOverlays();
bool    OverlayTopologyIsExact();
void    QueueDisplayRefresh(HWND controller,
                             yuki::windows::DisplayRefreshReason reason,
                             const wchar_t *source,
                             yuki::windows::DisplayRefreshRequestOrigin origin =
                                 yuki::windows::DisplayRefreshRequestOrigin::observed);
bool    ArmDisplayRefreshRetry(HWND controller);
void    FailDisplayRefresh(HWND controller, const wchar_t *stage);
void    FailDisplayRefreshAt(HWND           controller,
                             const wchar_t *stage,
                             std::uint64_t  observedAtMs);
std::uint64_t LogTopologyRefreshOutcome(const wchar_t *status,
                                        bool           retryPending,
                                        bool           initial);
std::uint64_t LogTopologyRefreshOutcomeAt(const wchar_t *status,
                                          bool           retryPending,
                                          bool           initial,
                                          std::uint64_t  elapsedMs);
void    LogTopologySettledIfReady(HRESULT renderResult);
void    CleanupWindowResources(HWND window);

constexpr wchar_t kOverlayWindowClass[] = L"YukiDisplayOverlayClass";
constexpr UINT WM_REFRESH_DISPLAYS = WM_APP + 42;
constexpr UINT WM_WINDOW_SCENE_DIRTY = WM_APP + 43;
constexpr UINT WM_APP_UPDATE_RESULT = WM_APP + 44;

// 全局设置状态
HWND  g_hSettingsDlg            = nullptr;  // 记录设置窗口是不是开着
int   g_snowCount               = 1000;     // 兼容 M1 soak 计数
float g_snowSpeed               = 1.0f;
float g_snowWind                = 0.15f;
bool  g_bEnableMouseInteraction = true;     // 默认开启鼠标交互

namespace
{
constexpr std::uint64_t kMaximumLogBytes = 1024 * 1024;

void ResetFrameClock() noexcept
{
    g_previousFrameTime    = SteadyClock::now();
    g_hasPreviousFrameTime = true;
    g_fixedStepScheduler.reset();
}

[[nodiscard]] bool WindowSceneSnapshotIsCoherent() noexcept;

[[nodiscard]] bool IsDisplayRelatedSettingChange(WPARAM action) noexcept
{
    switch (action)
    {
    case SPI_SETWORKAREA:
    case SPI_SETLOGICALDPIOVERRIDE:
        return true;
    default:
        return false;
    }
}

[[nodiscard]] bool IsDisplaySettingSection(LPARAM section) noexcept
{
    if (section == 0)
        return false;
    const wchar_t *name = reinterpret_cast<const wchar_t *>(section);
    return _wcsicmp(name, L"Display") == 0 ||
           _wcsicmp(name, L"WindowMetrics") == 0 ||
           _wcsicmp(name, L"Desktop") == 0;
}

class ScopedComApartment
{
  public:
    ScopedComApartment() noexcept
        : result_(CoInitializeEx(nullptr,
                                 COINIT_APARTMENTTHREADED |
                                     COINIT_DISABLE_OLE1DDE))
    {
    }

    ~ScopedComApartment()
    {
        if (SUCCEEDED(result_))
            CoUninitialize();
    }

    [[nodiscard]] HRESULT result() const noexcept { return result_; }

  private:
    HRESULT result_ = E_FAIL;
};

struct VisibleTaskbarObservation
{
    bool                                               succeeded = false;
    DWORD                                              error = ERROR_SUCCESS;
    std::vector<RECT>                                  rects;
    std::vector<RECT>                                  primaryRects;
    std::vector<yuki::windows::TaskbarGeometryRecord> geometries;
};

struct TaskbarRegionDiagnostic
{
    bool                                available = false;
    bool                                primary = false;
    DWORD                               error = ERROR_SUCCESS;
    yuki::windows::TaskbarRegionKind    kind =
        yuki::windows::TaskbarRegionKind::error;
    yuki::windows::TaskbarCarrierStatus status =
        yuki::windows::TaskbarCarrierStatus::regionError;
    RECT outerRect{};
    RECT localRegionRect{};
    RECT effectiveRect{};
};

struct VisibleTaskbarEnumerationContext
{
    std::span<const yuki::windows::NativeDisplayRecord> displays;
    std::vector<RECT>                                   rects;
    std::vector<RECT>                                   primaryRects;
    std::vector<yuki::windows::TaskbarGeometryRecord>  geometries;
    DWORD                                               error = ERROR_SUCCESS;
    TaskbarRegionDiagnostic                             diagnostic;
};

class UniqueRegion
{
  public:
    explicit UniqueRegion(HRGN region) noexcept : region_(region) {}
    UniqueRegion(const UniqueRegion &) = delete;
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

[[nodiscard]] yuki::windows::TaskbarRegionKind TaskbarRegionKindFromNative(
    int kind) noexcept
{
    switch (kind)
    {
    case NULLREGION:
        return yuki::windows::TaskbarRegionKind::nullRegion;
    case SIMPLEREGION:
        return yuki::windows::TaskbarRegionKind::simpleRegion;
    case COMPLEXREGION:
        return yuki::windows::TaskbarRegionKind::complexRegion;
    case ERROR:
    default:
        return yuki::windows::TaskbarRegionKind::error;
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
    DWORD shellProcess = 0;
    if (GetWindowThreadProcessId(window, &taskbarProcess) == 0 ||
        GetWindowThreadProcessId(desktopShell, &shellProcess) == 0)
    {
        return std::nullopt;
    }
    if (taskbarProcess == 0 || taskbarProcess != shellProcess)
        return std::nullopt;
    return shellProcess;
}

void SetTaskbarRegionFailure(
    VisibleTaskbarEnumerationContext            &context,
    bool                                         primary,
    DWORD                                        error,
    yuki::windows::TaskbarRegionKind             kind,
    yuki::windows::TaskbarCarrierStatus          status,
    RECT                                         outerRect,
    RECT                                         localRegionRect,
    RECT                                         effectiveRect = {})
{
    context.error = error == ERROR_SUCCESS ? ERROR_RETRY : error;
    context.diagnostic = {
        true,
        primary,
        context.error,
        kind,
        status,
        outerRect,
        localRegionRect,
        effectiveRect};
}

[[nodiscard]] const yuki::windows::NativeDisplayRecord *FindTaskbarDisplay(
    std::span<const yuki::windows::NativeDisplayRecord> displays,
    yuki::DisplayId displayId) noexcept
{
    const auto found = std::find_if(
        displays.begin(), displays.end(), [displayId](const auto &display) {
            return display.id == displayId;
        });
    return found == displays.end() ? nullptr : &*found;
}

[[nodiscard]] UINT AppBarEdgeFromTaskbarEdge(
    yuki::windows::TaskbarDockEdge edge) noexcept
{
    switch (edge)
    {
    case yuki::windows::TaskbarDockEdge::top:
        return ABE_TOP;
    case yuki::windows::TaskbarDockEdge::bottom:
        return ABE_BOTTOM;
    case yuki::windows::TaskbarDockEdge::left:
        return ABE_LEFT;
    case yuki::windows::TaskbarDockEdge::right:
        return ABE_RIGHT;
    case yuki::windows::TaskbarDockEdge::none:
        break;
    }
    return (std::numeric_limits<UINT>::max)();
}

[[nodiscard]] bool IsWindowAboveInNativeZOrder(HWND candidate,
                                                HWND reference) noexcept
{
    if (candidate == nullptr || reference == nullptr ||
        candidate == reference)
    {
        return false;
    }
    for (HWND current = GetTopWindow(nullptr); current != nullptr;
         current = GetWindow(current, GW_HWNDNEXT))
    {
        if (current == candidate)
            return true;
        if (current == reference)
            return false;
    }
    return false;
}

[[nodiscard]] bool ForegroundCoversDisplay(
    HWND foreground,
    const yuki::windows::NativeDisplayRecord &display) noexcept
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
    if (FAILED(DwmGetWindowAttribute(
            foreground,
            DWMWA_EXTENDED_FRAME_BOUNDS,
            &frame,
            static_cast<DWORD>(sizeof(frame)))))
    {
        return false;
    }

    constexpr LONG tolerance = 2;
    const RECT monitor = display.monitorRect;
    if (frame.left > monitor.left + tolerance ||
        frame.top > monitor.top + tolerance ||
        frame.right < monitor.right - tolerance ||
        frame.bottom < monitor.bottom - tolerance)
    {
        return false;
    }
    const LONG intersectionLeft = (std::max)(frame.left, monitor.left);
    const LONG intersectionTop = (std::max)(frame.top, monitor.top);
    const LONG intersectionRight = (std::min)(frame.right, monitor.right);
    const LONG intersectionBottom = (std::min)(frame.bottom, monitor.bottom);
    const double coveredWidth = static_cast<double>(
        (std::max)(0L, intersectionRight - intersectionLeft));
    const double coveredHeight = static_cast<double>(
        (std::max)(0L, intersectionBottom - intersectionTop));
    const double monitorWidth = static_cast<double>(
        monitor.right - monitor.left);
    const double monitorHeight = static_cast<double>(
        monitor.bottom - monitor.top);
    return monitorWidth > 0.0 && monitorHeight > 0.0 &&
        coveredWidth * coveredHeight >=
            monitorWidth * monitorHeight * 0.99;
}

[[nodiscard]] yuki::windows::TaskbarAutoHideRegistrationState
QueryTaskbarAutoHideRegistration(
    HWND taskbar,
    const yuki::windows::NativeDisplayRecord &display,
    yuki::windows::TaskbarDockEdge edge) noexcept
{
    using State = yuki::windows::TaskbarAutoHideRegistrationState;
    const UINT appBarEdge = AppBarEdgeFromTaskbarEdge(edge);
    if (taskbar == nullptr || appBarEdge ==
                                  (std::numeric_limits<UINT>::max)())
    {
        return State::unknown;
    }

    APPBARDATA stateData{};
    stateData.cbSize = static_cast<DWORD>(sizeof(stateData));
    stateData.hWnd = taskbar;
    if ((SHAppBarMessage(ABM_GETSTATE, &stateData) & ABS_AUTOHIDE) == 0U)
        return State::fixed;

    APPBARDATA ownerData{};
    ownerData.cbSize = static_cast<DWORD>(sizeof(ownerData));
    ownerData.uEdge = appBarEdge;
    ownerData.rc = display.monitorRect;
    const HWND owner = reinterpret_cast<HWND>(
        SHAppBarMessage(ABM_GETAUTOHIDEBAREX, &ownerData));
    return owner == taskbar ? State::registeredAutoHide : State::unknown;
}

struct NativeTaskbarSnowSurfaceEvidence
{
    yuki::windows::TaskbarSnowSurfaceState snowSurfaceState =
        yuki::windows::TaskbarSnowSurfaceState::unavailable;
    bool explicitlyVisibleAboveFullscreen = false;
};

[[nodiscard]] NativeTaskbarSnowSurfaceEvidence
EvaluateNativeTaskbarSnowSurface(
    HWND taskbar,
    const yuki::windows::TaskbarGeometryRecord &geometry,
    std::span<const yuki::windows::NativeDisplayRecord> displays) noexcept
{
    NativeTaskbarSnowSurfaceEvidence result;
    const yuki::windows::NativeDisplayRecord *display =
        FindTaskbarDisplay(displays, geometry.displayId);
    const HWND foreground = GetForegroundWindow();
    const yuki::windows::TaskbarFullscreenExposureResult exposure =
        display != nullptr
        ? yuki::windows::EvaluateTaskbarFullscreenExposure(geometry, *display)
        : yuki::windows::TaskbarFullscreenExposureResult{};
    const yuki::windows::TaskbarAutoHideRegistrationState autoHideState =
        display != nullptr
        ? QueryTaskbarAutoHideRegistration(taskbar, *display, geometry.edge)
        : yuki::windows::TaskbarAutoHideRegistrationState::unknown;
    const bool autoHideRegistered =
        autoHideState == yuki::windows::
            TaskbarAutoHideRegistrationState::registeredAutoHide;
    result.snowSurfaceState = yuki::windows::ClassifyTaskbarSnowSurface(
        autoHideState,
        geometry.hasCarrier,
        exposure.fullyExposed());
    const yuki::windows::TaskbarFullscreenPopupEvidence evidence{
        autoHideRegistered,
        IsWindowVisible(taskbar) != FALSE,
        geometry.hasCarrier,
        exposure.fullyExposed(),
        display != nullptr && ForegroundCoversDisplay(foreground, *display),
        IsWindowAboveInNativeZOrder(taskbar, foreground)};
    result.explicitlyVisibleAboveFullscreen =
        result.snowSurfaceState ==
            yuki::windows::TaskbarSnowSurfaceState::autoHideFullyExposed &&
        yuki::windows::IsExplicitTaskbarPopupAboveFullscreen(evidence);
    return result;
}

BOOL CALLBACK EnumerateVisibleTaskbarWindow(HWND window, LPARAM contextValue)
{
    if (!IsWindowVisible(window))
        return TRUE;

    auto &context = *reinterpret_cast<VisibleTaskbarEnumerationContext *>(
        contextValue);
    wchar_t className[64] = {};
    if (GetClassNameW(window, className, ARRAYSIZE(className)) == 0)
    {
        const DWORD error = GetLastError();
        context.error = error == ERROR_SUCCESS ? ERROR_GEN_FAILURE : error;
        return FALSE;
    }
    const bool primary = std::wcscmp(className, L"Shell_TrayWnd") == 0;
    const bool secondary =
        std::wcscmp(className, L"Shell_SecondaryTrayWnd") == 0;
    if (!primary && !secondary)
    {
        return TRUE;
    }
    const std::optional<DWORD> shellProcessBefore =
        TrustedShellTaskbarProcess(window, primary);
    if (!shellProcessBefore.has_value())
    {
        SetTaskbarRegionFailure(
            context,
            primary,
            ERROR_RETRY,
            yuki::windows::TaskbarRegionKind::error,
            yuki::windows::TaskbarCarrierStatus::regionError,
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
            yuki::windows::TaskbarRegionKind::error,
            yuki::windows::TaskbarCarrierStatus::regionError,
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
            yuki::windows::TaskbarRegionKind::error,
            yuki::windows::TaskbarCarrierStatus::regionError,
            outerBefore,
            {});
        return FALSE;
    }

    const int nativeRegionKind = GetWindowRgn(window, region.get());
    const yuki::windows::TaskbarRegionKind rawRegionKind =
        TaskbarRegionKindFromNative(nativeRegionKind);
    std::optional<RECT> nativeSimpleBounds;
    DWORD regionError = ERROR_SUCCESS;
    if (nativeRegionKind == SIMPLEREGION)
    {
        RECT localRegion{};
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
            yuki::windows::TaskbarCarrierStatus::regionError,
            outerBefore,
            nativeSimpleBounds.value_or(RECT{}));
        return FALSE;
    }
    if (!RectsEqual(outerBefore, outerAfter))
    {
        SetTaskbarRegionFailure(
            context,
            primary,
            ERROR_RETRY,
            rawRegionKind,
            yuki::windows::TaskbarCarrierStatus::regionError,
            outerAfter,
            nativeSimpleBounds.value_or(RECT{}));
        return FALSE;
    }
    const std::optional<DWORD> shellProcessAfter =
        TrustedShellTaskbarProcess(window, primary);
    if (!shellProcessAfter.has_value() ||
        shellProcessAfter != shellProcessBefore)
    {
        SetTaskbarRegionFailure(
            context,
            primary,
            ERROR_RETRY,
            rawRegionKind,
            yuki::windows::TaskbarCarrierStatus::regionError,
            outerAfter,
            nativeSimpleBounds.value_or(RECT{}));
        return FALSE;
    }

    const yuki::windows::TaskbarRegionResolution resolvedRegion =
        yuki::windows::ResolveShellTaskbarRegion(
            outerAfter,
            nativeRegionKind,
            nativeSimpleBounds,
            true,
            regionError == ERROR_SUCCESS);
    const yuki::windows::TaskbarRegionKind regionKind = resolvedRegion.kind;
    const RECT localRegion = resolvedRegion.localRegionRect;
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

    const yuki::windows::TaskbarCarrierGeometryResult carrier =
        yuki::windows::EvaluateTaskbarCarrierGeometry(
            outerAfter,
            localRegion,
            regionKind,
            context.displays);
    if (!carrier.succeeded())
    {
        SetTaskbarRegionFailure(
            context,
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
    yuki::windows::TaskbarGeometryRecord geometry{
        primary,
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
    std::span<const yuki::windows::NativeDisplayRecord> displays,
    TaskbarRegionDiagnostic                            &diagnostic)
{
    VisibleTaskbarEnumerationContext context;
    context.displays = displays;
    SetLastError(ERROR_SUCCESS);
    const BOOL succeeded = EnumWindows(
        EnumerateVisibleTaskbarWindow,
        reinterpret_cast<LPARAM>(&context));

    VisibleTaskbarObservation result;
    result.succeeded = succeeded != FALSE;
    result.error = result.succeeded
                       ? ERROR_SUCCESS
                       : (context.error != ERROR_SUCCESS ? context.error
                                                          : GetLastError());
    if (!result.succeeded && result.error == ERROR_SUCCESS)
        result.error = ERROR_GEN_FAILURE;
    result.rects = std::move(context.rects);
    result.primaryRects = std::move(context.primaryRects);
    result.geometries = std::move(context.geometries);
    diagnostic = context.diagnostic;
    if (result.succeeded)
    {
        const yuki::windows::TaskbarObservationValidationResult validation =
            yuki::windows::ValidateTaskbarGeometryObservation(
                result.geometries, displays);
        if (!validation.succeeded())
        {
            result.succeeded = false;
            result.error = ERROR_RETRY;
            if (validation.index < result.geometries.size())
            {
                const yuki::windows::TaskbarGeometryRecord &geometry =
                    result.geometries[validation.index];
                diagnostic = {
                    true,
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

enum class VerifiedObstacleFailure
{
    none,
    beforeEnumeration,
    beforeGeometry,
    afterEnumeration,
    afterGeometry,
    changedDuringCapture,
    continuity,
    primaryContinuity,
};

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
    yuki::windows::TaskbarRegionKind kind) noexcept
{
    switch (kind)
    {
    case yuki::windows::TaskbarRegionKind::error:
        return L"error";
    case yuki::windows::TaskbarRegionKind::nullRegion:
        return L"null";
    case yuki::windows::TaskbarRegionKind::simpleRegion:
        return L"simple";
    case yuki::windows::TaskbarRegionKind::complexRegion:
        return L"complex";
    case yuki::windows::TaskbarRegionKind::implicitRectangle:
        return L"implicit_rect";
    }
    return L"unknown";
}

[[nodiscard]] const wchar_t *TaskbarRegionSourceName(
    yuki::windows::TaskbarRegionKind kind) noexcept
{
    return kind == yuki::windows::TaskbarRegionKind::implicitRectangle
        ? L"shell_implicit_rect"
        : L"window_region";
}

[[nodiscard]] const wchar_t *TaskbarCarrierStatusName(
    yuki::windows::TaskbarCarrierStatus status) noexcept
{
    switch (status)
    {
    case yuki::windows::TaskbarCarrierStatus::success:
        return L"success";
    case yuki::windows::TaskbarCarrierStatus::regionError:
        return L"region_error";
    case yuki::windows::TaskbarCarrierStatus::nullRegion:
        return L"null_region";
    case yuki::windows::TaskbarCarrierStatus::complexRegion:
        return L"complex_region";
    case yuki::windows::TaskbarCarrierStatus::invalidOuter:
        return L"invalid_outer";
    case yuki::windows::TaskbarCarrierStatus::emptyRegion:
        return L"empty_region";
    case yuki::windows::TaskbarCarrierStatus::regionOutOfBounds:
        return L"region_out_of_bounds";
    case yuki::windows::TaskbarCarrierStatus::noMonitor:
        return L"no_monitor";
    case yuki::windows::TaskbarCarrierStatus::multipleMonitors:
        return L"multiple_monitors";
    case yuki::windows::TaskbarCarrierStatus::notFullSpanEdge:
        return L"not_full_span_edge";
    case yuki::windows::TaskbarCarrierStatus::offscreenEdgeReserved:
        return L"offscreen_edge_reserved";
    case yuki::windows::TaskbarCarrierStatus::duplicateEffectiveCarrier:
        return L"duplicate_effective_carrier";
    case yuki::windows::TaskbarCarrierStatus::duplicateDisplayRecord:
        return L"duplicate_display_record";
    case yuki::windows::TaskbarCarrierStatus::duplicatePrimary:
        return L"duplicate_primary";
    case yuki::windows::TaskbarCarrierStatus::invalidPrimaryOwner:
        return L"invalid_primary_owner";
    case yuki::windows::TaskbarCarrierStatus::invalidObservation:
        return L"invalid_observation";
    }
    return L"unknown";
}

[[nodiscard]] const wchar_t *TaskbarSnowSurfaceStateName(
    yuki::windows::TaskbarSnowSurfaceState state) noexcept
{
    switch (state)
    {
    case yuki::windows::TaskbarSnowSurfaceState::unavailable:
        return L"unavailable";
    case yuki::windows::TaskbarSnowSurfaceState::fixedVisible:
        return L"fixed_visible";
    case yuki::windows::TaskbarSnowSurfaceState::autoHideFullyExposed:
        return L"autohide_exposed";
    }
    return L"unknown";
}

[[nodiscard]] const wchar_t *TaskbarDockEdgeName(
    yuki::windows::TaskbarDockEdge edge) noexcept
{
    switch (edge)
    {
    case yuki::windows::TaskbarDockEdge::none:
        return L"none";
    case yuki::windows::TaskbarDockEdge::top:
        return L"top";
    case yuki::windows::TaskbarDockEdge::bottom:
        return L"bottom";
    case yuki::windows::TaskbarDockEdge::left:
        return L"left";
    case yuki::windows::TaskbarDockEdge::right:
        return L"right";
    }
    return L"unknown";
}

void LogTaskbarRegionGeometry(
    const wchar_t                                  *context,
    std::uint64_t                                   capture,
    std::size_t                                     index,
    std::size_t                                     total,
    const yuki::windows::TaskbarGeometryRecord     &geometry)
{
    const LONG outerWidth =
        geometry.outerRect.right - geometry.outerRect.left;
    const LONG outerHeight =
        geometry.outerRect.bottom - geometry.outerRect.top;
    LogMessage(
        L"taskbar_region session=%llu capture=%llu index=%zu total=%zu "
        L"stage=verified context=%ls source=%ls class=%ls "
        L"kind=%ls status=success error=0 carrier=%u edge=%ls "
        L"snow_surface=%ls fullscreen_popup=%u "
        L"outer=(%ld,%ld)-(%ld,%ld) "
        L"local=(%ld,%ld)-(%ld,%ld) "
        L"effective=(%ld,%ld)-(%ld,%ld) inset=(%ld,%ld,%ld,%ld) "
        L"display=%llu",
        static_cast<unsigned long long>(g_sessionToken),
        static_cast<unsigned long long>(capture),
        index,
        total,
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

std::uint64_t LogTaskbarRegionCapture(
    const wchar_t *context,
    std::span<const yuki::windows::TaskbarGeometryRecord> geometries)
{
    const std::uint64_t capture = ++g_taskbarRegionCaptureSequence;
    if (geometries.empty())
    {
        LogMessage(
            L"taskbar_region session=%llu capture=%llu index=0 total=0 "
            L"stage=verified context=%ls source=none class=none kind=none "
            L"status=empty error=0 carrier=0 edge=none "
            L"snow_surface=unavailable fullscreen_popup=0 "
            L"outer=(0,0)-(0,0) local=(0,0)-(0,0) "
            L"effective=(0,0)-(0,0) inset=(0,0,0,0) display=0",
            static_cast<unsigned long long>(g_sessionToken),
            static_cast<unsigned long long>(capture),
            context);
        return capture;
    }

    for (std::size_t index = 0; index < geometries.size(); ++index)
    {
        LogTaskbarRegionGeometry(
            context, capture, index, geometries.size(), geometries[index]);
    }
    return capture;
}

struct VerifiedObstacleCapture
{
    bool                    succeeded = false;
    bool                    currentTaskbarsVerified = false;
    DWORD                   error = ERROR_SUCCESS;
    VerifiedObstacleFailure failure = VerifiedObstacleFailure::none;
    std::size_t             beforeTaskbarCount = 0;
    std::size_t             afterTaskbarCount = 0;
    std::vector<RECT>       taskbarRects;
    std::vector<RECT>       primaryTaskbarRects;
    std::vector<yuki::windows::TaskbarGeometryRecord> taskbarGeometries;
    TaskbarRegionDiagnostic regionDiagnostic;
    std::vector<yuki::windows::SystemSceneObstacle> systemObstacles;
    std::uint64_t           captureSequence = 0;
    std::uint64_t           fingerprint = 0;
};

[[nodiscard]] TaskbarRegionDiagnostic DiagnosticFromGeometry(
    const yuki::windows::TaskbarGeometryRecord &geometry)
{
    return {
        true,
        geometry.primary,
        ERROR_SUCCESS,
        geometry.regionKind,
        yuki::windows::TaskbarCarrierStatus::success,
        geometry.outerRect,
        geometry.localRegionRect,
        geometry.effectiveCarrierRect};
}

[[nodiscard]] std::uint64_t TaskbarGeometryFingerprint(
    std::span<const yuki::windows::TaskbarGeometryRecord> geometries)
{
    constexpr std::uint64_t offset = 14695981039346656037ULL;
    constexpr std::uint64_t prime = 1099511628211ULL;
    const auto mix = [](std::uint64_t hash, std::uint64_t value) noexcept {
        return (hash ^ value) * prime;
    };
    const auto coordinate = [](LONG value) noexcept {
        return static_cast<std::uint64_t>(static_cast<std::int64_t>(value));
    };

    std::vector<std::uint64_t> records;
    records.reserve(geometries.size());
    for (const yuki::windows::TaskbarGeometryRecord &geometry : geometries)
    {
        std::uint64_t hash = offset;
        hash = mix(hash, geometry.primary ? 1u : 0u);
        hash = mix(hash, coordinate(geometry.outerRect.left));
        hash = mix(hash, coordinate(geometry.outerRect.top));
        hash = mix(hash, coordinate(geometry.outerRect.right));
        hash = mix(hash, coordinate(geometry.outerRect.bottom));
        hash = mix(hash, static_cast<std::uint64_t>(geometry.regionKind));
        hash = mix(hash, coordinate(geometry.localRegionRect.left));
        hash = mix(hash, coordinate(geometry.localRegionRect.top));
        hash = mix(hash, coordinate(geometry.localRegionRect.right));
        hash = mix(hash, coordinate(geometry.localRegionRect.bottom));
        hash = mix(hash, coordinate(geometry.effectiveCarrierRect.left));
        hash = mix(hash, coordinate(geometry.effectiveCarrierRect.top));
        hash = mix(hash, coordinate(geometry.effectiveCarrierRect.right));
        hash = mix(hash, coordinate(geometry.effectiveCarrierRect.bottom));
        hash = mix(hash, geometry.displayId.value);
        hash = mix(hash, static_cast<std::uint64_t>(geometry.edge));
        hash = mix(hash, geometry.hasCarrier ? 1u : 0u);
        hash = mix(hash,
                   geometry.explicitlyVisibleAboveFullscreen ? 1u : 0u);
        hash = mix(hash,
                   static_cast<std::uint64_t>(geometry.snowSurfaceState));
        records.push_back(hash);
    }
    std::sort(records.begin(), records.end());

    std::uint64_t fingerprint = mix(offset, geometries.size());
    for (const std::uint64_t record : records)
        fingerprint = mix(fingerprint, record);
    return fingerprint;
}

[[nodiscard]] VerifiedObstacleCapture CaptureVerifiedObstacles(
    std::span<const yuki::windows::NativeDisplayRecord> displays,
    std::span<const yuki::windows::NativeDisplayRecord> previousDisplays,
    std::span<const RECT> previousTaskbarRects,
    std::span<const RECT> previousPrimaryTaskbarRects,
    const wchar_t       *logContext)
{
    VerifiedObstacleCapture capture;
    TaskbarRegionDiagnostic beforeDiagnostic;
    const VisibleTaskbarObservation before =
        EnumerateVisibleTaskbarRects(displays, beforeDiagnostic);
    capture.beforeTaskbarCount = before.rects.size();
    if (!before.succeeded)
    {
        capture.error = before.error;
        capture.failure = VerifiedObstacleFailure::beforeEnumeration;
        capture.regionDiagnostic = beforeDiagnostic;
        return capture;
    }
    if (!yuki::windows::TaskbarRectsAreConsistentWithDisplays(before.rects,
                                                               displays))
    {
        capture.error = ERROR_RETRY;
        capture.failure = VerifiedObstacleFailure::beforeGeometry;
        return capture;
    }

    TaskbarRegionDiagnostic afterDiagnostic;
    const VisibleTaskbarObservation after =
        EnumerateVisibleTaskbarRects(displays, afterDiagnostic);
    capture.afterTaskbarCount = after.rects.size();
    if (!after.succeeded)
    {
        capture.error = after.error;
        capture.failure = VerifiedObstacleFailure::afterEnumeration;
        capture.regionDiagnostic = afterDiagnostic;
        return capture;
    }
    if (!yuki::windows::TaskbarRectsAreConsistentWithDisplays(after.rects,
                                                               displays))
    {
        capture.error = ERROR_RETRY;
        capture.failure = VerifiedObstacleFailure::afterGeometry;
        return capture;
    }
    if (!yuki::windows::TaskbarGeometrySetsEqual(before.geometries,
                                                  after.geometries))
    {
        capture.error = ERROR_RETRY;
        capture.failure = VerifiedObstacleFailure::changedDuringCapture;
        if (!after.geometries.empty())
            capture.regionDiagnostic =
                DiagnosticFromGeometry(after.geometries.front());
        return capture;
    }

    // This capture is internally stable and every carrier maps only to the
    // current DisplayRegistry snapshot. It is therefore safe to publish even
    // if cross-epoch Shell continuity is still pending. The old carrier set is
    // never consulted when building this obstacle vector.
    capture.currentTaskbarsVerified = true;
    capture.taskbarRects = after.rects;
    capture.primaryTaskbarRects = after.primaryRects;
    capture.taskbarGeometries = after.geometries;
    capture.fingerprint =
        TaskbarGeometryFingerprint(capture.taskbarGeometries);
    capture.systemObstacles.reserve(capture.taskbarGeometries.size());
    for (const yuki::windows::TaskbarGeometryRecord &taskbar :
         capture.taskbarGeometries)
    {
        if (!yuki::windows::IsTaskbarSnowSurfaceVisible(
                taskbar.snowSurfaceState))
            continue;
        capture.systemObstacles.push_back(
            {1U,
             taskbar.displayId,
             taskbar.effectiveCarrierRect,
             true,
             taskbar.explicitlyVisibleAboveFullscreen});
    }
    capture.captureSequence =
        LogTaskbarRegionCapture(logContext, capture.taskbarGeometries);
    if (!yuki::windows::TaskbarContinuityIsConsistentWithDisplays(
            previousTaskbarRects,
            previousDisplays,
            after.rects,
            displays))
    {
        capture.error = ERROR_RETRY;
        capture.failure = VerifiedObstacleFailure::continuity;
        if (!after.geometries.empty())
            capture.regionDiagnostic =
                DiagnosticFromGeometry(after.geometries.front());
        return capture;
    }
    if (!yuki::windows::PrimaryTaskbarContinuityIsConsistentWithDisplays(
            previousPrimaryTaskbarRects,
            after.primaryRects,
            displays))
    {
        capture.error = ERROR_RETRY;
        capture.failure = VerifiedObstacleFailure::primaryContinuity;
        if (!after.geometries.empty())
            capture.regionDiagnostic =
                DiagnosticFromGeometry(after.geometries.front());
        return capture;
    }

    capture.succeeded = true;
    return capture;
}

void LogVerifiedObstacleFailure(const wchar_t                 *stage,
                                const VerifiedObstacleCapture &capture,
                                std::size_t                     displayCount,
                                const wchar_t                  *action)
{
    ++g_taskbarGeometryMismatchCount;
    const TaskbarRegionDiagnostic &region = capture.regionDiagnostic;
    const LONG outerWidth =
        region.outerRect.right - region.outerRect.left;
    const LONG outerHeight =
        region.outerRect.bottom - region.outerRect.top;
    LogMessage(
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
        g_sceneEpochVerified ? 1u : 0u,
        static_cast<unsigned long long>(g_taskbarGeometryMismatchCount),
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

[[nodiscard]] const wchar_t *TaskbarSceneStateName(
    yuki::windows::TaskbarSceneState state) noexcept
{
    return state == yuki::windows::TaskbarSceneState::ready ? L"ready"
                                                            : L"pending";
}

[[nodiscard]] bool HasTaskbarCarrierError(
    const VerifiedObstacleCapture &capture) noexcept
{
    // error_carrier means the batch cannot contribute any carrier. A stable
    // current batch that only lacks cross-epoch continuity remains adoptable;
    // changed/partial/invalid batches are replaced with zero carriers.
    return !capture.currentTaskbarsVerified;
}

[[nodiscard]] TaskbarCarrierLogContext TaskbarCarrierContextFrom(
    const VerifiedObstacleCapture &capture) noexcept
{
    const std::size_t carrierCount = capture.currentTaskbarsVerified
                                         ? static_cast<std::size_t>(std::count_if(
                                               capture.taskbarGeometries.begin(),
                                               capture.taskbarGeometries.end(),
                                               [](const auto &geometry) {
                                                   return yuki::windows::
                                                       IsTaskbarSnowSurfaceVisible(
                                                           geometry
                                                               .snowSurfaceState);
                                               }))
                                         : 0;
    return {capture.captureSequence,
            capture.fingerprint,
            carrierCount,
            capture.error,
            HasTaskbarCarrierError(capture),
            VerifiedObstacleFailureName(capture.failure)};
}

void LogTaskbarCarrierState(std::uint64_t                  sequence,
                            const wchar_t                 *status,
                            const wchar_t                 *source,
                            const TaskbarCarrierLogContext &context)
{
    LogMessage(
        L"taskbar_carrier_state session=%llu sequence=%llu generation=%llu "
        L"status=%ls source=%ls observed=%zu taskbar_carriers=%zu "
        L"stale=0 error_carrier=%u fingerprint=%016llX "
        L"capture=%llu failure=%ls error=%lu",
        static_cast<unsigned long long>(g_sessionToken),
        static_cast<unsigned long long>(sequence),
        static_cast<unsigned long long>(g_taskbarSceneReadiness.generation()),
        status,
        source,
        g_taskbarSceneReadiness.observed(),
        context.carrierCount,
        context.errorCarrier ? 1u : 0u,
        static_cast<unsigned long long>(context.fingerprint),
        static_cast<unsigned long long>(context.captureSequence),
        context.failure,
        context.error);
}

[[nodiscard]] bool TaskbarCarrierStateIsCoherent() noexcept
{
    const bool countsAreCoherent =
        g_taskbarCarrierLogContext.carrierCount <=
        g_taskbarSceneReadiness.observed();
    const bool fingerprintIsCurrent =
        g_taskbarCarrierLogContext.fingerprint ==
        g_taskbarSceneReadiness.fingerprint();
    const bool errorIsSafe =
        !g_taskbarCarrierLogContext.errorCarrier ||
        (g_taskbarSceneReadiness.state() ==
             yuki::windows::TaskbarSceneState::pending &&
         g_taskbarSceneReadiness.observed() == 0 &&
         g_taskbarCarrierLogContext.carrierCount == 0 &&
         g_taskbarCarrierLogContext.fingerprint == 0);
    return countsAreCoherent && fingerprintIsCurrent && errorIsSafe;
}

void RecordLogWriteFailure(DWORD error, DWORD expectedBytes, DWORD actualBytes)
{
    g_logWriteFailed = true;
    if (g_appOptions.IsM1Soak())
    {
        g_failureSeen = true;
        if (g_exitCode == 0)
            g_exitCode = 6;
    }

    wchar_t failure[256] = {};
    _snwprintf_s(failure,
                 ARRAYSIZE(failure),
                 _TRUNCATE,
                 L"ERROR: log WriteFile failed error=%lu expected=%lu actual=%lu\r\n",
                 error,
                 expectedBytes,
                 actualBytes);
    OutputDebugStringW(failure);
}

bool TryParseUnsigned(const wchar_t *text, std::uint32_t *value)
{
    if (!text || !*text || !value || *text == L'-')
        return false;

    errno = 0;
    wchar_t                 *end    = nullptr;
    const unsigned long long parsed = std::wcstoull(text, &end, 10);
    if (errno == ERANGE || !end || *end != L'\0' ||
        parsed > std::numeric_limits<std::uint32_t>::max())
        return false;

    *value = static_cast<std::uint32_t>(parsed);
    return true;
}

const wchar_t *ReadOptionValue(int          argumentCount,
                               wchar_t    **arguments,
                               int         &index,
                               const wchar_t *name)
{
    const std::size_t nameLength = std::wcslen(name);
    if (std::wcsncmp(arguments[index], name, nameLength) != 0)
        return nullptr;

    if (arguments[index][nameLength] == L'=')
        return arguments[index] + nameLength + 1;

    if (arguments[index][nameLength] == L'\0' && index + 1 < argumentCount)
        return arguments[++index];

    return nullptr;
}
}  // namespace

void InitializeLogging()
{
    wchar_t localAppData[32768] = {};
    DWORD length = GetEnvironmentVariableW(
        L"LOCALAPPDATA", localAppData, ARRAYSIZE(localAppData));

    std::wstring directory;
    if (length > 0 && length < ARRAYSIZE(localAppData))
    {
        directory.assign(localAppData, length);
        directory += L"\\Yuki";
    }
    else
    {
        wchar_t temporaryPath[MAX_PATH] = {};
        length = GetTempPathW(ARRAYSIZE(temporaryPath), temporaryPath);
        if (length == 0 || length >= ARRAYSIZE(temporaryPath))
            return;
        directory.assign(temporaryPath, length);
        directory += L"Yuki";
    }

    if (!CreateDirectoryW(directory.c_str(), nullptr) &&
        GetLastError() != ERROR_ALREADY_EXISTS)
        return;

    g_logPath = directory + L"\\yuki-m1.log";
    g_logFile = CreateFileW(g_logPath.c_str(),
                            GENERIC_WRITE,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr,
                            OPEN_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL,
                            nullptr);
    if (g_logFile == INVALID_HANDLE_VALUE)
        return;

    LARGE_INTEGER size = {};
    if (!GetFileSizeEx(g_logFile, &size))
        size.QuadPart = 0;

    if (size.QuadPart >= static_cast<LONGLONG>(kMaximumLogBytes))
    {
        const LARGE_INTEGER beginning = {};
        SetFilePointerEx(g_logFile, beginning, nullptr, FILE_BEGIN);
        SetEndOfFile(g_logFile);
        g_logBytes = 0;
    }
    else
    {
        const LARGE_INTEGER end = {};
        SetFilePointerEx(g_logFile, end, nullptr, FILE_END);
        g_logBytes = static_cast<std::uint64_t>(size.QuadPart);
    }
}

void ShutdownLogging()
{
    if (g_logFile != INVALID_HANDLE_VALUE)
    {
        FlushFileBuffers(g_logFile);
        CloseHandle(g_logFile);
        g_logFile = INVALID_HANDLE_VALUE;
    }
}

bool LogMessage(const wchar_t *format, ...)
{
    wchar_t message[1024] = {};
    va_list arguments;
    va_start(arguments, format);
    _vsnwprintf_s(message, ARRAYSIZE(message), _TRUNCATE, format, arguments);
    va_end(arguments);

    SYSTEMTIME localTime = {};
    GetLocalTime(&localTime);

    wchar_t line[1280] = {};
    _snwprintf_s(line,
                 ARRAYSIZE(line),
                 _TRUNCATE,
                 L"%04u-%02u-%02u %02u:%02u:%02u.%03u %ls\r\n",
                 localTime.wYear,
                 localTime.wMonth,
                 localTime.wDay,
                 localTime.wHour,
                 localTime.wMinute,
                 localTime.wSecond,
                 localTime.wMilliseconds,
                 message);
    if (g_logFile == INVALID_HANDLE_VALUE)
    {
        if (g_appOptions.IsM1Soak())
        {
            RecordLogWriteFailure(ERROR_INVALID_HANDLE, 0, 0);
            return false;
        }
        OutputDebugStringW(line);
        return true;
    }

    char utf8Line[4096] = {};
    const int byteCount = WideCharToMultiByte(CP_UTF8,
                                               0,
                                               line,
                                               -1,
                                               utf8Line,
                                               ARRAYSIZE(utf8Line),
                                               nullptr,
                                               nullptr);
    if (byteCount <= 1)
    {
        RecordLogWriteFailure(ERROR_NO_UNICODE_TRANSLATION, 0, 0);
        return false;
    }

    const DWORD bytesToWrite = static_cast<DWORD>(byteCount - 1);
    if (g_logBytes + bytesToWrite > kMaximumLogBytes)
    {
        const LARGE_INTEGER beginning = {};
        SetFilePointerEx(g_logFile, beginning, nullptr, FILE_BEGIN);
        SetEndOfFile(g_logFile);
        g_logBytes = 0;
    }

    DWORD bytesWritten = 0;
    const BOOL writeSucceeded = WriteFile(g_logFile,
                                          utf8Line,
                                          bytesToWrite,
                                          &bytesWritten,
                                          nullptr);
    if (!writeSucceeded || bytesWritten != bytesToWrite)
    {
        const DWORD error = writeSucceeded ? ERROR_WRITE_FAULT : GetLastError();
        RecordLogWriteFailure(error, bytesToWrite, bytesWritten);
        return false;
    }

    g_logBytes += bytesWritten;
    OutputDebugStringW(line);
    return true;
}

bool ParseOptions()
{
    int      argumentCount = 0;
    wchar_t **arguments = CommandLineToArgvW(GetCommandLineW(), &argumentCount);
    if (!arguments)
        return false;

    bool valid = true;
    for (int i = 1; i < argumentCount; ++i)
    {
        const wchar_t *value =
            ReadOptionValue(argumentCount, arguments, i, L"--seed");
        if (value)
        {
            if (TryParseUnsigned(value, &g_appOptions.randomSeed))
                g_appOptions.hasRandomSeed = true;
            else
                valid = false;
            continue;
        }

        value = ReadOptionValue(
            argumentCount, arguments, i, L"--m1-soak-seconds");
        if (value)
        {
            std::uint32_t seconds = 0;
            if (!TryParseUnsigned(value, &seconds) || seconds == 0)
                valid = false;
            else
                g_appOptions.soakSeconds = seconds;
            continue;
        }

        if (std::wcscmp(arguments[i], L"--m3-debug-overlay") == 0)
        {
            g_appOptions.showM3DebugOverlay = true;
            continue;
        }

        if (std::wcscmp(arguments[i], L"--legacy-snow") == 0)
        {
            g_appOptions.legacySnow = true;
            continue;
        }

        if (std::wcscmp(arguments[i], L"--silent") == 0 ||
            std::wcscmp(arguments[i], L"--autostart") == 0)
        {
            g_appOptions.silentStart = true;
            continue;
        }

        value = ReadOptionValue(argumentCount, arguments, i, L"--quit-after");
        if (value)
        {
            if (!TryParseUnsigned(value, &g_appOptions.quitAfterSeconds) ||
                g_appOptions.quitAfterSeconds == 0)
                valid = false;
            continue;
        }

        valid = false;
    }

    LocalFree(arguments);
    if (g_appOptions.IsM1Soak() && !g_appOptions.hasRandomSeed)
    {
        g_appOptions.hasRandomSeed = true;
        g_appOptions.randomSeed    = 0x594B4931u;
    }
    return valid;
}

void DiscardDeviceResources()
{
    for (const auto &overlay : g_overlays)
    {
        overlay->renderer.DiscardDeviceResources();
        overlay->dreamyRenderer.DiscardDeviceResources();
    }
}

void DiscardAllGraphicsResources()
{
    DestroyAllOverlays();
}

[[nodiscard]] bool AreAllFullscreenOverlaysCleared() noexcept
{
    for (const auto &overlay : g_overlays)
    {
        if (yuki::windows::IsDisplayFullscreenSuppressed(
                overlay->displayId,
                g_windowSceneSnapshot,
                g_appSettings.pauseOnFullscreen) &&
            !overlay->suppressedCleared)
        {
            return false;
        }
    }
    return true;
}

[[nodiscard]] yuki::windows::RuntimeSuspendInputs MakeRuntimeSuspendInputs() noexcept
{
    yuki::windows::RuntimeSuspendInputs inputs{};
    inputs.userPaused               = g_appSettings.paused;
    inputs.pauseOnFullscreenEnabled = g_appSettings.pauseOnFullscreen;
    inputs.sessionLocked            = g_sessionLocked;
    inputs.displayPoweredOff        = g_displayPoweredOff;
    inputs.allSuppressedCleared     = AreAllFullscreenOverlaysCleared();
    return inputs;
}

HRESULT RenderOverlays()
{
    HRESULT firstFailure = S_OK;
    for (const auto &overlay : g_overlays)
    {
        if (g_appOptions.useDreamyMode())
        {
            const bool suppressed =
                yuki::windows::IsDisplayFullscreenSuppressed(
                    overlay->displayId,
                    g_windowSceneSnapshot,
                    g_appSettings.pauseOnFullscreen);
            if (suppressed)
            {
                if (!overlay->suppressedCleared)
                {
                    overlay->dreamyFrame = {};
                    for (const auto &disp : g_trackedScene.displays)
                    {
                        if (disp.id == overlay->displayId)
                        {
                            overlay->dreamyFrame.logicalSize = disp.logicalSize;
                            break;
                        }
                    }
                    const HRESULT clearHr = overlay->dreamyRenderer.Render(
                        overlay->window, overlay->dreamyFrame);
                    if (SUCCEEDED(clearHr))
                        overlay->suppressedCleared = true;
                    else if (SUCCEEDED(firstFailure))
                        firstFailure = clearHr;
                }
                continue;
            }

            overlay->suppressedCleared = false;
            g_dreamyEngine.buildRenderFrame(overlay->displayId,
                                            overlay->dreamyFrame);
            overlay->dreamyFrame.showDisplayDebugOverlay =
                g_appOptions.showM3DebugOverlay;
            const HRESULT result = overlay->dreamyRenderer.Render(
                overlay->window, overlay->dreamyFrame);
            if (FAILED(result) && SUCCEEDED(firstFailure))
                firstFailure = result;
            continue;
        }

        overlay->frame = g_simulation.buildRenderFrame(overlay->displayId);
        overlay->frame.showDisplayDebugOverlay = g_appOptions.showM3DebugOverlay;
        const HRESULT result = overlay->renderer.Render(overlay->window,
                                                        overlay->frame);
        if (FAILED(result) && SUCCEEDED(firstFailure))
            firstFailure = result;
    }
    return firstFailure;
}

yuki::windows::D2DParticleRendererStats AggregateRendererStats()
{
    yuki::windows::D2DParticleRendererStats total = g_retiredRendererStats;
    for (const auto &overlay : g_overlays)
    {
        const auto stats = overlay->renderer.GetStats();
        total.factoryCreateCount += stats.factoryCreateCount;
        total.factoryReleaseCount += stats.factoryReleaseCount;
        total.renderTargetCreateCount += stats.renderTargetCreateCount;
        total.renderTargetReleaseCount += stats.renderTargetReleaseCount;
        total.bitmapCreateCount += stats.bitmapCreateCount;
        total.bitmapReleaseCount += stats.bitmapReleaseCount;
        total.factoryActive = total.factoryActive || stats.factoryActive;
        total.renderTargetActive = total.renderTargetActive ||
                                   stats.renderTargetActive;
        total.bitmapActive = total.bitmapActive || stats.bitmapActive;
    }
    return total;
}

bool AllOverlayResourcesActive()
{
    if (!OverlayTopologyIsExact())
        return false;
    for (const auto &overlay : g_overlays)
    {
        if (g_appOptions.useDreamyMode())
        {
            if (!overlay->dreamyRenderer.GetStats().active)
                return false;
            continue;
        }
        const auto stats = overlay->renderer.GetStats();
        if (!stats.factoryActive || !stats.renderTargetActive ||
            !stats.bitmapActive)
            return false;
    }
    return true;
}

void RetireRendererStats(const yuki::windows::D2DParticleRendererStats &stats)
{
    g_retiredRendererStats.factoryCreateCount += stats.factoryCreateCount;
    g_retiredRendererStats.factoryReleaseCount += stats.factoryReleaseCount;
    g_retiredRendererStats.renderTargetCreateCount +=
        stats.renderTargetCreateCount;
    g_retiredRendererStats.renderTargetReleaseCount +=
        stats.renderTargetReleaseCount;
    g_retiredRendererStats.bitmapCreateCount += stats.bitmapCreateCount;
    g_retiredRendererStats.bitmapReleaseCount += stats.bitmapReleaseCount;
}

bool OverlayTopologyIsExact()
{
    if (g_overlays.empty() ||
        g_overlays.size() != g_displayRegistry.records().size())
        return false;
    for (const auto &display : g_displayRegistry.records())
    {
        const auto found = std::find_if(
            g_overlays.begin(), g_overlays.end(), [&display](const auto &entry) {
                return entry->displayId == display.id;
            });
        if (found == g_overlays.end() || !IsWindow((*found)->window))
            return false;
        RECT actual = {};
        if (!GetWindowRect((*found)->window, &actual) ||
            actual.left != display.monitorRect.left ||
            actual.top != display.monitorRect.top ||
            actual.right != display.monitorRect.right ||
            actual.bottom != display.monitorRect.bottom)
            return false;
    }
    return true;
}

std::uint64_t LogTopologyRefreshOutcomeAt(const wchar_t *status,
                                          bool           retryPending,
                                          bool           initial,
                                          std::uint64_t  elapsedMs)
{
    const yuki::SimulationStats simulationStats = g_simulation.stats();
    const yuki::windows::D2DParticleRendererStats rendererStats =
        AggregateRendererStats();
    const std::uint64_t sequence = ++g_topologyRefreshLogSequence;
    LogMessage(
        L"m3_topology_refresh session=%llu sequence=%llu initial=%u "
        L"status=%ls elapsed_ms=%llu "
        L"displays=%zu overlays=%zu added=%zu updated=%zu removed=%zu "
        L"particles=%zu invalid=%zu overlay_create=%llu overlay_destroy=%llu "
        L"factory_create=%llu factory_release=%llu target_create=%llu "
        L"target_release=%llu bitmap_create=%llu bitmap_release=%llu "
        L"scene_epoch_valid=%u taskbar_observed=%zu mismatch=%llu "
        L"retry_pending=%u taskbar_state=%ls",
        static_cast<unsigned long long>(g_sessionToken),
        static_cast<unsigned long long>(sequence),
        initial ? 1u : 0u,
        status,
        static_cast<unsigned long long>(elapsedMs),
        g_displayRegistry.records().size(),
        g_overlays.size(),
        g_lastDisplayRefreshDiff.added,
        g_lastDisplayRefreshDiff.updated,
        g_lastDisplayRefreshDiff.removed,
        simulationStats.particleCount,
        simulationStats.invalidParticleCount,
        static_cast<unsigned long long>(g_overlayCreateCount),
        static_cast<unsigned long long>(g_overlayDestroyCount),
        static_cast<unsigned long long>(rendererStats.factoryCreateCount),
        static_cast<unsigned long long>(rendererStats.factoryReleaseCount),
        static_cast<unsigned long long>(rendererStats.renderTargetCreateCount),
        static_cast<unsigned long long>(rendererStats.renderTargetReleaseCount),
        static_cast<unsigned long long>(rendererStats.bitmapCreateCount),
        static_cast<unsigned long long>(rendererStats.bitmapReleaseCount),
        g_sceneEpochVerified ? 1u : 0u,
        g_verifiedTaskbarObservedCount,
        static_cast<unsigned long long>(g_taskbarGeometryMismatchCount),
        retryPending ? 1u : 0u,
        TaskbarSceneStateName(g_taskbarSceneReadiness.state()));
    return sequence;
}

std::uint64_t LogTopologyRefreshOutcome(const wchar_t *status,
                                        bool           retryPending,
                                        bool           initial)
{
    const ULONGLONG now = GetTickCount64();
    const ULONGLONG elapsed =
        g_displayRefreshRetry.active() &&
                now >= g_displayRefreshRetry.startedAt()
            ? now - g_displayRefreshRetry.startedAt()
            : 0;
    return LogTopologyRefreshOutcomeAt(status, retryPending, initial, elapsed);
}

void LogTopologySettledIfReady(HRESULT renderResult)
{
    if (!g_pendingTopologySettled.active || FAILED(renderResult) ||
        g_displayRefreshRetryPending || g_displayRefreshRetry.active() ||
        !g_sceneEpochVerified || !AllOverlayResourcesActive() ||
        g_windowSceneSnapshot.health == yuki::SnapshotHealth::failed ||
        !WindowSceneSnapshotIsCoherent())
        return;

    const yuki::SimulationStats simulationStats = g_simulation.stats();
    const yuki::windows::D2DParticleRendererStats rendererStats =
        AggregateRendererStats();
    const auto outstanding = [](std::uint64_t created,
                                std::uint64_t released) noexcept {
        return created >= released ? created - released : 0;
    };
    LogMessage(
        L"m3_topology_settled session=%llu sequence=%llu initial=%u "
        L"elapsed_ms=%llu displays=%zu overlays=%zu particles=%zu invalid=%zu "
        L"overlay_create=%llu overlay_destroy=%llu overlay_outstanding=%llu "
        L"factory_create=%llu factory_release=%llu factory_outstanding=%llu "
        L"target_create=%llu target_release=%llu target_outstanding=%llu "
        L"bitmap_create=%llu bitmap_release=%llu bitmap_outstanding=%llu "
        L"scene_epoch_valid=1 taskbar_observed=%zu mismatch=%llu "
        L"retry_pending=0 taskbar_state=%ls",
        static_cast<unsigned long long>(g_sessionToken),
        static_cast<unsigned long long>(
            g_pendingTopologySettled.refreshSequence),
        g_pendingTopologySettled.initial ? 1u : 0u,
        static_cast<unsigned long long>(
            GetTickCount64() - g_pendingTopologySettled.committedAtMs),
        g_displayRegistry.records().size(),
        g_overlays.size(),
        simulationStats.particleCount,
        simulationStats.invalidParticleCount,
        static_cast<unsigned long long>(g_overlayCreateCount),
        static_cast<unsigned long long>(g_overlayDestroyCount),
        static_cast<unsigned long long>(
            outstanding(g_overlayCreateCount, g_overlayDestroyCount)),
        static_cast<unsigned long long>(rendererStats.factoryCreateCount),
        static_cast<unsigned long long>(rendererStats.factoryReleaseCount),
        static_cast<unsigned long long>(outstanding(
            rendererStats.factoryCreateCount, rendererStats.factoryReleaseCount)),
        static_cast<unsigned long long>(rendererStats.renderTargetCreateCount),
        static_cast<unsigned long long>(rendererStats.renderTargetReleaseCount),
        static_cast<unsigned long long>(outstanding(
            rendererStats.renderTargetCreateCount,
            rendererStats.renderTargetReleaseCount)),
        static_cast<unsigned long long>(rendererStats.bitmapCreateCount),
        static_cast<unsigned long long>(rendererStats.bitmapReleaseCount),
        static_cast<unsigned long long>(outstanding(
            rendererStats.bitmapCreateCount, rendererStats.bitmapReleaseCount)),
        g_pendingTopologySettled.taskbarObserved,
        static_cast<unsigned long long>(g_taskbarGeometryMismatchCount),
        TaskbarSceneStateName(g_pendingTopologySettled.taskbarState));
    g_pendingTopologySettled = {};
}

void FailDisplayRefresh(HWND controller, const wchar_t *stage)
{
    FailDisplayRefreshAt(controller, stage, GetTickCount64());
}

void FailDisplayRefreshAt(HWND           controller,
                          const wchar_t *stage,
                          std::uint64_t  observedAtMs)
{
    const ULONGLONG elapsed =
        observedAtMs >= g_displayRefreshRetry.startedAt()
            ? observedAtMs - g_displayRefreshRetry.startedAt()
            : 0;
    LogMessage(L"display_refresh_terminal stage=%ls attempts=%u elapsed_ms=%llu "
               L"started_at_ms=%llu deadline_at_ms=%llu reasons=0x%08X "
               L"overlays=%zu displays=%zu action=exit",
               stage,
               g_displayRefreshRetry.attempts(),
               static_cast<unsigned long long>(elapsed),
               static_cast<unsigned long long>(
                   g_displayRefreshRetry.startedAt()),
               static_cast<unsigned long long>(
                   g_displayRefreshRetry.deadlineAt()),
               static_cast<unsigned int>(g_displayRefreshRetry.reasons()),
               g_overlays.size(),
               g_displayRegistry.records().size());
    [[maybe_unused]] const std::uint64_t terminalSequence =
        LogTopologyRefreshOutcomeAt(L"terminal", false, false, elapsed);
    KillTimer(controller, IDT_TIMER_DISPLAY_RETRY);
    g_displayRefreshRetryPending = true;
    g_failureSeen = true;
    if (g_exitCode == 0)
        g_exitCode = g_appOptions.IsM1Soak() ? 2 : 8;
    if (!DestroyWindow(controller))
    {
        LogMessage(L"ERROR: display refresh terminal controller destroy failed error=%lu",
                   GetLastError());
        CleanupWindowResources(controller);
        DestroyAllOverlays();
        PostQuitMessage(g_exitCode);
    }
}

[[nodiscard]] yuki::windows::DisplayRefreshRequestOrigin
ClassifyOverlayDpiRefreshRequest(HWND overlayWindow, WPARAM dpi) noexcept
{
    if (!g_displayRefreshRetry.inFlight())
        return yuki::windows::DisplayRefreshRequestOrigin::observed;

    const auto *overlay = reinterpret_cast<const OverlayWindow *>(
        GetWindowLongPtrW(overlayWindow, GWLP_USERDATA));
    if (!overlay)
        return yuki::windows::DisplayRefreshRequestOrigin::observed;

    const UINT dpiX = LOWORD(dpi);
    const UINT dpiY = HIWORD(dpi);
    for (const auto &record : g_displayRegistry.records())
    {
        if (record.id == overlay->displayId && dpiX == record.dpi &&
            dpiY == record.dpi)
        {
            // The in-flight transaction already enumerated this exact DPI.
            // CreateWindow/SetWindowPos can synchronously emit this message;
            // classifying it explicitly prevents a self-refresh loop without
            // suppressing a later message whose DPI differs from the snapshot.
            return yuki::windows::
                DisplayRefreshRequestOrigin::transactionGenerated;
        }
    }
    return yuki::windows::DisplayRefreshRequestOrigin::observed;
}

void QueueDisplayRefresh(HWND                 controller,
                          yuki::windows::DisplayRefreshReason reason,
                          const wchar_t       *source,
                          yuki::windows::DisplayRefreshRequestOrigin origin)
{
    if (!controller || !IsWindow(controller))
        return;
    const ULONGLONG now = GetTickCount64();
    const bool wasActive = g_displayRefreshRetry.active();
    const yuki::windows::DisplayRefreshAction action =
        g_displayRefreshRetry.request(reason, now, origin);
    const bool isActive = g_displayRefreshRetry.active();
    g_displayRefreshRetryPending = isActive;
    if (!wasActive && isActive)
    {
        // Never derive pointer motion across two display-local coordinate
        // spaces. The retry interval deliberately supplies invalid samples;
        // clear the pre-transition history immediately as well, before the
        // queued refresh message has a chance to commit a new origin.
        g_sceneTracker.reset();
        g_trackedScene.pointer = {};
        g_sceneEpochVerified = false;
    }
    if (action == yuki::windows::DisplayRefreshAction::terminalExit)
    {
        FailDisplayRefresh(controller, L"request_deadline");
        return;
    }
    if (action == yuki::windows::DisplayRefreshAction::attemptNow)
    {
        if (!PostMessageW(controller, WM_REFRESH_DISPLAYS, 0, 0))
        {
            FailDisplayRefresh(controller, L"post_message");
            return;
        }
    }
    const ULONGLONG remaining =
        isActive && now < g_displayRefreshRetry.deadlineAt()
            ? g_displayRefreshRetry.deadlineAt() - now
            : 0;
    LogMessage(L"display_refresh_request source=%ls origin=%ls merged=%u "
               L"reasons=0x%08X followup_reasons=0x%08X attempts=%u "
               L"deadline_ms=%llu",
               source,
               origin == yuki::windows::
                             DisplayRefreshRequestOrigin::transactionGenerated
                   ? L"transaction_generated"
                   : L"observed",
               wasActive ? 1u : 0u,
               static_cast<unsigned int>(g_displayRefreshRetry.reasons()),
               static_cast<unsigned int>(
                   g_displayRefreshRetry.followUpReasons()),
               g_displayRefreshRetry.attempts(),
               static_cast<unsigned long long>(remaining));
}

bool ArmDisplayRefreshRetry(HWND controller)
{
    const ULONGLONG now = GetTickCount64();
    const yuki::windows::DisplayRefreshAction action =
        g_displayRefreshRetry.transientFailure(now);
    if (action == yuki::windows::DisplayRefreshAction::terminalExit)
    {
        FailDisplayRefresh(controller, L"deadline");
        return false;
    }
    const ULONGLONG remaining = g_displayRefreshRetry.deadlineAt() - now;
    const UINT delay = g_displayRefreshRetry.retryDelay(now);
    if (delay == 0 ||
        !SetTimer(controller, IDT_TIMER_DISPLAY_RETRY, delay, nullptr))
    {
        LogMessage(L"ERROR: display topology retry timer failed error=%lu",
                   GetLastError());
        FailDisplayRefresh(controller, L"set_timer");
        return false;
    }
    g_displayRefreshRetry.retryScheduled();
    LogMessage(L"display_refresh_retry_scheduled attempt=%u delay_ms=%u "
               L"remaining_ms=%llu reasons=0x%08X",
               g_displayRefreshRetry.attempts(),
               delay,
               static_cast<unsigned long long>(remaining),
               static_cast<unsigned int>(g_displayRefreshRetry.reasons()));
    return true;
}

void DestroyAllOverlays()
{
    for (auto &overlay : g_overlays)
    {
        overlay->renderer.DiscardAllResources();
        overlay->dreamyRenderer.DiscardAllResources();
        const auto stats = overlay->renderer.GetStats();
        if (overlay->window && IsWindow(overlay->window))
        {
            const HWND window = overlay->window;
            if (!DestroyWindow(window))
            {
                LogMessage(L"ERROR: shutdown overlay destroy failed display=%llu error=%lu",
                           static_cast<unsigned long long>(
                               overlay->displayId.value),
                           GetLastError());
                // Do not leave a live HWND pointing at an object that is
                // about to be released. The resource/count imbalance makes
                // soak fail explicitly.
                SetWindowLongPtrW(window, GWLP_USERDATA, 0);
                g_failureSeen = true;
            }
        }
        overlay->window = nullptr;
        RetireRendererStats(stats);
    }
    g_overlays.clear();
}

void ApplySnowConfig()
{
    g_appSettings.snow = yuki::normalizeDreamySnowConfig(g_appSettings.snow);
    g_dreamyEngine.setConfig(g_appSettings.snow);

    g_snowConfig.flakeCount = static_cast<std::uint32_t>(g_snowCount);
    g_snowConfig.fallSpeedScale = g_appSettings.snow.fallSpeedScale;
    g_snowConfig.windStrength = g_appSettings.snow.windStrength;
    g_snowConfig.pointerInteractionEnabled =
        g_appSettings.snow.pointerInteractionEnabled;
    g_simulation.setConfig(g_snowConfig);
    if (!g_appSettings.snow.pointerInteractionEnabled &&
        !g_snowConfig.pointerInteractionEnabled)
    {
        g_sceneTracker.consumePointerMovement();
    }
}

namespace
{
[[nodiscard]] yuki::TaskbarSnapshotHealth CurrentTaskbarSnapshotHealth()
{
    return g_taskbarSceneReadiness.state() ==
                   yuki::windows::TaskbarSceneState::ready
               ? yuki::TaskbarSnapshotHealth::ready
               : yuki::TaskbarSnapshotHealth::pending;
}

[[nodiscard]] std::vector<yuki::windows::DisplayTaskbarSceneState>
CurrentDisplayTaskbarSceneStates()
{
    std::vector<yuki::windows::DisplayTaskbarSceneState> states;
    states.reserve(g_displayRegistry.records().size());
    const yuki::TaskbarSnapshotHealth taskbarHealth =
        CurrentTaskbarSnapshotHealth();
    for (const yuki::windows::NativeDisplayRecord &display :
         g_displayRegistry.records())
    {
        states.push_back({display.id, taskbarHealth});
    }
    return states;
}

[[nodiscard]] const wchar_t *WindowSceneHealthName(
    yuki::SnapshotHealth health) noexcept
{
    switch (health)
    {
    case yuki::SnapshotHealth::healthy:
        return L"healthy";
    case yuki::SnapshotHealth::degraded:
        return L"degraded";
    case yuki::SnapshotHealth::failed:
        return L"ground_fallback";
    }
    return L"unknown";
}

[[nodiscard]] const wchar_t *WorkspaceVisibilityCapabilityName(
    yuki::WorkspaceVisibilityCapability capability) noexcept
{
    switch (capability)
    {
    case yuki::WorkspaceVisibilityCapability::unavailable:
        return L"unavailable";
    case yuki::WorkspaceVisibilityCapability::degraded:
        return L"degraded";
    case yuki::WorkspaceVisibilityCapability::available:
        return L"available";
    }
    return L"unknown";
}

void ResetWindowSceneSnapshotToFailure() noexcept
{
    g_windowSceneSnapshot = {};
    g_windowSceneSnapshot.health = yuki::SnapshotHealth::failed;
}

[[nodiscard]] std::vector<yuki::windows::NativeWindowToken>
CurrentIgnoredWindowTokens()
{
    std::vector<yuki::windows::NativeWindowToken> ignored;
    ignored.reserve(g_overlays.size() + 2U);
    const auto append = [&ignored](HWND window) {
        if (window != nullptr)
        {
            ignored.push_back(static_cast<yuki::windows::NativeWindowToken>(
                reinterpret_cast<std::uintptr_t>(window)));
        }
    };
    append(g_controllerWindow);
    append(g_hSettingsDlg);
    append(g_themeConsole.hwnd());
    for (const auto &overlay : g_overlays)
        append(overlay->window);
    return ignored;
}

void PublishWindowSceneCapture(
    const yuki::windows::WindowSceneCapture &capture,
    const wchar_t                            *source,
    std::uint64_t                             elapsedMilliseconds)
{
    const std::vector<yuki::windows::DisplayTaskbarSceneState> taskbarStates =
        CurrentDisplayTaskbarSceneStates();
    yuki::WindowSceneSnapshot next =
        yuki::windows::BuildWindowSceneSnapshot(g_displayRegistry,
                                                 capture,
                                                 taskbarStates);

    std::size_t fragmentCount = 0;
    std::size_t spanCount = 0;
    std::size_t normalCount = 0;
    std::size_t fullscreenCount = 0;
    std::size_t fallbackCount = 0;
    for (const yuki::DisplayWindowScene &display : next.displays)
    {
        fragmentCount += display.fragments.size();
        for (const yuki::WindowFragment &fragment : display.fragments)
            spanCount += fragment.visibleTopSpans.size();
        switch (display.mode)
        {
        case yuki::DisplaySceneMode::normal:
            ++normalCount;
            break;
        case yuki::DisplaySceneMode::fullscreenGround:
            ++fullscreenCount;
            break;
        case yuki::DisplaySceneMode::groundFallback:
            ++fallbackCount;
            break;
        }
    }

    g_windowSceneSnapshot = std::move(next);
    ++g_windowSceneCaptureCount;
    if (capture.health == yuki::SnapshotHealth::failed)
        ++g_windowSceneFailureCount;
    g_windowSceneWindowCount = capture.windows.size();
    g_windowSceneFragmentCount = fragmentCount;
    g_windowSceneVisibleSpanCount = spanCount;
    const auto motionActiveCount = static_cast<std::size_t>(std::count_if(
        capture.windows.begin(), capture.windows.end(),
        [](const yuki::windows::NativeWindowSceneInput &window) {
            return window.motionActive;
        }));

    LogMessage(
        L"window_scene_capture session=%llu revision=%llu source=%ls "
        L"health=%ls enumeration=%u windows=%zu fragments=%zu spans=%zu "
        L"normal=%zu fullscreen_ground=%zu ground_fallback=%zu "
        L"workspace_capability=%ls workspace_hidden=%zu "
        L"identity_bindings=%zu queued_hints=%zu hook_active=%u motion_active=%zu "
        L"elapsed_ms=%llu",
        static_cast<unsigned long long>(g_sessionToken),
        static_cast<unsigned long long>(capture.revision),
        source,
        WindowSceneHealthName(capture.health),
        capture.enumerationSucceeded ? 1u : 0u,
        capture.windows.size(),
        fragmentCount,
        spanCount,
        normalCount,
        fullscreenCount,
        fallbackCount,
        WorkspaceVisibilityCapabilityName(
            capture.workspaceVisibilityCapability),
        g_windowSceneSnapshot.workspaceHiddenWindowIds.size(),
        g_windowSceneProvider
            ? g_windowSceneProvider->identityBindingCount()
            : 0U,
        g_windowSceneProvider
            ? g_windowSceneProvider->queuedIdentityHintCount()
            : 0U,
        g_windowSceneHookActive ? 1u : 0u,
        motionActiveCount,
        static_cast<unsigned long long>(elapsedMilliseconds));
}

bool CaptureAndPublishWindowScene(
    const yuki::windows::WindowSceneRefreshRequest &request,
    std::uint64_t                                    startedAtMilliseconds,
    const wchar_t                                   *source)
{
    if (!g_windowSceneProvider)
        return false;
    const std::vector<yuki::windows::NativeWindowToken> ignored =
        CurrentIgnoredWindowTokens();
    const yuki::windows::WindowSceneCapture capture =
        g_windowSceneProvider->capture(ignored, &request);
    const std::uint64_t completedAtMilliseconds = GetTickCount64();
    const std::uint64_t elapsedMilliseconds =
        completedAtMilliseconds >= startedAtMilliseconds
            ? completedAtMilliseconds - startedAtMilliseconds
            : 0;
    PublishWindowSceneCapture(capture, source, elapsedMilliseconds);
    const bool succeeded = capture.health != yuki::SnapshotHealth::failed;
    // A failed native observation has already been converted to an atomic
    // ground-only scene, but its ordered destroy/create hints must remain
    // pending. Consuming them here could let a reused HWND inherit the retired
    // WindowId. The scheduler applies its low-frequency failure cooldown so a
    // persistent native API failure cannot turn the render timer into polling.
    g_windowSceneProvider->finishScheduledRefresh(
        succeeded, completedAtMilliseconds);
    return succeeded;
}

void UpdateWindowSceneTaskbarHealth()
{
    const yuki::TaskbarSnapshotHealth health =
        CurrentTaskbarSnapshotHealth();
    for (yuki::DisplayWindowScene &display : g_windowSceneSnapshot.displays)
        display.taskbarHealth = health;
}

bool WindowSceneSnapshotIsCoherent() noexcept
{
    if (g_windowSceneCaptureCount == 0 ||
        g_windowSceneSnapshot.displays.size() !=
            g_displayRegistry.records().size())
    {
        return false;
    }

    std::uint64_t previousActiveId = 0;
    for (const yuki::WindowId activeId :
         g_windowSceneSnapshot.activeWindowIds)
    {
        if (activeId.value == 0 || activeId.value <= previousActiveId)
            return false;
        previousActiveId = activeId.value;
    }

    std::uint64_t previousHiddenId = 0;
    for (const yuki::WindowId hiddenId :
         g_windowSceneSnapshot.workspaceHiddenWindowIds)
    {
        if (hiddenId.value == 0 || hiddenId.value <= previousHiddenId)
            return false;
        const auto active = std::lower_bound(
            g_windowSceneSnapshot.activeWindowIds.begin(),
            g_windowSceneSnapshot.activeWindowIds.end(),
            hiddenId,
            [](yuki::WindowId lhs, yuki::WindowId rhs) {
                return lhs.value < rhs.value;
            });
        if (active != g_windowSceneSnapshot.activeWindowIds.end() &&
            active->value == hiddenId.value)
        {
            return false;
        }
        previousHiddenId = hiddenId.value;
    }

    const yuki::TaskbarSnapshotHealth expectedTaskbarHealth =
        CurrentTaskbarSnapshotHealth();
    for (const yuki::windows::NativeDisplayRecord &record :
         g_displayRegistry.records())
    {
        const yuki::DisplayWindowScene *matched = nullptr;
        for (const yuki::DisplayWindowScene &candidate :
             g_windowSceneSnapshot.displays)
        {
            if (candidate.id != record.id)
                continue;
            if (matched != nullptr)
                return false;
            matched = &candidate;
        }
        if (matched == nullptr ||
            matched->taskbarHealth != expectedTaskbarHealth)
        {
            return false;
        }

        const bool expectsFallback =
            g_windowSceneSnapshot.health == yuki::SnapshotHealth::failed;
        if ((matched->mode == yuki::DisplaySceneMode::groundFallback) !=
            expectsFallback)
        {
            return false;
        }
        if (expectsFallback && !matched->fragments.empty())
            return false;

        std::uint32_t previousZ = 0;
        bool hasPreviousZ = false;
        for (const yuki::WindowFragment &fragment : matched->fragments)
        {
            const auto active = std::lower_bound(
                g_windowSceneSnapshot.activeWindowIds.begin(),
                g_windowSceneSnapshot.activeWindowIds.end(),
                fragment.id,
                [](yuki::WindowId lhs, yuki::WindowId rhs) {
                    return lhs.value < rhs.value;
                });
            if (fragment.id.value == 0 || fragment.displayId != record.id ||
                active == g_windowSceneSnapshot.activeWindowIds.end() ||
                active->value != fragment.id.value ||
                !yuki::isFinite(fragment.frameLocal) ||
                !yuki::isFinite(fragment.coverageLocal) ||
                fragment.coverageLocal.empty() ||
                (hasPreviousZ && fragment.zOrder < previousZ))
            {
                return false;
            }
            previousZ = fragment.zOrder;
            hasPreviousZ = true;

            yuki::SceneUnit previousEnd = fragment.coverageLocal.left;
            for (const yuki::VisibleTopSpan &span :
                 fragment.visibleTopSpans)
            {
                if (!yuki::isFinite(span.horizontal) ||
                    span.horizontal.empty() ||
                    span.horizontal.begin < fragment.coverageLocal.left ||
                    span.horizontal.end > fragment.coverageLocal.right ||
                    span.horizontal.begin < previousEnd ||
                    !std::isfinite(span.visibleHeightLimit) ||
                    span.visibleHeightLimit < 0.0f)
                {
                    return false;
                }
                previousEnd = span.horizontal.end;
            }
        }
    }
    return true;
}

bool RefreshTaskbarSceneForCurrentTopology(std::uint64_t observedAtMs)
{
    if (g_displayRefreshRetryPending || g_displayRefreshRetry.active())
        return false;

    VerifiedObstacleCapture verifiedObstacles =
        CaptureVerifiedObstacles(g_displayRegistry.records(),
                                 g_displayRegistry.records(),
                                 g_verifiedTaskbarRects,
                                 g_verifiedPrimaryTaskbarRects,
                                 L"periodic");
    const yuki::windows::TaskbarSceneUpdate taskbarUpdate =
        g_taskbarSceneReadiness.periodicCapture(
            verifiedObstacles.currentTaskbarsVerified,
            verifiedObstacles.succeeded,
            verifiedObstacles.taskbarRects.size(),
            verifiedObstacles.fingerprint);
    const TaskbarCarrierLogContext carrierContext =
        TaskbarCarrierContextFrom(verifiedObstacles);

    // Publish a complete replacement in one controller-thread turn. A failed
    // Shell observation contributes zero taskbar carriers and never revives a
    // stale pre-event position.
    g_systemSceneObstacles = std::move(verifiedObstacles.systemObstacles);
    if (taskbarUpdate.useCurrentCapture)
    {
        g_verifiedTaskbarRects = std::move(verifiedObstacles.taskbarRects);
        g_verifiedPrimaryTaskbarRects =
            std::move(verifiedObstacles.primaryTaskbarRects);
    }
    else
    {
        g_verifiedTaskbarRects.clear();
        g_verifiedPrimaryTaskbarRects.clear();
    }
    g_verifiedTaskbarObservedCount = g_taskbarSceneReadiness.observed();
    UpdateWindowSceneTaskbarHealth();
    g_taskbarCarrierLogContext = carrierContext;
    g_lastTaskbarSceneCaptureAtMs = observedAtMs;
    g_taskbarEventRefreshGate.clear();

    if (!verifiedObstacles.succeeded)
    {
        LogVerifiedObstacleFailure(L"periodic",
                                   verifiedObstacles,
                                   g_displayRegistry.records().size(),
                                   L"taskbar_pending");
        LogTaskbarCarrierState(g_lastCommittedTopologySequence,
                               L"pending",
                               L"periodic",
                               carrierContext);
    }
    else if (taskbarUpdate.recovered())
    {
        LogTaskbarCarrierState(g_lastCommittedTopologySequence,
                               L"recovered",
                               L"periodic",
                               carrierContext);
    }
    else if (taskbarUpdate.captureChanged())
    {
        LogTaskbarCarrierState(g_lastCommittedTopologySequence,
                               L"ready",
                               L"periodic",
                               carrierContext);
    }
    return verifiedObstacles.succeeded;
}

void WakeWindowSceneController(void *context) noexcept
{
    g_windowSceneEventWakeCount.fetch_add(1, std::memory_order_relaxed);
    const HWND controller = static_cast<HWND>(context);
    if (controller != nullptr)
        static_cast<void>(PostMessageW(controller,
                                       WM_WINDOW_SCENE_DIRTY,
                                       0,
                                       0));
}
}  // namespace

bool RefreshWindowSceneForTopology(std::uint64_t nowMilliseconds,
                                   const wchar_t *source)
{
    if (!g_windowSceneProvider)
    {
        PublishWindowSceneCapture({}, source, 0);
        return false;
    }
    g_windowSceneProvider->requestCalibration(nowMilliseconds);
    const std::optional<yuki::windows::WindowSceneRefreshRequest> request =
        g_windowSceneProvider->beginImmediateRefresh(nowMilliseconds);
    if (!request)
    {
        PublishWindowSceneCapture({}, source, 0);
        return false;
    }
    return CaptureAndPublishWindowScene(*request, nowMilliseconds, source);
}

bool RefreshWindowSceneIfDue(std::uint64_t nowMilliseconds,
                             const wchar_t *source)
{
    if (!g_windowSceneProvider)
        return false;
    const std::optional<yuki::windows::WindowSceneRefreshRequest> request =
        g_windowSceneProvider->beginScheduledRefresh(nowMilliseconds);
    if (!request)
        return false;
    return CaptureAndPublishWindowScene(*request, nowMilliseconds, source);
}

void StopWindowSceneProvider() noexcept
{
    if (!g_windowSceneProvider)
        return;
    g_windowSceneFinalIdentityBindings =
        g_windowSceneProvider->identityBindingCount();
    g_windowSceneFinalQueuedHints =
        g_windowSceneProvider->queuedIdentityHintCount();
    if (g_windowSceneHookActive)
    {
        g_windowSceneProvider->stopEventMonitoring();
        g_windowSceneHookActive = false;
        ++g_windowSceneHookStopCount;
    }
    g_windowSceneProvider.reset();
}

void ScheduleWindowSceneRefresh(HWND controller,
                                std::uint64_t nowMilliseconds)
{
    if (!g_windowSceneProvider || g_displayRefreshRetryPending ||
        g_displayRefreshRetry.active())
    {
        return;
    }
    const std::uint64_t remaining =
        g_windowSceneProvider->millisecondsUntilScheduledRefresh(
            nowMilliseconds);
    if (remaining == 0)
    {
        static_cast<void>(RefreshWindowSceneIfDue(
            nowMilliseconds, L"event_or_calibration"));
        return;
    }
    if (remaining == (std::numeric_limits<std::uint64_t>::max)())
        return;
    const UINT delay = static_cast<UINT>(std::clamp<std::uint64_t>(
        remaining, 1U, USER_TIMER_MAXIMUM));
    if (!SetTimer(controller, IDT_TIMER_WINDOW_SCENE, delay, nullptr))
    {
        LogMessage(L"window_scene_timer status=unavailable error=%lu",
                   GetLastError());
    }
}

void ReconcileCurrentDesktop()
{
    POINT pointer = {};
    const bool pointerValid = GetCursorPos(&pointer) != FALSE;
    const auto now = SteadyClock::now();
    const std::int64_t timestamp =
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            now.time_since_epoch()).count();
    g_trackedScene = g_sceneTracker.reconcile(g_sceneAdapter.BuildSnapshot(
        g_displayRegistry,
        g_windowSceneSnapshot,
        g_systemSceneObstacles,
        pointer,
        pointerValid,
        timestamp));
    if (g_appOptions.useDreamyMode())
        g_dreamyEngine.reconcileDisplayTopology(g_trackedScene);
    else
        g_simulation.reconcileDisplayTopology(g_trackedScene);
    g_sceneEpochVerified = true;
}

void RecordFrame(HWND hWnd, double workMilliseconds, ULONGLONG tick)
{
    ++g_frameStatistics.frameCount;
    ++g_totalFrameCount;
    g_frameStatistics.totalWorkMs += workMilliseconds;
    if (workMilliseconds > g_frameStatistics.maximumWorkMs)
        g_frameStatistics.maximumWorkMs = workMilliseconds;

    if (g_frameStatistics.previousTickMs != 0)
    {
        const ULONGLONG interval = tick - g_frameStatistics.previousTickMs;
        if (interval > g_frameStatistics.maximumTickMs)
            g_frameStatistics.maximumTickMs = interval;
        if (interval > g_largestTickGapMs)
            g_largestTickGapMs = interval;
        if (g_appOptions.IsM1Soak() && interval > 2000)
        {
            LogMessage(L"ERROR: timer gap exceeded 2000 ms actual=%llu",
                       static_cast<unsigned long long>(interval));
            g_failureSeen = true;
        }
    }
    g_frameStatistics.previousTickMs = tick;

    if (g_frameStatistics.intervalStartMs == 0)
        g_frameStatistics.intervalStartMs = tick;
    if (tick - g_frameStatistics.intervalStartMs < 10000)
        return;

    if (g_appOptions.useDreamyMode())
    {
        const yuki::DreamyEngineStats ds = g_dreamyEngine.stats();
        const double avgMs =
            g_frameStatistics.frameCount == 0
                ? 0.0
                : g_frameStatistics.totalWorkMs /
                      static_cast<double>(g_frameStatistics.frameCount);
        LogMessage(L"dreamy_stats frames=%llu work_avg_ms=%.3f work_max_ms=%.3f "
                   L"displays=%zu airborne=%zu sand_grains=%zu roof_grains=%zu "
                   L"avalanche=%zu paused=%u",
                   static_cast<unsigned long long>(g_frameStatistics.frameCount),
                   avgMs,
                   g_frameStatistics.maximumWorkMs,
                   ds.displayCount,
                   ds.airborneFlakeCount,
                   ds.sandGrainCount,
                   ds.roofGrainCount,
                   ds.avalancheCount,
                   g_appSettings.paused ? 1u : 0u);
        g_frameStatistics.frameCount      = 0;
        g_frameStatistics.totalWorkMs     = 0.0;
        g_frameStatistics.maximumWorkMs   = 0.0;
        g_frameStatistics.maximumTickMs   = 0;
        g_frameStatistics.intervalStartMs = tick;
        return;
    }

    const yuki::SimulationStats simulationStats = g_simulation.stats();
    const yuki::windows::D2DParticleRendererStats rendererStats =
        AggregateRendererStats();
    const double averageWorkMs = g_frameStatistics.frameCount == 0
                                     ? 0.0
                                     : g_frameStatistics.totalWorkMs /
                                           g_frameStatistics.frameCount;
    LogMessage(
        L"stats frames=%llu work_avg_ms=%.3f work_max_ms=%.3f "
        L"tick_max_ms=%llu particles=%zu landed=%zu invalid=%zu "
        L"target_create=%llu target_release=%llu target_live=%u "
        L"bitmap_create=%llu bitmap_release=%llu bitmap_live=%u "
        L"fixed_step_dropped=%llu",
        static_cast<unsigned long long>(g_frameStatistics.frameCount),
        averageWorkMs,
        g_frameStatistics.maximumWorkMs,
        static_cast<unsigned long long>(g_frameStatistics.maximumTickMs),
        simulationStats.particleCount,
        simulationStats.landedCount,
        simulationStats.invalidParticleCount,
        static_cast<unsigned long long>(
            rendererStats.renderTargetCreateCount),
        static_cast<unsigned long long>(
            rendererStats.renderTargetReleaseCount),
        rendererStats.renderTargetActive ? 1u : 0u,
        static_cast<unsigned long long>(rendererStats.bitmapCreateCount),
        static_cast<unsigned long long>(rendererStats.bitmapReleaseCount),
        rendererStats.bitmapActive ? 1u : 0u,
        static_cast<unsigned long long>(
            g_fixedStepScheduler.totalDroppedSteps()));

    if (simulationStats.invalidParticleCount != 0)
    {
        LogMessage(L"ERROR: invalid particle state detected");
        g_failureSeen = true;
        if (g_appOptions.IsM1Soak())
        {
            g_exitCode = 2;
            DestroyWindow(hWnd);
        }
    }

    g_frameStatistics.frameCount      = 0;
    g_frameStatistics.totalWorkMs     = 0.0;
    g_frameStatistics.maximumWorkMs   = 0.0;
    g_frameStatistics.maximumTickMs   = 0;
    g_frameStatistics.intervalStartMs = tick;
}

// ---------------------------------------------------------
//  设置窗口的处理函数 (非模态版)
// ---------------------------------------------------------
void SyncSettingsDialogControls(HWND hDlg)
{
    const auto &s = g_appSettings.snow;
    SendDlgItemMessageW(hDlg,
                        IDC_COMBO_PALETTE,
                        CB_SETCURSEL,
                        static_cast<WPARAM>(s.palette),
                        0);
    const int densityPos =
        std::clamp(static_cast<int>(std::lround(s.densityScale * 20.0f)), 0, 50);
    const int speedPos =
        std::clamp(static_cast<int>(std::lround(s.fallSpeedScale * 20.0f)), 5, 50);
    const int windPos = std::clamp(
        static_cast<int>(std::lround(s.windStrength * 10.0f)) + 20, 0, 40);
    const int heightPos =
        std::clamp(static_cast<int>(std::lround(s.maxPileHeightDip)), 8, 56);
    const int crystalPos =
        std::clamp(static_cast<int>(s.crystalCount), 0, 36);

    SendDlgItemMessageW(hDlg, IDC_SLIDER_COUNT, TBM_SETPOS, TRUE, densityPos);
    SendDlgItemMessageW(hDlg, IDC_SLIDER_SPEED, TBM_SETPOS, TRUE, speedPos);
    SendDlgItemMessageW(hDlg, IDC_SLIDER_WIND, TBM_SETPOS, TRUE, windPos);
    SendDlgItemMessageW(hDlg, IDC_SLIDER_HEIGHT, TBM_SETPOS, TRUE, heightPos);
    SendDlgItemMessageW(hDlg, IDC_SLIDER_CRYSTALS, TBM_SETPOS, TRUE, crystalPos);

    CheckDlgButton(hDlg,
                   IDC_CHECK_MOUSE,
                   s.pointerInteractionEnabled ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hDlg,
                   IDC_CHECK_ACCUM,
                   s.accumulationEnabled ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hDlg,
                   IDC_CHECK_MELT,
                   s.bottomMeltEnabled ? BST_CHECKED : BST_UNCHECKED);

    wchar_t buf[32]{};
    swprintf_s(buf, L"%d%%", densityPos * 5);
    SetDlgItemTextW(hDlg, IDC_LABEL_COUNT, buf);
    swprintf_s(buf, L"%.2fx", static_cast<double>(speedPos) / 20.0);
    SetDlgItemTextW(hDlg, IDC_LABEL_SPEED, buf);
    swprintf_s(buf, L"%.1f", static_cast<double>(windPos - 20) / 10.0);
    SetDlgItemTextW(hDlg, IDC_LABEL_WIND, buf);
    swprintf_s(buf, L"%ddp", heightPos);
    SetDlgItemTextW(hDlg, IDC_LABEL_HEIGHT, buf);
    swprintf_s(buf, L"%d颗", crystalPos);
    SetDlgItemTextW(hDlg, IDC_LABEL_CRYSTALS, buf);
}

void ReadSettingsDialogAndPreview(HWND hDlg)
{
    auto &s = g_appSettings.snow;
    const LRESULT sel =
        SendDlgItemMessageW(hDlg, IDC_COMBO_PALETTE, CB_GETCURSEL, 0, 0);
    if (sel == 1)
        s.palette = yuki::DreamyPalette::y2kDreamy;
    else if (sel == 2)
        s.palette = yuki::DreamyPalette::pureIce;
    else if (sel == 3)
        s.palette = yuki::DreamyPalette::warmGlow;
    else
        s.palette = yuki::DreamyPalette::twilightSnowscape;

    const int densityPos = static_cast<int>(
        SendDlgItemMessageW(hDlg, IDC_SLIDER_COUNT, TBM_GETPOS, 0, 0));
    const int speedPos = static_cast<int>(
        SendDlgItemMessageW(hDlg, IDC_SLIDER_SPEED, TBM_GETPOS, 0, 0));
    const int windPos = static_cast<int>(
        SendDlgItemMessageW(hDlg, IDC_SLIDER_WIND, TBM_GETPOS, 0, 0));
    const int heightPos = static_cast<int>(
        SendDlgItemMessageW(hDlg, IDC_SLIDER_HEIGHT, TBM_GETPOS, 0, 0));
    const int crystalPos = static_cast<int>(
        SendDlgItemMessageW(hDlg, IDC_SLIDER_CRYSTALS, TBM_GETPOS, 0, 0));

    s.densityScale     = static_cast<float>(densityPos) / 20.0f;
    s.fallSpeedScale   = static_cast<float>(speedPos) / 20.0f;
    s.windStrength     = static_cast<float>(windPos - 20) / 10.0f;
    s.maxPileHeightDip = static_cast<float>(std::clamp(heightPos, 8, 56));
    s.crystalCount     = static_cast<std::uint32_t>(std::clamp(crystalPos, 0, 36));
    s.pointerInteractionEnabled =
        IsDlgButtonChecked(hDlg, IDC_CHECK_MOUSE) == BST_CHECKED;
    s.accumulationEnabled =
        IsDlgButtonChecked(hDlg, IDC_CHECK_ACCUM) == BST_CHECKED;
    s.bottomMeltEnabled =
        IsDlgButtonChecked(hDlg, IDC_CHECK_MELT) == BST_CHECKED;

    wchar_t buf[32]{};
    swprintf_s(buf, L"%d%%", densityPos * 5);
    SetDlgItemTextW(hDlg, IDC_LABEL_COUNT, buf);
    swprintf_s(buf, L"%.2fx", static_cast<double>(s.fallSpeedScale));
    SetDlgItemTextW(hDlg, IDC_LABEL_SPEED, buf);
    swprintf_s(buf, L"%.1f", static_cast<double>(s.windStrength));
    SetDlgItemTextW(hDlg, IDC_LABEL_WIND, buf);
    swprintf_s(buf, L"%ddp", static_cast<int>(std::lround(s.maxPileHeightDip)));
    SetDlgItemTextW(hDlg, IDC_LABEL_HEIGHT, buf);
    swprintf_s(buf, L"%u颗", s.crystalCount);
    SetDlgItemTextW(hDlg, IDC_LABEL_CRYSTALS, buf);

    ApplySnowConfig();
}

unsigned g_modalSnowTimerRefs = 0;
bool     g_dlgSizeMoveTimer   = false;
bool     g_dlgMenuTimer       = false;
bool     g_dlgComboTimer      = false;
bool     g_trayMenuTimer      = false;
bool     g_aboutModalTimer    = false;
bool     g_updateModalTimer   = false;

void TriggerAsyncUpdateCheck(bool fromConsoleUi)
{
    if (!g_controllerWindow)
        return;
    (void)g_updateCoordinator.StartCheck(
        g_controllerWindow, WM_APP_UPDATE_RESULT, fromConsoleUi);
    g_themeConsole.NotifyUpdateChecking();
}

void SetModalSnowTimer(bool &slot, bool active) noexcept
{
    if (slot == active)
        return;
    slot = active;
    if (!g_appOptions.useDreamyMode() || !g_controllerWindow)
        return;
    if (active)
    {
        if (g_modalSnowTimerRefs++ == 0U)
            SetTimer(g_controllerWindow, IDT_TIMER_SNOW, 16, nullptr);
    }
    else if (g_modalSnowTimerRefs > 0U && --g_modalSnowTimerRefs == 0U)
    {
        KillTimer(g_controllerWindow, IDT_TIMER_SNOW);
    }
}

INT_PTR CALLBACK Settings(HWND hDlg, UINT message, WPARAM wParam, LPARAM lParam)
{
    UNREFERENCED_PARAMETER(lParam);
    switch (message)
    {
    case WM_INITDIALOG: {
        RECT rcOwner = {};
        RECT rcDlg   = {};
        if (GetWindowRect(GetDesktopWindow(), &rcOwner) &&
            GetWindowRect(hDlg, &rcDlg))
        {
            const int dlgW    = rcDlg.right - rcDlg.left;
            const int dlgH    = rcDlg.bottom - rcDlg.top;
            const int screenW = rcOwner.right - rcOwner.left;
            const int screenH = rcOwner.bottom - rcDlg.top;
            UNREFERENCED_PARAMETER(screenH);
            const int fullH = rcOwner.bottom - rcOwner.top;
            SetWindowPos(hDlg,
                         HWND_TOP,
                         (screenW - dlgW) / 2,
                         (fullH - dlgH) / 2,
                         0,
                         0,
                         SWP_NOSIZE);
        }

        SendDlgItemMessageW(hDlg,
                            IDC_COMBO_PALETTE,
                            CB_ADDSTRING,
                            0,
                            reinterpret_cast<LPARAM>(L"暮色漫雪 · 珠光羽晶 (默认)"));
        SendDlgItemMessageW(hDlg,
                            IDC_COMBO_PALETTE,
                            CB_ADDSTRING,
                            0,
                            reinterpret_cast<LPARAM>(L"千禧梦幻 · 冰蓝粉紫"));
        SendDlgItemMessageW(hDlg,
                            IDC_COMBO_PALETTE,
                            CB_ADDSTRING,
                            0,
                            reinterpret_cast<LPARAM>(L"清透纯冰 · 蓝白柔光"));
        SendDlgItemMessageW(hDlg,
                            IDC_COMBO_PALETTE,
                            CB_ADDSTRING,
                            0,
                            reinterpret_cast<LPARAM>(L"冬日街灯 · 暖金柔光"));

        SendDlgItemMessageW(
            hDlg, IDC_SLIDER_COUNT, TBM_SETRANGE, TRUE, MAKELPARAM(0, 50));
        SendDlgItemMessageW(
            hDlg, IDC_SLIDER_SPEED, TBM_SETRANGE, TRUE, MAKELPARAM(5, 50));
        SendDlgItemMessageW(
            hDlg, IDC_SLIDER_WIND, TBM_SETRANGE, TRUE, MAKELPARAM(0, 40));
        SendDlgItemMessageW(
            hDlg, IDC_SLIDER_HEIGHT, TBM_SETRANGE, TRUE, MAKELPARAM(8, 56));
        SendDlgItemMessageW(
            hDlg, IDC_SLIDER_CRYSTALS, TBM_SETRANGE, TRUE, MAKELPARAM(0, 36));

        g_savedSettingsBaseline = g_appSettings;
        SyncSettingsDialogControls(hDlg);
        return (INT_PTR)TRUE;
    }

    case WM_ENTERSIZEMOVE:
        SetModalSnowTimer(g_dlgSizeMoveTimer, true);
        break;

    case WM_EXITSIZEMOVE:
        SetModalSnowTimer(g_dlgSizeMoveTimer, false);
        break;

    case WM_ENTERMENULOOP:
        SetModalSnowTimer(g_dlgMenuTimer, true);
        break;

    case WM_EXITMENULOOP:
        SetModalSnowTimer(g_dlgMenuTimer, false);
        break;

    case WM_HSCROLL:
        ReadSettingsDialogAndPreview(hDlg);
        return (INT_PTR)TRUE;

    case WM_COMMAND: {
        const WORD cmd  = LOWORD(wParam);
        const WORD code = HIWORD(wParam);
        if (cmd == IDC_COMBO_PALETTE)
        {
            if (code == CBN_DROPDOWN)
                SetModalSnowTimer(g_dlgComboTimer, true);
            else if (code == CBN_CLOSEUP)
                SetModalSnowTimer(g_dlgComboTimer, false);
            else if (code == CBN_SELCHANGE)
            {
                ReadSettingsDialogAndPreview(hDlg);
                return (INT_PTR)TRUE;
            }
        }
        if (cmd == IDC_CHECK_MOUSE || cmd == IDC_CHECK_ACCUM ||
            cmd == IDC_CHECK_MELT)
        {
            ReadSettingsDialogAndPreview(hDlg);
            return (INT_PTR)TRUE;
        }
        if (cmd == IDC_BTN_CLEAR_SNOW)
        {
            g_dreamyEngine.clearAccumulatedSnow();
            return (INT_PTR)TRUE;
        }
        if (cmd == IDC_BTN_RESET)
        {
            g_appSettings.snow = yuki::DreamySnowConfig{};
            ApplySnowConfig();
            SyncSettingsDialogControls(hDlg);
            return (INT_PTR)TRUE;
        }
        if (cmd == IDOK)
        {
            ReadSettingsDialogAndPreview(hDlg);
            g_savedSettingsBaseline = g_appSettings;
            (void)yuki::windows::SaveAppSettings(g_settingsPath, g_appSettings);
            DestroyWindow(hDlg);
            g_hSettingsDlg = nullptr;
            return (INT_PTR)TRUE;
        }
        if (cmd == IDCANCEL)
        {
            g_appSettings = g_savedSettingsBaseline;
            ApplySnowConfig();
            DestroyWindow(hDlg);
            g_hSettingsDlg = nullptr;
            return (INT_PTR)TRUE;
        }
        break;
    }

    case WM_NCDESTROY:
        SetModalSnowTimer(g_dlgSizeMoveTimer, false);
        SetModalSnowTimer(g_dlgMenuTimer, false);
        SetModalSnowTimer(g_dlgComboTimer, false);
        if (g_hSettingsDlg == hDlg)
            g_hSettingsDlg = nullptr;
        break;
    }
    return (INT_PTR)FALSE;
}

void UpdateNotifyIconTip() noexcept
{
    if (!g_nid.hWnd)
        return;
    wcscpy_s(g_nid.szTip,
             g_appSettings.paused
                 ? L"Yuki 桌面梦幻飘雪 · 已暂停 (双击恢复 / 右键设置)"
                 : L"Yuki 桌面梦幻飘雪 · 飘雪中 (双击暂停 / 右键设置)");
    g_nid.uFlags = NIF_TIP;
    (void)Shell_NotifyIconW(NIM_MODIFY, &g_nid);
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
}

void InitNotifyIcon(HWND hWnd)
{
    g_nid.cbSize           = sizeof(NOTIFYICONDATA);
    g_nid.hWnd             = hWnd;
    g_nid.uID              = ID_TRAY_ICON;
    g_nid.uFlags           = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;
    const int cxSm         = GetSystemMetrics(SM_CXSMICON);
    const int cySm         = GetSystemMetrics(SM_CYSMICON);
    g_nid.hIcon            = static_cast<HICON>(LoadImageW(
        hInst,
        MAKEINTRESOURCEW(IDI_SNOW),
        IMAGE_ICON,
        cxSm > 0 ? cxSm : 16,
        cySm > 0 ? cySm : 16,
        LR_DEFAULTCOLOR));
    if (!g_nid.hIcon)
        g_nid.hIcon = LoadIcon(hInst, MAKEINTRESOURCE(IDI_SNOW));
    if (!g_nid.hIcon)
        g_nid.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wcscpy_s(g_nid.szTip,
             g_appSettings.paused
                 ? L"Yuki 桌面梦幻飘雪 · 已暂停 (双击恢复 / 右键设置)"
                 : L"Yuki 桌面梦幻飘雪 · 飘雪中 (双击暂停 / 右键设置)");
    Shell_NotifyIcon(NIM_ADD, &g_nid);
}

void DeleteNotifyIcon() { Shell_NotifyIcon(NIM_DELETE, &g_nid); }

void CleanupWindowResources(HWND hWnd)
{
    KillTimer(hWnd, IDT_TIMER_SNOW);
    KillTimer(hWnd, IDT_TIMER_DISPLAY_RETRY);
    KillTimer(hWnd, IDT_TIMER_WINDOW_SCENE);
    if (g_displayPowerNotify != nullptr)
    {
        (void)UnregisterPowerSettingNotification(g_displayPowerNotify);
        g_displayPowerNotify = nullptr;
    }
    if (g_wtsSessionRegistered)
    {
        (void)WTSUnRegisterSessionNotification(hWnd);
        g_wtsSessionRegistered = false;
    }
    StopWindowSceneProvider();
    g_themeConsole.CloseWithoutRollback();
    if (g_hSettingsDlg && IsWindow(g_hSettingsDlg))
        DestroyWindow(g_hSettingsDlg);
    DeleteNotifyIcon();
}

BOOL RunDreamyMessageLoop(MSG &message)
{
    HANDLE timer = CreateWaitableTimerExW(
        nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!timer)
        timer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
    if (!timer)
        return -1;

    auto deadline = SteadyClock::now();
    const auto period = [] {
        const bool idle = yuki::windows::ShouldIdleMainLoopCadence(
            g_windowSceneSnapshot, MakeRuntimeSuspendInputs());
        const double seconds = idle ? 0.5 : (1.0 / 60.0);
        return std::chrono::duration_cast<SteadyClock::duration>(
            std::chrono::duration<double>(seconds));
    };
    auto cadence = period();

    for (;;)
    {
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
        {
            if (message.message == WM_QUIT)
            {
                CloseHandle(timer);
                return 0;
            }
            if (!g_hSettingsDlg || !IsDialogMessageW(g_hSettingsDlg, &message))
            {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            if (SteadyClock::now() >= deadline)
                break;
        }

        const auto currentCadence = period();
        if (currentCadence != cadence)
        {
            cadence = currentCadence;
            ResetFrameClock();
            deadline = SteadyClock::now();
        }
        if (SteadyClock::now() >= deadline)
        {
            if (g_controllerWindow)
                SendMessageW(g_controllerWindow, WM_TIMER, IDT_TIMER_SNOW, 0);
            deadline += cadence;
            const auto now = SteadyClock::now();
            if (deadline <= now)
                deadline += cadence * ((now - deadline) / cadence + 1);
        }

        const auto remaining = deadline - SteadyClock::now();
        LARGE_INTEGER due{};
        due.QuadPart = -std::max<LONGLONG>(
            1,
            static_cast<LONGLONG>(std::ceil(
                std::chrono::duration<double>(remaining).count() * 1.0e7)));
        if (!SetWaitableTimerEx(timer, &due, 0, nullptr, nullptr, nullptr, 0) ||
            MsgWaitForMultipleObjectsEx(
                1, &timer, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE) ==
                WAIT_FAILED)
        {
            const DWORD error = GetLastError();
            CloseHandle(timer);
            SetLastError(error);
            return -1;
        }
    }
}

int APIENTRY wWinMain(_In_ HINSTANCE     hInstance,
                      _In_opt_ HINSTANCE hPrevInstance,
                      _In_ LPWSTR        lpCmdLine,
                      _In_ int           nCmdShow)
{
    // The manifest is authoritative. The setter is only a compatibility
    // fallback for launch environments that did not activate it.
    if (!AreDpiAwarenessContextsEqual(
            GetThreadDpiAwarenessContext(),
            DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
    {
        if (!SetProcessDpiAwarenessContext(
                DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) &&
            GetLastError() != ERROR_ACCESS_DENIED)
            return 1;
    }
    if (!AreDpiAwarenessContextsEqual(
            GetThreadDpiAwarenessContext(),
            DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
        return 1;

    // Window-scene virtual-desktop filtering is best-effort, but every COM
    // interface it owns still lives on the controller STA and is released
    // before this guard uninitializes the apartment.
    const ScopedComApartment comApartment;

    UNREFERENCED_PARAMETER(hPrevInstance);
    UNREFERENCED_PARAMETER(lpCmdLine);

    InitializeLogging();
    g_sessionToken =
        (static_cast<std::uint64_t>(GetCurrentProcessId()) << 32) ^
        static_cast<std::uint64_t>(GetTickCount64());
    if (!ParseOptions())
    {
        LogMessage(L"ERROR: invalid command line; supported options are "
                   L"--seed <uint32>, --m1-soak-seconds <seconds>, "
                   L"--m3-debug-overlay, --legacy-snow, --silent, --autostart, "
                   L"and --quit-after <seconds>");
        ShutdownLogging();
        return 1;
    }

    if (!g_appOptions.IsM1Soak())
    {
        g_singleInstanceMutex = CreateMutexW(
            nullptr, FALSE, L"Local\\YukiDreamySnowSingleInstanceMutex");
        if (g_singleInstanceMutex != nullptr &&
            GetLastError() == ERROR_ALREADY_EXISTS)
        {
            if (!g_appOptions.silentStart)
            {
                if (const HWND existing = FindWindowW(L"SnowWindowClass", nullptr))
                    PostMessageW(existing, WM_OPEN_SETTINGS_REMOTE, 0, 0);
            }
            CloseHandle(g_singleInstanceMutex);
            g_singleInstanceMutex = nullptr;
            ShutdownLogging();
            return 0;
        }
    }

    g_taskbarCreatedMessage = RegisterWindowMessageW(L"TaskbarCreated");
    g_settingsPath          = yuki::windows::DefaultSettingsFilePath();
    g_appSettings           = yuki::windows::LoadAppSettings(g_settingsPath);
    g_savedSettingsBaseline = g_appSettings;
    if (!g_appOptions.IsM1Soak())
        (void)yuki::windows::SyncStartupShortcutIfPresent();
    if (g_appOptions.IsM1Soak() && g_logFile == INVALID_HANDLE_VALUE)
    {
        LogMessage(L"ERROR: M1 soak requires a writable local log file");
        ShutdownLogging();
        return 5;
    }

#ifdef _DEBUG
    constexpr const wchar_t *configuration = L"Debug";
#else
    constexpr const wchar_t *configuration = L"Release";
#endif
    LogMessage(L"session_start pid=%lu session=%llu configuration=%ls "
               L"soak_seconds=%u log=%ls com=0x%08X",
               GetCurrentProcessId(),
               static_cast<unsigned long long>(g_sessionToken),
               configuration,
               g_appOptions.soakSeconds,
               g_logPath.empty() ? L"debug-output-only" : g_logPath.c_str(),
               static_cast<unsigned int>(comApartment.result()));

    INITCOMMONCONTROLSEX icex = {};
    icex.dwSize = sizeof(INITCOMMONCONTROLSEX);
    icex.dwICC  = ICC_WIN95_CLASSES;  // 启用滑块等控件
    if (!InitCommonControlsEx(&icex))
        LogMessage(L"WARNING: InitCommonControlsEx failed error=%lu", GetLastError());

    LoadStringW(hInstance, IDS_APP_TITLE, szTitle, MAX_LOADSTRING);
    // 保留稳定的 controller 类名，便于日志和平台排障识别。
    wcscpy_s(szWindowClass, MAX_LOADSTRING, L"SnowWindowClass");

    if (!MyRegisterClass(hInstance))
    {
        LogMessage(L"ERROR: RegisterClassExW failed error=%lu", GetLastError());
        ShutdownLogging();
        return 1;
    }

    if (!InitInstance(hInstance, nCmdShow))
    {
        LogMessage(L"ERROR: window initialization failed error=%lu", GetLastError());
        DiscardAllGraphicsResources();
        ShutdownLogging();
        return 1;
    }

    // 主循环前的数据初始化
    POINT initialPointer = {};
    const bool initialPointerValid = GetCursorPos(&initialPointer) != FALSE;
    const SteadyClock::time_point initialTime = SteadyClock::now();
    const std::int64_t initialTimestampNanoseconds =
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            initialTime.time_since_epoch())
            .count();
    const yuki::DesktopSnapshot initialSnapshot = g_sceneAdapter.BuildSnapshot(
        g_displayRegistry,
        g_windowSceneSnapshot,
        g_systemSceneObstacles,
        initialPointer,
        initialPointerValid,
        initialTimestampNanoseconds);
    g_sceneTracker.reset();
    g_trackedScene = g_sceneTracker.reconcile(initialSnapshot);
    ApplySnowConfig();
    const std::uint32_t seed =
        g_appOptions.hasRandomSeed
            ? g_appOptions.randomSeed
            : static_cast<std::uint32_t>(std::random_device{}());
    g_simulation.reset(seed, g_trackedScene, g_snowConfig);
    g_dreamyEngine.setSeed(seed);
    g_dreamyEngine.setConfig(g_appSettings.snow);
    g_dreamyEngine.reset(g_trackedScene);
    g_fixedStepScheduler.reset();
    g_previousFrameTime = initialTime;
    g_hasPreviousFrameTime = true;
    g_sceneEpochVerified = true;
    const std::uint64_t initialCommittedSequence =
        LogTopologyRefreshOutcome(L"committed", false, true);
    g_lastCommittedTopologySequence = initialCommittedSequence;
    LogTaskbarCarrierState(
        initialCommittedSequence,
        TaskbarSceneStateName(g_taskbarSceneReadiness.state()),
        L"topology_commit",
        g_taskbarCarrierLogContext);
    g_pendingTopologySettled = {
        true,
        true,
        initialCommittedSequence,
        GetTickCount64(),
        g_taskbarSceneReadiness.state(),
        g_verifiedTaskbarObservedCount};
    const yuki::SimulationStats initialStats = g_simulation.stats();
    LogMessage(L"engine_initialized seed=%u particles=%zu displays=%zu mode=%ls",
               initialStats.seed,
               initialStats.particleCount,
               g_displayRegistry.records().size(),
               g_appOptions.useDreamyMode() ? L"dreamy_y2k" : L"legacy");

    if (!QueryPerformanceFrequency(&g_frameStatistics.frequency) ||
        g_frameStatistics.frequency.QuadPart <= 0)
    {
        LogMessage(L"ERROR: QueryPerformanceFrequency failed error=%lu",
                   GetLastError());
        g_exitCode = 1;
        DestroyWindow(g_nid.hWnd);
    }
    g_runStartMs = GetTickCount64();
    if (!g_appOptions.IsM1Soak())
    {
        g_initialGdiObjects =
            GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        g_initialUserObjects =
            GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
        g_systemResourceBaselineAttempted = true;
        g_systemResourceBaselineCaptured =
            g_initialGdiObjects != 0 && g_initialUserObjects != 0 &&
            GetProcessHandleCount(GetCurrentProcess(),
                                  &g_initialProcessHandles) != FALSE;
    }

    MSG  msg = {};
    BOOL getMessageResult = FALSE;

    if (g_appOptions.useDreamyMode())
    {
        if (!g_appOptions.silentStart && g_appOptions.quitAfterSeconds == 0 &&
            g_controllerWindow != nullptr)
        {
            PostMessageW(g_controllerWindow, WM_COMMAND, IDM_TRAY_SETTING, 0);
        }
        getMessageResult = RunDreamyMessageLoop(msg);
    }
    else
    {
        while ((getMessageResult = GetMessage(&msg, nullptr, 0, 0)) > 0)
        {
            if (!g_hSettingsDlg || !IsDialogMessage(g_hSettingsDlg, &msg))
            {
                TranslateMessage(&msg);
                DispatchMessage(&msg);
            }
        }
    }

    if (getMessageResult == -1)
    {
        const DWORD error = GetLastError();
        LogMessage(L"ERROR: GetMessageW failed error=%lu", error);
        g_exitCode = 4;

        if (!IsWindow(g_nid.hWnd) || !DestroyWindow(g_nid.hWnd))
            CleanupWindowResources(g_nid.hWnd);
    }

    DiscardAllGraphicsResources();
    if (g_singleInstanceMutex != nullptr)
    {
        CloseHandle(g_singleInstanceMutex);
        g_singleInstanceMutex = nullptr;
    }
    const yuki::SimulationStats finalStats = g_simulation.stats();
    const yuki::windows::D2DParticleRendererStats finalRendererStats =
        AggregateRendererStats();
    DWORD shutdownProcessHandles = 0;
    const bool shutdownHandleCountCaptured =
        GetProcessHandleCount(GetCurrentProcess(), &shutdownProcessHandles) !=
        FALSE;
    const DWORD shutdownGdiObjects =
        GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    const DWORD shutdownUserObjects =
        GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    const bool windowSceneHookResourcesBalanced =
        g_windowSceneHookStartCount == g_windowSceneHookStopCount &&
        !g_windowSceneHookActive && !g_windowSceneProvider;
    const bool windowSceneCoherent = WindowSceneSnapshotIsCoherent();
    const bool resourcesBalanced =
        finalRendererStats.factoryCreateCount ==
            finalRendererStats.factoryReleaseCount &&
        finalRendererStats.renderTargetCreateCount ==
            finalRendererStats.renderTargetReleaseCount &&
        finalRendererStats.bitmapCreateCount ==
            finalRendererStats.bitmapReleaseCount &&
        !finalRendererStats.factoryActive &&
        !finalRendererStats.renderTargetActive &&
        !finalRendererStats.bitmapActive &&
        g_overlayCreateCount == g_overlayDestroyCount &&
        g_overlays.empty() && windowSceneHookResourcesBalanced;
    const bool systemResourcesStable =
        !g_appOptions.IsM1Soak() ||
        (g_systemResourceBaselineCaptured &&
         g_systemResourceFinalCaptured && g_systemResourcesStable);
    const bool taskbarCarrierStateCoherent =
        TaskbarCarrierStateIsCoherent();

    if (g_appOptions.IsM1Soak())
    {
        if (!taskbarCarrierStateCoherent || !windowSceneCoherent)
            g_failureSeen = true;
        if ((!g_soakCompleted || g_failureSeen) && g_exitCode == 0)
            g_exitCode = 2;
        if (!resourcesBalanced && g_exitCode == 0)
            g_exitCode = 3;
        if (!systemResourcesStable && g_exitCode == 0)
            g_exitCode = 7;
    }
    LogMessage(
        L"session_end pid=%lu session=%llu result=%d failure_seen=%u "
        L"factory_create=%llu "
        L"factory_release=%llu target_create=%llu "
        L"target_release=%llu bitmap_create=%llu bitmap_release=%llu "
        L"overlay_create=%llu overlay_destroy=%llu "
         L"active_gdi=%lu/%lu active_user=%lu/%lu active_handles=%lu/%lu "
         L"shutdown_gdi=%lu shutdown_user=%lu shutdown_handles=%lu "
         L"shutdown_handles_captured=%u resources_balanced=%u system_stable=%u "
         L"scene_epoch_valid=%u taskbar_observed=%zu mismatch=%llu "
         L"taskbar_state=%ls taskbar_carriers=%zu stale=0 "
         L"error_carrier=%u taskbar_coherent=%u "
         L"window_scene_health=%ls window_scene_coherent=%u "
         L"window_scene_captures=%llu window_scene_failures=%llu "
         L"window_scene_wakes=%llu windows=%zu fragments=%zu spans=%zu "
         L"identity_bindings=%zu queued_hints=%zu hook_starts=%llu "
         L"hook_stops=%llu hook_active=%u hook_balanced=%u",
        GetCurrentProcessId(),
        static_cast<unsigned long long>(g_sessionToken),
        g_exitCode,
        g_failureSeen ? 1u : 0u,
        static_cast<unsigned long long>(finalRendererStats.factoryCreateCount),
        static_cast<unsigned long long>(finalRendererStats.factoryReleaseCount),
        static_cast<unsigned long long>(
            finalRendererStats.renderTargetCreateCount),
        static_cast<unsigned long long>(
            finalRendererStats.renderTargetReleaseCount),
        static_cast<unsigned long long>(finalRendererStats.bitmapCreateCount),
        static_cast<unsigned long long>(finalRendererStats.bitmapReleaseCount),
        static_cast<unsigned long long>(g_overlayCreateCount),
        static_cast<unsigned long long>(g_overlayDestroyCount),
        g_initialGdiObjects,
        g_finalActiveGdiObjects,
        g_initialUserObjects,
        g_finalActiveUserObjects,
        g_initialProcessHandles,
        g_finalActiveProcessHandles,
        shutdownGdiObjects,
        shutdownUserObjects,
        shutdownProcessHandles,
         shutdownHandleCountCaptured ? 1u : 0u,
         resourcesBalanced ? 1u : 0u,
         systemResourcesStable ? 1u : 0u,
         g_sceneEpochVerified ? 1u : 0u,
         g_verifiedTaskbarObservedCount,
         static_cast<unsigned long long>(g_taskbarGeometryMismatchCount),
         TaskbarSceneStateName(g_taskbarSceneReadiness.state()),
         g_taskbarCarrierLogContext.carrierCount,
         g_taskbarCarrierLogContext.errorCarrier ? 1u : 0u,
         taskbarCarrierStateCoherent ? 1u : 0u,
         WindowSceneHealthName(g_windowSceneSnapshot.health),
         windowSceneCoherent ? 1u : 0u,
         static_cast<unsigned long long>(g_windowSceneCaptureCount),
         static_cast<unsigned long long>(g_windowSceneFailureCount),
         static_cast<unsigned long long>(
             g_windowSceneEventWakeCount.load(std::memory_order_relaxed)),
         g_windowSceneWindowCount,
         g_windowSceneFragmentCount,
         g_windowSceneVisibleSpanCount,
         g_windowSceneFinalIdentityBindings,
         g_windowSceneFinalQueuedHints,
         static_cast<unsigned long long>(g_windowSceneHookStartCount),
         static_cast<unsigned long long>(g_windowSceneHookStopCount),
         g_windowSceneHookActive ? 1u : 0u,
         windowSceneHookResourcesBalanced ? 1u : 0u);

    if (g_appOptions.IsM1Soak())
    {
        const bool resultLogged =
            LogMessage(L"M1_SOAK_RESULT status=%ls exit_code=%d completed=%u "
                       L"invalid=%zu resources_balanced=%u frames=%llu "
                       L"max_gap_ms=%llu cycles=%zu resets=%zu system_stable=%u "
                       L"log_write_failed=%u scene_epoch_valid=%u "
                       L"taskbar_observed=%zu mismatch=%llu taskbar_state=%ls "
                       L"taskbar_carriers=%zu stale=0 error_carrier=%u "
                       L"taskbar_coherent=%u window_scene_health=%ls "
                       L"window_scene_coherent=%u window_scene_captures=%llu "
                       L"window_scene_failures=%llu window_scene_wakes=%llu "
                       L"windows=%zu fragments=%zu spans=%zu "
                       L"identity_bindings=%zu queued_hints=%zu "
                       L"hook_starts=%llu hook_stops=%llu hook_active=%u "
                       L"hook_balanced=%u",
                       g_exitCode == 0 ? L"PASS" : L"FAIL",
                       g_exitCode,
                       g_soakCompleted ? 1u : 0u,
                       finalStats.invalidParticleCount,
                       resourcesBalanced ? 1u : 0u,
                       static_cast<unsigned long long>(g_totalFrameCount),
                       static_cast<unsigned long long>(g_largestTickGapMs),
                       g_cycleIndex,
                       g_forcedResourceResetCount,
                       systemResourcesStable ? 1u : 0u,
                       g_logWriteFailed ? 1u : 0u,
                       g_sceneEpochVerified ? 1u : 0u,
                       g_verifiedTaskbarObservedCount,
                       static_cast<unsigned long long>(
                           g_taskbarGeometryMismatchCount),
                       TaskbarSceneStateName(g_taskbarSceneReadiness.state()),
                       g_taskbarCarrierLogContext.carrierCount,
                       g_taskbarCarrierLogContext.errorCarrier ? 1u : 0u,
                       taskbarCarrierStateCoherent ? 1u : 0u,
                       WindowSceneHealthName(g_windowSceneSnapshot.health),
                       windowSceneCoherent ? 1u : 0u,
                       static_cast<unsigned long long>(
                           g_windowSceneCaptureCount),
                       static_cast<unsigned long long>(
                           g_windowSceneFailureCount),
                       static_cast<unsigned long long>(
                           g_windowSceneEventWakeCount.load(
                               std::memory_order_relaxed)),
                       g_windowSceneWindowCount,
                       g_windowSceneFragmentCount,
                       g_windowSceneVisibleSpanCount,
                       g_windowSceneFinalIdentityBindings,
                       g_windowSceneFinalQueuedHints,
                       static_cast<unsigned long long>(
                           g_windowSceneHookStartCount),
                       static_cast<unsigned long long>(
                           g_windowSceneHookStopCount),
                       g_windowSceneHookActive ? 1u : 0u,
                       windowSceneHookResourcesBalanced ? 1u : 0u);
        if (!resultLogged)
        {
            wchar_t fallback[1024] = {};
            _snwprintf_s(
                fallback,
                ARRAYSIZE(fallback),
                _TRUNCATE,
                L"M1_SOAK_RESULT status=FAIL exit_code=%d completed=%u "
                 L"invalid=%zu resources_balanced=%u frames=%llu "
                 L"max_gap_ms=%llu cycles=%zu resets=%zu system_stable=0 "
                 L"log_write_failed=1 scene_epoch_valid=%u "
                  L"taskbar_observed=%zu mismatch=%llu taskbar_state=%ls "
                  L"taskbar_carriers=%zu stale=0 error_carrier=%u "
                  L"taskbar_coherent=%u window_scene_health=%ls "
                  L"window_scene_coherent=%u window_scene_captures=%llu "
                  L"window_scene_failures=%llu hook_starts=%llu "
                  L"hook_stops=%llu hook_active=%u hook_balanced=%u\r\n",
                g_exitCode,
                g_soakCompleted ? 1u : 0u,
                finalStats.invalidParticleCount,
                resourcesBalanced ? 1u : 0u,
                static_cast<unsigned long long>(g_totalFrameCount),
                 static_cast<unsigned long long>(g_largestTickGapMs),
                 g_cycleIndex,
                 g_forcedResourceResetCount,
                 g_sceneEpochVerified ? 1u : 0u,
                 g_verifiedTaskbarObservedCount,
                 static_cast<unsigned long long>(
                     g_taskbarGeometryMismatchCount),
                 TaskbarSceneStateName(g_taskbarSceneReadiness.state()),
                 g_taskbarCarrierLogContext.carrierCount,
                 g_taskbarCarrierLogContext.errorCarrier ? 1u : 0u,
                 taskbarCarrierStateCoherent ? 1u : 0u,
                 WindowSceneHealthName(g_windowSceneSnapshot.health),
                 windowSceneCoherent ? 1u : 0u,
                 static_cast<unsigned long long>(g_windowSceneCaptureCount),
                 static_cast<unsigned long long>(g_windowSceneFailureCount),
                 static_cast<unsigned long long>(
                     g_windowSceneHookStartCount),
                 static_cast<unsigned long long>(g_windowSceneHookStopCount),
                 g_windowSceneHookActive ? 1u : 0u,
                 windowSceneHookResourcesBalanced ? 1u : 0u);
            OutputDebugStringW(fallback);
        }
    }

    ShutdownLogging();
    return g_exitCode != 0 ? g_exitCode : static_cast<int>(msg.wParam);
}

ATOM MyRegisterClass(HINSTANCE hInstance)
{
    WNDCLASSEXW wcex = {};
    wcex.cbSize        = sizeof(WNDCLASSEX);
    wcex.style         = CS_HREDRAW | CS_VREDRAW;
    wcex.lpfnWndProc   = WndProc;
    wcex.cbClsExtra    = 0;
    wcex.cbWndExtra    = 0;
    wcex.hInstance     = hInstance;
    wcex.hIcon         = LoadIcon(hInstance, MAKEINTRESOURCE(IDI_SNOW));
    wcex.hCursor       = LoadCursor(nullptr, IDC_ARROW);
    wcex.lpszMenuName  = nullptr;
    wcex.lpszClassName = szWindowClass;
    wcex.hIconSm       = LoadIcon(wcex.hInstance, MAKEINTRESOURCE(IDI_SMALL));
    wcex.hbrBackground = nullptr;

    const ATOM controllerClass = RegisterClassExW(&wcex);
    if (!controllerClass)
        return 0;

    WNDCLASSEXW overlayClass = wcex;
    overlayClass.style = CS_HREDRAW | CS_VREDRAW;
    overlayClass.lpfnWndProc = OverlayWndProc;
    overlayClass.hCursor = nullptr;
    overlayClass.lpszClassName = kOverlayWindowClass;
    if (!RegisterClassExW(&overlayClass))
        return 0;
    return controllerClass;
}

bool RefreshDisplayOverlays(bool initial)
{
    const std::vector<yuki::windows::NativeDisplayRecord> oldRecords =
        g_displayRegistry.records();
    struct OldOverlayPlacement
    {
        OverlayWindow *overlay = nullptr;
        RECT           rect{};
        bool           valid = false;
    };
    std::vector<OldOverlayPlacement> oldPlacements;
    oldPlacements.reserve(g_overlays.size());
    for (const auto &overlay : g_overlays)
    {
        OldOverlayPlacement placement;
        placement.overlay = overlay.get();
        placement.valid = overlay->window && IsWindow(overlay->window) &&
                          GetWindowRect(overlay->window, &placement.rect);
        oldPlacements.push_back(placement);
    }
    const bool hadLastKnownGood =
        !oldRecords.empty() && OverlayTopologyIsExact();
    if ((!oldRecords.empty() || !g_overlays.empty()) && !hadLastKnownGood)
    {
        LogMessage(L"ERROR: existing overlay topology is not exact before refresh");
        return false;
    }

    yuki::windows::DisplayTopologyDiff diff;
    const yuki::windows::DisplayEnumerationResult result =
        g_displayRegistry.refresh(diff);
    g_lastDisplayRefreshDiff = {
        diff.added.size(), diff.updated.size(), diff.removed.size()};
    if (!result.succeeded)
    {
        LogMessage(L"WARNING: display enumeration failed error=%lu", result.error);
        g_displayRefreshRetryPending = hadLastKnownGood;
        if (hadLastKnownGood)
            [[maybe_unused]] const std::uint64_t rollbackSequence =
                LogTopologyRefreshOutcome(L"rolled_back", true, false);
        return hadLastKnownGood;
    }

    VerifiedObstacleCapture verifiedObstacles = CaptureVerifiedObstacles(
        g_displayRegistry.records(),
        oldRecords,
        g_verifiedTaskbarRects,
        g_verifiedPrimaryTaskbarRects,
        initial ? L"initial_pre_overlay" : L"refresh_pre_overlay");
    if (!verifiedObstacles.succeeded)
    {
        LogVerifiedObstacleFailure(
            initial ? L"initial_pre_overlay" : L"refresh_pre_overlay",
            verifiedObstacles,
            result.records.size(),
            L"continue_taskbar_pending");
    }

    const auto rectsEqual = [](const RECT &lhs, const RECT &rhs) noexcept {
        return lhs.left == rhs.left && lhs.top == rhs.top &&
               lhs.right == rhs.right && lhs.bottom == rhs.bottom;
    };
    const auto recordFor = [](const std::vector<
                                  yuki::windows::NativeDisplayRecord> &records,
                              yuki::DisplayId id)
        -> const yuki::windows::NativeDisplayRecord * {
        for (const auto &record : records)
        {
            if (record.id == id)
                return &record;
        }
        return nullptr;
    };
    std::vector<OverlayWindow *> createdOverlays;

    const auto rollback = [&]() -> bool {
        bool restored = true;
        for (OverlayWindow *created : createdOverlays)
        {
            const auto found = std::find_if(
                g_overlays.begin(), g_overlays.end(), [created](const auto &item) {
                    return item.get() == created;
                });
            if (found == g_overlays.end())
                continue;
            (*found)->renderer.DiscardAllResources();
            const auto stats = (*found)->renderer.GetStats();
            if ((*found)->window && IsWindow((*found)->window) &&
                !DestroyWindow((*found)->window))
            {
                LogMessage(L"ERROR: rollback overlay destroy failed display=%llu error=%lu",
                           static_cast<unsigned long long>(
                               (*found)->displayId.value),
                           GetLastError());
                restored = false;
                continue;
            }
            RetireRendererStats(stats);
            g_overlays.erase(found);
        }
        for (const OldOverlayPlacement &placement : oldPlacements)
        {
            if (!placement.valid || !placement.overlay->window ||
                !IsWindow(placement.overlay->window))
                continue;
            if (!SetWindowPos(placement.overlay->window,
                              HWND_TOPMOST,
                              placement.rect.left,
                              placement.rect.top,
                              placement.rect.right - placement.rect.left,
                              placement.rect.bottom - placement.rect.top,
                              SWP_NOACTIVATE | SWP_SHOWWINDOW))
                restored = false;
        }
        [[maybe_unused]] const yuki::windows::DisplayTopologyDiff rollbackDiff =
            g_displayRegistry.reconcile(oldRecords);
        const yuki::windows::DisplayRollbackState rollbackState =
            yuki::windows::ClassifyDisplayRollbackState(
                restored,
                hadLastKnownGood,
                OverlayTopologyIsExact(),
                g_displayRegistry.records().empty(),
                g_overlays.empty());
        const bool restoredToLastKnownGood =
            rollbackState ==
            yuki::windows::DisplayRollbackState::lastKnownGood;
        const bool restoredToEmpty =
            rollbackState == yuki::windows::DisplayRollbackState::empty;
        if (restoredToLastKnownGood || restoredToEmpty)
        {
            LogMessage(L"WARNING: display topology transaction rolled back state=%ls",
                       restoredToLastKnownGood ? L"last_known_good" : L"empty");
        }
        else
        {
            LogMessage(L"ERROR: display topology rollback could not restore previous state");
        }
        g_displayRefreshRetryPending = restoredToLastKnownGood;
        if (restoredToLastKnownGood)
            [[maybe_unused]] const std::uint64_t rollbackSequence =
                LogTopologyRefreshOutcome(L"rolled_back", true, false);
        // Runtime refresh uses true to retain its LKG and arm another retry.
        // Initial clean-empty rollback deliberately returns false so the
        // bounded synchronous startup loop performs the next fresh attempt.
        return restoredToLastKnownGood;
    };

    bool transactionSucceeded = true;
    for (const auto &display : g_displayRegistry.records())
    {
        auto existing = std::find_if(
            g_overlays.begin(), g_overlays.end(), [&display](const auto &entry) {
                return entry->displayId == display.id;
            });
        const int width  = display.monitorRect.right - display.monitorRect.left;
        const int height = display.monitorRect.bottom - display.monitorRect.top;
        if (existing == g_overlays.end())
        {
            auto overlay = std::make_unique<OverlayWindow>();
            overlay->displayId = display.id;
            overlay->window = CreateWindowExW(
                WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST |
                    WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE |
                    (g_appOptions.useDreamyMode() ? WS_EX_NOREDIRECTIONBITMAP : 0),
                kOverlayWindowClass,
                szTitle,
                WS_POPUP,
                display.monitorRect.left,
                display.monitorRect.top,
                width,
                height,
                g_controllerWindow,
                nullptr,
                hInst,
                overlay.get());
            if (!overlay->window)
            {
                LogMessage(L"ERROR: overlay create failed display=%llu error=%lu",
                           static_cast<unsigned long long>(display.id.value),
                           GetLastError());
                transactionSucceeded = false;
                break;
            }
            if (!SetLayeredWindowAttributes(overlay->window, 0, 255, LWA_ALPHA))
            {
                LogMessage(L"WARNING: overlay alpha setup failed error=%lu",
                           GetLastError());
                transactionSucceeded = false;
            }
            MARGINS margins = {-1, -1, -1, -1};
            const HRESULT frameResult =
                g_appOptions.useDreamyMode()
                    ? S_OK
                    : DwmExtendFrameIntoClientArea(overlay->window, &margins);
            if (FAILED(frameResult))
            {
                LogMessage(L"WARNING: overlay DWM setup failed hr=0x%08X",
                           static_cast<unsigned int>(frameResult));
                transactionSucceeded = false;
            }
            ShowWindow(overlay->window, SW_SHOWNOACTIVATE);
            UpdateWindow(overlay->window);
            RECT actual = {};
            if (!GetWindowRect(overlay->window, &actual) ||
                !rectsEqual(actual, display.monitorRect))
            {
                LogMessage(L"ERROR: overlay rect mismatch display=%llu",
                           static_cast<unsigned long long>(display.id.value));
                transactionSucceeded = false;
            }
            LogMessage(L"overlay_ready display=%llu device=%ls stable_key=%ls "
                       L"rect=(%ld,%ld)-(%ld,%ld) dpi=%u",
                       static_cast<unsigned long long>(display.id.value),
                       display.deviceName.c_str(),
                       display.stableKey.empty() ? L"-" :
                                                   display.stableKey.c_str(),
                       display.monitorRect.left,
                       display.monitorRect.top,
                       display.monitorRect.right,
                       display.monitorRect.bottom,
                       display.dpi);
            OverlayWindow *created = overlay.get();
            g_overlays.push_back(std::move(overlay));
            createdOverlays.push_back(created);
            if (!transactionSucceeded)
                break;
        }
        else
        {
            if (!(*existing)->window || !IsWindow((*existing)->window) ||
                !SetWindowPos((*existing)->window,
                              HWND_TOPMOST,
                              display.monitorRect.left,
                              display.monitorRect.top,
                              width,
                              height,
                              SWP_NOACTIVATE | SWP_SHOWWINDOW))
            {
                LogMessage(L"WARNING: overlay update failed display=%llu error=%lu",
                           static_cast<unsigned long long>(display.id.value),
                           GetLastError());
                transactionSucceeded = false;
                break;
            }
            RECT actual = {};
            if (!GetWindowRect((*existing)->window, &actual) ||
                !rectsEqual(actual, display.monitorRect))
            {
                LogMessage(L"ERROR: overlay rect mismatch display=%llu",
                           static_cast<unsigned long long>(display.id.value));
                transactionSucceeded = false;
                break;
            }
            if (initial || !diff.empty())
            {
                LogMessage(L"overlay_ready display=%llu device=%ls stable_key=%ls "
                           L"rect=(%ld,%ld)-(%ld,%ld) dpi=%u",
                           static_cast<unsigned long long>(display.id.value),
                           display.deviceName.c_str(),
                           display.stableKey.empty() ? L"-" :
                                                       display.stableKey.c_str(),
                           display.monitorRect.left,
                           display.monitorRect.top,
                           display.monitorRect.right,
                           display.monitorRect.bottom,
                           display.dpi);
            }
        }
    }

    if (!transactionSucceeded)
    {
        return rollback();
    }

    // Shell geometry can advance independently while overlays are being
    // created or moved. Re-observe its complete current batch immediately
    // before the irreversible removal phase.
    VerifiedObstacleCapture finalVerifiedObstacles = CaptureVerifiedObstacles(
        g_displayRegistry.records(),
        oldRecords,
        g_verifiedTaskbarRects,
        g_verifiedPrimaryTaskbarRects,
        initial ? L"initial_pre_commit" : L"refresh_pre_commit");
    if (!finalVerifiedObstacles.succeeded)
    {
        LogVerifiedObstacleFailure(
            initial ? L"initial_pre_commit" : L"refresh_pre_commit",
            finalVerifiedObstacles,
            g_displayRegistry.records().size(),
            L"commit_taskbar_pending");
    }
    verifiedObstacles = std::move(finalVerifiedObstacles);

    // Only remove old overlays after every desired overlay was created or
    // moved and its exact physical rectangle was verified.
    for (auto it = g_overlays.begin(); it != g_overlays.end();)
    {
        if (recordFor(g_displayRegistry.records(), (*it)->displayId))
        {
            ++it;
            continue;
        }
        (*it)->renderer.DiscardAllResources();
        const auto stats = (*it)->renderer.GetStats();
        const HWND removedWindow = (*it)->window;
        if (removedWindow && IsWindow(removedWindow) &&
            !DestroyWindow(removedWindow))
        {
            LogMessage(L"ERROR: overlay destroy failed display=%llu error=%lu",
                       static_cast<unsigned long long>((*it)->displayId.value),
                       GetLastError());
            ++it;
            transactionSucceeded = false;
            break;
        }
        RetireRendererStats(stats);
        it = g_overlays.erase(it);
    }

    if (initial || !diff.empty())
        LogMessage(L"display_topology displays=%zu overlays=%zu added=%zu updated=%zu removed=%zu",
                   g_displayRegistry.records().size(),
                   g_overlays.size(),
                   diff.added.size(), diff.updated.size(), diff.removed.size());
    if (!transactionSucceeded || !OverlayTopologyIsExact())
    {
        LogMessage(L"ERROR: display topology commit is partial; terminating");
        return false;
    }
    const bool topologyChanged = initial || !hadLastKnownGood || !diff.empty();
    g_lastTaskbarSceneUpdate = g_taskbarSceneReadiness.topologyCommitted(
        topologyChanged,
        verifiedObstacles.currentTaskbarsVerified,
        verifiedObstacles.succeeded,
        verifiedObstacles.taskbarRects.size(),
        verifiedObstacles.fingerprint);
    g_taskbarCarrierLogContext = TaskbarCarrierContextFrom(verifiedObstacles);

    // System carriers come only from this current-topology taskbar batch.
    // Ordinary windows are published by WindowSceneProvider in a separate
    // atomic capture, so neither subsystem can resurrect the other's LKG.
    g_systemSceneObstacles =
        std::move(verifiedObstacles.systemObstacles);
    if (g_lastTaskbarSceneUpdate.useCurrentCapture)
    {
        g_verifiedTaskbarRects = std::move(verifiedObstacles.taskbarRects);
        g_verifiedPrimaryTaskbarRects =
            std::move(verifiedObstacles.primaryTaskbarRects);
    }
    else
    {
        g_verifiedTaskbarRects.clear();
        g_verifiedPrimaryTaskbarRects.clear();
    }
    g_verifiedTaskbarObservedCount = g_taskbarSceneReadiness.observed();
    g_lastTaskbarSceneCaptureAtMs = GetTickCount64();
    g_taskbarEventRefreshGate.clear();
    static_cast<void>(RefreshWindowSceneForTopology(
        GetTickCount64(), initial ? L"initial_topology" : L"display_topology"));
    g_displayRefreshRetryPending = false;
    return true;
}

BOOL InitInstance(HINSTANCE hInstance, int nCmdShow)
{
    UNREFERENCED_PARAMETER(nCmdShow);
    hInst = hInstance;

    HWND hWnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                szWindowClass,
                                szTitle,
                                WS_POPUP,
                                0,
                                0,
                                0,
                                0,
                                nullptr,
                                nullptr,
                                hInstance,
                                nullptr);

    if (!hWnd)
        return FALSE;

    g_controllerWindow = hWnd;
    g_windowSceneProvider =
        std::make_unique<yuki::windows::WindowSceneProvider>();
    g_windowSceneHookActive = g_windowSceneProvider->startEventMonitoring(
        &WakeWindowSceneController, hWnd);
    if (g_windowSceneHookActive)
        ++g_windowSceneHookStartCount;
    LogMessage(L"window_scene_hook status=%ls starts=%llu",
               g_windowSceneHookActive ? L"active" : L"periodic_fallback",
               static_cast<unsigned long long>(g_windowSceneHookStartCount));
    const ULONGLONG initialRefreshStartedAt = GetTickCount64();
    const ULONGLONG initialRefreshDeadline =
        initialRefreshStartedAt +
        yuki::windows::DisplayRefreshRetry::kDeadlineMs;
    UINT initialRetryDelay =
        yuki::windows::DisplayRefreshRetry::kInitialDelayMs;
    bool initialRefreshSucceeded = false;
    for (std::uint32_t attempt = 1;
         attempt <= yuki::windows::DisplayRefreshRetry::kMaximumAttempts;
         ++attempt)
    {
        if (GetTickCount64() >= initialRefreshDeadline)
            break;
        g_displayRegistry = yuki::windows::DisplayRegistry{};
        g_systemSceneObstacles.clear();
        ResetWindowSceneSnapshotToFailure();
        g_verifiedTaskbarRects.clear();
        g_verifiedPrimaryTaskbarRects.clear();
        g_verifiedTaskbarObservedCount = 0;
        g_taskbarSceneReadiness = {};
        g_lastTaskbarSceneUpdate = {};
        g_taskbarCarrierLogContext = {};
        if (RefreshDisplayOverlays(true))
        {
            if (GetTickCount64() <= initialRefreshDeadline)
            {
                initialRefreshSucceeded = true;
                break;
            }

            LogMessage(L"WARNING: initial display topology completed after "
                       L"deadline attempt=%u elapsed_ms=%llu action=reject",
                       attempt,
                       static_cast<unsigned long long>(
                           GetTickCount64() - initialRefreshStartedAt));
            DestroyAllOverlays();
            g_displayRegistry = yuki::windows::DisplayRegistry{};
            g_systemSceneObstacles.clear();
            ResetWindowSceneSnapshotToFailure();
            g_verifiedTaskbarRects.clear();
            g_verifiedPrimaryTaskbarRects.clear();
            g_verifiedTaskbarObservedCount = 0;
            g_taskbarSceneReadiness = {};
            g_lastTaskbarSceneUpdate = {};
            g_taskbarCarrierLogContext = {};
            break;
        }

        if (!g_overlays.empty() || !g_displayRegistry.records().empty())
        {
            LogMessage(L"ERROR: initial display retry did not restore an "
                       L"empty transaction attempt=%u overlays=%zu displays=%zu",
                       attempt,
                       g_overlays.size(),
                       g_displayRegistry.records().size());
            break;
        }

        const ULONGLONG now = GetTickCount64();
        if (attempt >= yuki::windows::DisplayRefreshRetry::kMaximumAttempts ||
            now >= initialRefreshDeadline)
        {
            break;
        }
        const ULONGLONG remaining = initialRefreshDeadline - now;
        const UINT delay = static_cast<UINT>(
            std::min<ULONGLONG>(initialRetryDelay, remaining));
        if (delay == 0)
            break;
        LogMessage(L"initial_display_retry attempt=%u delay_ms=%u "
                   L"remaining_ms=%llu scene_epoch_valid=0",
                   attempt,
                   delay,
                   static_cast<unsigned long long>(remaining));
        Sleep(delay);
        initialRetryDelay = std::min(
            initialRetryDelay * 2,
            yuki::windows::DisplayRefreshRetry::kMaximumDelayMs);
    }

    if (!initialRefreshSucceeded)
    {
        [[maybe_unused]] const std::uint64_t terminalSequence =
            LogTopologyRefreshOutcome(L"terminal", false, true);
        DestroyWindow(hWnd);
        SetLastError(ERROR_TIMEOUT);
        return FALSE;
    }

    // --- 露露叶新增：创建托盘图标与系统状态通知 ---
    InitNotifyIcon(hWnd);
    if (!g_appOptions.IsM1Soak())
    {
        g_wtsSessionRegistered =
            (WTSRegisterSessionNotification(hWnd, NOTIFY_FOR_THIS_SESSION) !=
             FALSE);
        g_displayPowerNotify = RegisterPowerSettingNotification(
            hWnd, &GUID_CONSOLE_DISPLAY_STATE, DEVICE_NOTIFY_WINDOW_HANDLE);
    }

    return TRUE;
}

LRESULT CALLBACK WndProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    static ULONGLONG lastCursorErrorLog = 0;
    static ULONGLONG lastRenderErrorLog = 0;
    static unsigned  consecutiveRenderFailures = 0;

    if (g_taskbarCreatedMessage != 0 && message == g_taskbarCreatedMessage)
    {
        InitNotifyIcon(hWnd);
        return 0;
    }
    if (message == WM_OPEN_SETTINGS_REMOTE)
    {
        SendMessageW(hWnd, WM_COMMAND, IDM_TRAY_SETTING, 0);
        return 0;
    }

    switch (message)
    {
    case WM_DISPLAYCHANGE:
        QueueDisplayRefresh(
            hWnd,
            yuki::windows::DisplayRefreshReason::displayChange,
            L"WM_DISPLAYCHANGE");
        break;

    case WM_SETTINGCHANGE:
        if (IsDisplayRelatedSettingChange(wParam) ||
            IsDisplaySettingSection(lParam))
        {
            QueueDisplayRefresh(hWnd,
                                yuki::windows::DisplayRefreshReason::settingChange,
                                L"WM_SETTINGCHANGE");
        }
        break;

    case WM_WTSSESSION_CHANGE:
        if (wParam == WTS_SESSION_LOCK)
        {
            g_sessionLocked = true;
        }
        else if (wParam == WTS_SESSION_UNLOCK)
        {
            g_sessionLocked = false;
            ResetFrameClock();
        }
        break;

    case WM_POWERBROADCAST:
        if (wParam == PBT_POWERSETTINGCHANGE && lParam != 0)
        {
            const auto *pbs =
                reinterpret_cast<const POWERBROADCAST_SETTING *>(lParam);
            if (IsEqualGUID(pbs->PowerSetting, GUID_CONSOLE_DISPLAY_STATE) &&
                pbs->DataLength >= sizeof(DWORD))
            {
                const DWORD dispState =
                    *reinterpret_cast<const DWORD *>(pbs->Data);
                const bool wasOff   = g_displayPoweredOff;
                g_displayPoweredOff = (dispState == 0U);
                if (wasOff && !g_displayPoweredOff)
                    ResetFrameClock();
            }
        }
        else if (wParam == PBT_APMRESUMEAUTOMATIC ||
                 wParam == PBT_APMRESUMESUSPEND)
        {
            g_displayPoweredOff = false;
            ResetFrameClock();
        }
        break;

    case WM_WINDOW_SCENE_DIRTY:
    {
        const std::uint64_t now = GetTickCount64();
        g_taskbarEventRefreshGate.request(now);
        ScheduleWindowSceneRefresh(hWnd, now);
        break;
    }

    case WM_REFRESH_DISPLAYS: {
        const ULONGLONG attemptStartedAt = GetTickCount64();
        const yuki::windows::DisplayRefreshAction attemptAction =
            g_displayRefreshRetry.beginAttempt(attemptStartedAt);
        if (attemptAction == yuki::windows::DisplayRefreshAction::none)
            break;
        if (attemptAction ==
            yuki::windows::DisplayRefreshAction::terminalExit)
        {
            FailDisplayRefresh(hWnd, L"before_attempt");
            break;
        }
        LogMessage(L"display_refresh_attempt attempt=%u elapsed_ms=%llu "
                   L"reasons=0x%08X overlays=%zu displays=%zu",
                   g_displayRefreshRetry.attempts(),
                   static_cast<unsigned long long>(
                       attemptStartedAt - g_displayRefreshRetry.startedAt()),
                   static_cast<unsigned int>(g_displayRefreshRetry.reasons()),
                   g_overlays.size(),
                   g_displayRegistry.records().size());
        if (!RefreshDisplayOverlays(false))
        {
            if (g_displayRefreshRetry.unrecoverableFailure() ==
                yuki::windows::DisplayRefreshAction::terminalExit)
                FailDisplayRefresh(hWnd, L"unrecoverable_refresh");
        }
        else if (g_displayRefreshRetryPending)
        {
            ArmDisplayRefreshRetry(hWnd);
        }
        else
        {
            const UINT attempts = g_displayRefreshRetry.attempts();
            const ULONGLONG sequenceStartedAt =
                g_displayRefreshRetry.startedAt();
            const auto reasons = g_displayRefreshRetry.reasons();
            KillTimer(hWnd, IDT_TIMER_DISPLAY_RETRY);
            ReconcileCurrentDesktop();

            // Take one completion timestamp after all native/scene commit work.
            // Both the old sequence deadline and any promoted follow-up are
            // decided against this same instant, so crossing a deadline cannot
            // produce two different success-path decisions.
            const ULONGLONG commitCompletedAt = GetTickCount64();
            const ULONGLONG elapsed =
                commitCompletedAt >= sequenceStartedAt
                    ? commitCompletedAt - sequenceStartedAt
                    : 0;
            const bool currentSequenceExpired =
                g_displayRefreshRetry.deadlineExpired(commitCompletedAt);
            const yuki::windows::DisplayRefreshAction successAction =
                g_displayRefreshRetry.succeeded(commitCompletedAt);
            const yuki::windows::DisplayRefreshCompletionRoute completionRoute =
                yuki::windows::RouteDisplayRefreshCompletion(successAction);

            if (currentSequenceExpired)
            {
                if (completionRoute != yuki::windows::
                                           DisplayRefreshCompletionRoute::
                                               failTerminal)
                {
                    LogMessage(
                        L"ERROR: display refresh completion contract violated "
                        L"stage=commit_deadline action=%u",
                        static_cast<unsigned int>(successAction));
                }
                g_displayRefreshRetryPending = true;
                g_sceneTracker.reset();
                g_trackedScene.pointer = {};
                g_sceneEpochVerified = false;
                FailDisplayRefreshAt(
                    hWnd, L"commit_deadline", commitCompletedAt);
                break;
            }

            const bool followUpQueued =
                completionRoute == yuki::windows::
                                       DisplayRefreshCompletionRoute::
                                           postFollowUp;
            const bool completionFailed =
                completionRoute == yuki::windows::
                                       DisplayRefreshCompletionRoute::
                                           failTerminal ||
                completionRoute == yuki::windows::
                                       DisplayRefreshCompletionRoute::
                                           failContract;
            g_displayRefreshRetryPending =
                followUpQueued || completionFailed;
            if (g_displayRefreshRetryPending)
            {
                g_sceneTracker.reset();
                g_trackedScene.pointer = {};
                g_sceneEpochVerified = false;
            }

            if (completionRoute == yuki::windows::
                                       DisplayRefreshCompletionRoute::
                                           failContract)
            {
                LogMessage(
                    L"ERROR: display refresh completion contract violated "
                    L"stage=success_action action=%u",
                    static_cast<unsigned int>(successAction));
                FailDisplayRefreshAt(
                    hWnd, L"success_action_contract", commitCompletedAt);
                break;
            }

            const std::uint64_t committedSequence =
                LogTopologyRefreshOutcomeAt(
                    L"committed", g_displayRefreshRetryPending, false, elapsed);
            g_lastCommittedTopologySequence = committedSequence;
            LogTaskbarCarrierState(
                committedSequence,
                TaskbarSceneStateName(g_taskbarSceneReadiness.state()),
                L"topology_commit",
                g_taskbarCarrierLogContext);
            const bool topologyChanged =
                g_lastDisplayRefreshDiff.added != 0 ||
                g_lastDisplayRefreshDiff.updated != 0 ||
                g_lastDisplayRefreshDiff.removed != 0;
            // A driver may deliver a duplicate notification after the real
            // topology transaction committed but before its first rendered
            // frame. A no-op refresh must not overwrite that pending proof.
            if (!completionFailed &&
                (topologyChanged || !g_pendingTopologySettled.active))
            {
                g_pendingTopologySettled = {
                    true,
                    false,
                    committedSequence,
                    commitCompletedAt,
                    g_taskbarSceneReadiness.state(),
                    g_verifiedTaskbarObservedCount};
            }
            LogMessage(L"display_refresh_committed attempts=%u elapsed_ms=%llu "
                       L"reasons=0x%08X overlays=%zu displays=%zu action=%u",
                       attempts,
                       static_cast<unsigned long long>(elapsed),
                       static_cast<unsigned int>(reasons),
                       g_overlays.size(),
                       g_displayRegistry.records().size(),
                       static_cast<unsigned int>(successAction));

            switch (completionRoute)
            {
            case yuki::windows::DisplayRefreshCompletionRoute::complete:
                g_displayRefreshRetryPending = false;
                break;
            case yuki::windows::DisplayRefreshCompletionRoute::postFollowUp: {
                // A real display event arrived after this transaction had
                // taken its native snapshot. The promoted sequence gets fresh
                // attempts/backoff, while its wall-clock deadline remains
                // anchored to the earliest event arrival. Re-enter the normal
                // message path once so it performs a complete enumeration.
                const ULONGLONG followUpRemaining =
                    commitCompletedAt < g_displayRefreshRetry.deadlineAt()
                        ? g_displayRefreshRetry.deadlineAt() -
                              commitCompletedAt
                        : 0;
                LogMessage(
                    L"display_refresh_followup action=queue reasons=0x%08X "
                    L"attempts=%u started_at_ms=%llu deadline_at_ms=%llu "
                    L"remaining_ms=%llu",
                    static_cast<unsigned int>(
                        g_displayRefreshRetry.reasons()),
                    g_displayRefreshRetry.attempts(),
                    static_cast<unsigned long long>(
                        g_displayRefreshRetry.startedAt()),
                    static_cast<unsigned long long>(
                        g_displayRefreshRetry.deadlineAt()),
                    static_cast<unsigned long long>(
                        followUpRemaining));
                if (!PostMessageW(hWnd, WM_REFRESH_DISPLAYS, 0, 0))
                {
                    FailDisplayRefreshAt(
                        hWnd, L"followup_post_message", commitCompletedAt);
                    break;
                }
                break;
            }
            case yuki::windows::DisplayRefreshCompletionRoute::failTerminal:
                // A committed topology cannot extend a later event's wall
                // clock. If that follow-up has already expired, do not post;
                // terminate with the promoted reason/timing state intact.
                FailDisplayRefreshAt(
                    hWnd, L"followup_deadline", commitCompletedAt);
                break;
            case yuki::windows::DisplayRefreshCompletionRoute::failContract:
                // Handled before publishing the committed evidence above.
                break;
            }
        }
        break;
    }

    case WM_CREATE:
        if (!g_appOptions.useDreamyMode() &&
            !SetTimer(hWnd, IDT_TIMER_SNOW, 33, nullptr))
        {
            LogMessage(L"ERROR: SetTimer failed error=%lu", GetLastError());
            return -1;
        }
        break;

    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE)
            DestroyWindow(hWnd);
        break;

        // --- 露露叶新增：心脏跳动逻辑 ---
    case WM_TIMER:
        if (wParam == IDT_TIMER_DISPLAY_RETRY)
        {
            const yuki::windows::DisplayRefreshAction action =
                g_displayRefreshRetry.timerFired(GetTickCount64());
            if (action == yuki::windows::DisplayRefreshAction::none)
                break;
            KillTimer(hWnd, IDT_TIMER_DISPLAY_RETRY);
            if (action == yuki::windows::DisplayRefreshAction::terminalExit)
            {
                FailDisplayRefresh(hWnd, L"timer_deadline");
                break;
            }
            if (!PostMessageW(hWnd, WM_REFRESH_DISPLAYS, 0, 0))
            {
                FailDisplayRefresh(hWnd, L"retry_post_message");
                break;
            }
            break;
        }
        if (wParam == IDT_TIMER_WINDOW_SCENE)
        {
            KillTimer(hWnd, IDT_TIMER_WINDOW_SCENE);
            ScheduleWindowSceneRefresh(hWnd, GetTickCount64());
            break;
        }
        if (wParam == IDT_TIMER_SNOW)
        {
            if (g_appOptions.quitAfterSeconds != 0 &&
                GetTickCount64() - g_runStartMs >=
                    static_cast<ULONGLONG>(g_appOptions.quitAfterSeconds) *
                        1000ULL)
            {
                DestroyWindow(hWnd);
                break;
            }
            if (g_appOptions.useDreamyMode() &&
                (g_appSettings.paused || g_sessionLocked || g_displayPoweredOff))
            {
                ResetFrameClock();
                RecordFrame(hWnd, 0.0, GetTickCount64());
                break;
            }
            LARGE_INTEGER workStart = {};
            QueryPerformanceCounter(&workStart);
            const SteadyClock::time_point frameTime = SteadyClock::now();

            const ULONGLONG tick = GetTickCount64();
            bool displayRefreshInFlight =
                g_displayRefreshRetryPending || g_displayRefreshRetry.active();
            if (!displayRefreshInFlight && g_windowSceneProvider &&
                g_windowSceneProvider->millisecondsUntilScheduledRefresh(
                    tick) == 0)
            {
                static_cast<void>(RefreshWindowSceneIfDue(
                    tick, L"periodic_or_event"));
            }
            if (!displayRefreshInFlight &&
                g_taskbarEventRefreshGate.takeIfDue(tick))
            {
                static_cast<void>(RefreshTaskbarSceneForCurrentTopology(tick));
            }
            if (!displayRefreshInFlight &&
                g_taskbarEventRefreshGate.shouldRunPeriodic(
                    tick, g_lastTaskbarSceneCaptureAtMs))
            {
                static_cast<void>(RefreshTaskbarSceneForCurrentTopology(tick));
            }
            if (g_appOptions.useDreamyMode() && !displayRefreshInFlight &&
                yuki::windows::ShouldIdleMainLoopCadence(
                    g_windowSceneSnapshot, MakeRuntimeSuspendInputs()))
            {
                ResetFrameClock();
                RecordFrame(hWnd, 0.0, tick);
                break;
            }

            const ULONGLONG elapsedMs = tick - g_runStartMs;
            const ULONGLONG soakDeadlineMs =
                static_cast<ULONGLONG>(g_appOptions.soakSeconds) * 1000ULL;
            if (g_appOptions.IsM1Soak() && elapsedMs >= g_nextCycleMs)
            {
                constexpr int cycleCounts[] = {0, 1000, 5000};
                const int requestedCount =
                    cycleCounts[g_cycleIndex % ARRAYSIZE(cycleCounts)];
                g_snowCount = requestedCount;
                ApplySnowConfig();
                const yuki::SimulationStats cycleStats = g_simulation.stats();
                const bool cycleValid =
                    cycleStats.particleCount ==
                        static_cast<std::size_t>(requestedCount) &&
                    cycleStats.invalidParticleCount == 0;
                LogMessage(L"m1_cycle requested=%d actual=%zu invalid=%zu status=%ls",
                           requestedCount,
                           cycleStats.particleCount,
                           cycleStats.invalidParticleCount,
                           cycleValid ? L"PASS" : L"FAIL");
                if (!cycleValid)
                    g_failureSeen = true;
                g_expectedSoakParticleCount = requestedCount;
                ++g_cycleIndex;
                g_nextCycleMs += 10000;
            }

            if (g_appOptions.IsM1Soak() && elapsedMs >= g_nextResetMs &&
                elapsedMs < soakDeadlineMs)
            {
                DiscardDeviceResources();
                g_resourceResetPending = true;
                ++g_forcedResourceResetCount;
                LogMessage(L"m1_forced_device_resource_reset elapsed_ms=%llu",
                           static_cast<unsigned long long>(elapsedMs));
                g_nextResetMs += 60000;
            }

            POINT mousePosition = {};
            const bool pointerSampleValid =
                !displayRefreshInFlight &&
                GetCursorPos(&mousePosition) != FALSE;
            const DWORD pointerSampleError =
                pointerSampleValid ? ERROR_SUCCESS : GetLastError();
            if (!pointerSampleValid && !displayRefreshInFlight)
            {
                if (tick - lastCursorErrorLog >= 5000)
                {
                    LogMessage(L"WARNING: GetCursorPos failed error=%lu",
                               pointerSampleError);
                    lastCursorErrorLog = tick;
                }
            }

            const SteadyClock::time_point pointerSampleTime =
                SteadyClock::now();
            const std::int64_t timestampNanoseconds =
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    pointerSampleTime.time_since_epoch())
                    .count();
            const yuki::DesktopSnapshot snapshot =
                g_sceneAdapter.BuildSnapshot(g_displayRegistry,
                                             g_windowSceneSnapshot,
                                             g_systemSceneObstacles,
                                             mousePosition,
                                             pointerSampleValid,
                                             timestampNanoseconds);
            g_trackedScene = g_sceneTracker.reconcile(snapshot);
            const bool pointerEnabled =
                g_appOptions.useDreamyMode()
                    ? g_appSettings.snow.pointerInteractionEnabled
                    : (g_snowConfig.pointerInteractionEnabled &&
                       g_snowConfig.flakeCount != 0);
            if (!pointerEnabled)
            {
                g_sceneTracker.consumePointerMovement();
                g_trackedScene.pointer.moving = false;
                g_trackedScene.pointer.velocityPerSecond = {};
            }

            std::chrono::nanoseconds frameElapsed = {};
            if (g_hasPreviousFrameTime)
            {
                frameElapsed =
                    std::chrono::duration_cast<std::chrono::nanoseconds>(
                        frameTime - g_previousFrameTime);
            }
            g_previousFrameTime = frameTime;
            g_hasPreviousFrameTime = true;

            const yuki::FixedStepPlan fixedStepPlan =
                g_fixedStepScheduler.consume(frameElapsed);
            if (g_appOptions.useDreamyMode())
            {
                const bool suspendSim =
                    yuki::windows::ShouldSuspendSnowSimulation(
                        g_windowSceneSnapshot, MakeRuntimeSuspendInputs());
                if (suspendSim)
                {
                    ResetFrameClock();
                }
                else if (!displayRefreshInFlight)
                {
                    for (std::uint32_t step = 0; step < fixedStepPlan.steps;
                         ++step)
                    {
                        g_dreamyEngine.step(g_trackedScene);
                    }
                }
            }
            else
            {
                for (std::uint32_t step = 0; step < fixedStepPlan.steps; ++step)
                    g_simulation.step(g_trackedScene);
            }
            if (fixedStepPlan.steps > 0)
                g_sceneTracker.consumePointerMovement();

            const HRESULT renderResult = RenderOverlays();
            LogTopologySettledIfReady(renderResult);
            if (FAILED(renderResult))
            {
                ++consecutiveRenderFailures;
                if (consecutiveRenderFailures == 1 ||
                    tick - lastRenderErrorLog >= 5000)
                {
                    LogMessage(L"WARNING: render failed hr=0x%08X consecutive=%u",
                               static_cast<unsigned int>(renderResult),
                               consecutiveRenderFailures);
                    lastRenderErrorLog = tick;
                }
                if (consecutiveRenderFailures >= 30)
                {
                    LogMessage(L"ERROR: render did not recover within 30 frames");
                    g_failureSeen = true;
                }
            }
            else
            {
                consecutiveRenderFailures = 0;
                if (g_resourceResetPending)
                {
                    const yuki::windows::D2DParticleRendererStats
                        recoveryStats = AggregateRendererStats();
                    if (AllOverlayResourcesActive())
                    {
                        g_resourceResetPending = false;
                        LogMessage(
                            L"m1_device_resource_recovered elapsed_ms=%llu "
                            L"target_create=%llu bitmap_create=%llu",
                            static_cast<unsigned long long>(elapsedMs),
                            static_cast<unsigned long long>(
                                recoveryStats.renderTargetCreateCount),
                            static_cast<unsigned long long>(
                                recoveryStats.bitmapCreateCount));
                    }
                }

                if (g_appOptions.IsM1Soak() &&
                    !g_systemResourceBaselineAttempted && elapsedMs >= 20000 &&
                    AllOverlayResourcesActive())
                {
                    g_systemResourceBaselineAttempted = true;
                    g_initialGdiObjects =
                        GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
                    g_initialUserObjects =
                        GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
                    g_systemResourceBaselineCaptured =
                        g_initialGdiObjects != 0 &&
                        g_initialUserObjects != 0 &&
                        GetProcessHandleCount(GetCurrentProcess(),
                                              &g_initialProcessHandles) != FALSE;
                    LogMessage(L"m1_system_resource_baseline captured=%u "
                               L"gdi=%lu user=%lu handles=%lu",
                               g_systemResourceBaselineCaptured ? 1u : 0u,
                               g_initialGdiObjects,
                               g_initialUserObjects,
                               g_initialProcessHandles);
                    if (!g_systemResourceBaselineCaptured)
                        g_failureSeen = true;
                }
            }

            LARGE_INTEGER workEnd = {};
            QueryPerformanceCounter(&workEnd);
            const double workMilliseconds =
                g_frameStatistics.frequency.QuadPart > 0
                    ? static_cast<double>(workEnd.QuadPart - workStart.QuadPart) *
                          1000.0 /
                          static_cast<double>(g_frameStatistics.frequency.QuadPart)
                    : 0.0;
            RecordFrame(hWnd, workMilliseconds, tick);

            if (!IsWindow(hWnd))
                break;

            if (g_appOptions.IsM1Soak() && elapsedMs >= soakDeadlineMs)
            {
                const yuki::SimulationStats finalCycleStats =
                    g_simulation.stats();
                const bool windowSceneCoherent =
                    WindowSceneSnapshotIsCoherent();
                const bool windowSceneOperational =
                    windowSceneCoherent && g_windowSceneProvider &&
                    g_windowSceneSnapshot.health !=
                        yuki::SnapshotHealth::failed &&
                    g_windowSceneHookActive &&
                    g_windowSceneProvider->eventMonitoringActive() &&
                    g_windowSceneHookStartCount == 1 &&
                    g_windowSceneHookStopCount == 0;
                const bool finalCountMatches =
                    finalCycleStats.particleCount ==
                    static_cast<std::size_t>(g_expectedSoakParticleCount);
                const bool finalRenderHealthy =
                    SUCCEEDED(renderResult) && consecutiveRenderFailures == 0 &&
                    AllOverlayResourcesActive() &&
                    !g_resourceResetPending &&
                    !g_displayRefreshRetryPending &&
                    !g_displayRefreshRetry.active() &&
                    g_sceneEpochVerified && windowSceneOperational;
                const std::size_t expectedCycles =
                    soakDeadlineMs >= 5000
                        ? static_cast<std::size_t>(
                              1 + (soakDeadlineMs - 5000) / 10000)
                        : 0;
                const std::size_t expectedResets =
                    soakDeadlineMs > 30000
                        ? static_cast<std::size_t>(
                              1 + (soakDeadlineMs - 1 - 30000) / 60000)
                        : 0;
                const std::uint64_t minimumFrames =
                    static_cast<std::uint64_t>(g_appOptions.soakSeconds) * 10;
                const bool coverageComplete =
                    g_cycleIndex >= expectedCycles &&
                    g_forcedResourceResetCount >= expectedResets &&
                    g_totalFrameCount >= minimumFrames &&
                     g_largestTickGapMs <= 2000;
                g_finalActiveGdiObjects =
                    GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
                g_finalActiveUserObjects =
                    GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
                g_systemResourceFinalCaptured =
                    g_finalActiveGdiObjects != 0 &&
                    g_finalActiveUserObjects != 0 &&
                    GetProcessHandleCount(GetCurrentProcess(),
                                          &g_finalActiveProcessHandles) != FALSE;
                g_systemResourcesStable =
                    g_systemResourceBaselineCaptured &&
                    g_systemResourceFinalCaptured &&
                    g_finalActiveGdiObjects <= g_initialGdiObjects + 5 &&
                    g_finalActiveUserObjects <= g_initialUserObjects + 5 &&
                    g_finalActiveProcessHandles <=
                        g_initialProcessHandles + 5;
                const bool taskbarCarrierStateCoherent =
                    TaskbarCarrierStateIsCoherent();
                if (finalCycleStats.invalidParticleCount != 0 ||
                    !finalCountMatches || !finalRenderHealthy ||
                    !coverageComplete || !g_systemResourcesStable ||
                    !taskbarCarrierStateCoherent || !windowSceneOperational)
                    g_failureSeen = true;
                g_soakCompleted = true;
                g_exitCode = g_failureSeen ? 2 : 0;
                LogMessage(L"m1_soak_complete elapsed_ms=%llu invalid=%zu "
                           L"expected=%d actual=%zu render_healthy=%u "
                           L"frames=%llu cycles=%zu/%zu resets=%zu/%zu "
                           L"max_gap_ms=%llu coverage=%u topology_retry_pending=%u "
                            L"topology_retry_active=%u "
                            L"system_stable=%u "
                            L"active_gdi=%lu/%lu active_user=%lu/%lu "
                            L"active_handles=%lu/%lu scene_epoch_valid=%u "
                             L"taskbar_observed=%zu mismatch=%llu "
                             L"taskbar_state=%ls taskbar_carriers=%zu stale=0 "
                             L"error_carrier=%u taskbar_coherent=%u "
                             L"window_scene_health=%ls window_scene_coherent=%u "
                             L"window_scene_captures=%llu "
                             L"window_scene_failures=%llu window_scene_wakes=%llu "
                             L"windows=%zu fragments=%zu spans=%zu "
                             L"identity_bindings=%zu queued_hints=%zu "
                             L"hook_starts=%llu hook_stops=%llu hook_active=%u "
                             L"status=%ls",
                           static_cast<unsigned long long>(elapsedMs),
                           finalCycleStats.invalidParticleCount,
                           g_expectedSoakParticleCount,
                           finalCycleStats.particleCount,
                           finalRenderHealthy ? 1u : 0u,
                           static_cast<unsigned long long>(g_totalFrameCount),
                           g_cycleIndex,
                           expectedCycles,
                           g_forcedResourceResetCount,
                           expectedResets,
                           static_cast<unsigned long long>(g_largestTickGapMs),
                           coverageComplete ? 1u : 0u,
                           g_displayRefreshRetryPending ? 1u : 0u,
                           g_displayRefreshRetry.active() ? 1u : 0u,
                           g_systemResourcesStable ? 1u : 0u,
                           g_initialGdiObjects,
                           g_finalActiveGdiObjects,
                           g_initialUserObjects,
                           g_finalActiveUserObjects,
                            g_initialProcessHandles,
                            g_finalActiveProcessHandles,
                            g_sceneEpochVerified ? 1u : 0u,
                             g_verifiedTaskbarObservedCount,
                             static_cast<unsigned long long>(
                                 g_taskbarGeometryMismatchCount),
                             TaskbarSceneStateName(
                                 g_taskbarSceneReadiness.state()),
                             g_taskbarCarrierLogContext.carrierCount,
                             g_taskbarCarrierLogContext.errorCarrier ? 1u : 0u,
                             taskbarCarrierStateCoherent ? 1u : 0u,
                             WindowSceneHealthName(
                                 g_windowSceneSnapshot.health),
                             windowSceneCoherent ? 1u : 0u,
                             static_cast<unsigned long long>(
                                 g_windowSceneCaptureCount),
                             static_cast<unsigned long long>(
                                 g_windowSceneFailureCount),
                             static_cast<unsigned long long>(
                                 g_windowSceneEventWakeCount.load(
                                     std::memory_order_relaxed)),
                             g_windowSceneWindowCount,
                             g_windowSceneFragmentCount,
                             g_windowSceneVisibleSpanCount,
                             g_windowSceneProvider
                                 ? g_windowSceneProvider->identityBindingCount()
                                 : 0U,
                             g_windowSceneProvider
                                 ? g_windowSceneProvider->queuedIdentityHintCount()
                                 : 0U,
                             static_cast<unsigned long long>(
                                 g_windowSceneHookStartCount),
                             static_cast<unsigned long long>(
                                 g_windowSceneHookStopCount),
                             g_windowSceneHookActive ? 1u : 0u,
                             g_failureSeen ? L"FAIL" : L"PASS");
                DestroyWindow(hWnd);
            }
        }
        break;

    case WM_TRAYICON:
        if (lParam == WM_LBUTTONDBLCLK)
        {
            SendMessageW(hWnd, WM_COMMAND, IDM_TRAY_PAUSE, 0);
            break;
        }
        if (lParam == WM_RBUTTONUP)
        {
            POINT pt = {};
            if (!GetCursorPos(&pt))
                LogMessage(L"WARNING: tray GetCursorPos failed error=%lu",
                           GetLastError());

            HMENU hMenu = CreatePopupMenu();
            const auto &s = g_appSettings.snow;
            const bool autoStartOn = yuki::windows::IsStartupShortcutEnabled();

            AppendMenuW(hMenu,
                        MF_STRING,
                        IDM_TRAY_PAUSE,
                        g_appSettings.paused ? L"▶ 继续飘雪" : L"⏸ 暂停飘雪");
            AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);

            AppendMenuW(hMenu,
                        MF_STRING |
                            (s.palette == yuki::DreamyPalette::twilightSnowscape
                                 ? MF_CHECKED
                                 : 0),
                        IDM_TRAY_PALETTE_TWILIGHT,
                        L"风格 · 暮色漫雪 (默认)");
            AppendMenuW(hMenu,
                        MF_STRING |
                            (s.palette == yuki::DreamyPalette::y2kDreamy
                                 ? MF_CHECKED
                                 : 0),
                        IDM_TRAY_PALETTE_Y2K,
                        L"风格 · 千禧粉紫");
            AppendMenuW(hMenu,
                        MF_STRING |
                            (s.palette == yuki::DreamyPalette::pureIce
                                 ? MF_CHECKED
                                 : 0),
                        IDM_TRAY_PALETTE_ICE,
                        L"风格 · 清透纯冰");
            AppendMenuW(hMenu,
                        MF_STRING |
                            (s.palette == yuki::DreamyPalette::warmGlow
                                 ? MF_CHECKED
                                 : 0),
                        IDM_TRAY_PALETTE_WARM,
                        L"风格 · 暖金街灯");
            AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);

            AppendMenuW(hMenu,
                        MF_STRING |
                            (s.pointerInteractionEnabled ? MF_CHECKED : 0),
                        IDM_TRAY_TOGGLE_MOUSE,
                        L"鼠标推雪 / 扫雪");
            AppendMenuW(hMenu,
                        MF_STRING | (s.accumulationEnabled ? MF_CHECKED : 0),
                        IDM_TRAY_TOGGLE_ACCUM,
                        L"雪丘堆积");
            AppendMenuW(hMenu,
                        MF_STRING | (s.bottomMeltEnabled ? MF_CHECKED : 0),
                        IDM_TRAY_TOGGLE_MELT,
                        L"底部积雪消融");
            AppendMenuW(hMenu,
                        MF_STRING |
                            (g_appSettings.pauseOnFullscreen ? MF_CHECKED : 0),
                        IDM_TRAY_TOGGLE_FSPAUSE,
                        L"多屏全屏避让");
            AppendMenuW(hMenu,
                        MF_STRING | (autoStartOn ? MF_CHECKED : 0),
                        IDM_TRAY_TOGGLE_AUTOSTART,
                        L"开机自动启动 (.lnk)");
            AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);

            AppendMenuW(hMenu, MF_STRING, IDM_TRAY_CLEAR_SNOW, L"清空当前积雪");
            AppendMenuW(hMenu,
                        MF_STRING,
                        IDM_TRAY_SETTING,
                        L"女仆酱的雪花控制台...");
            AppendMenuW(hMenu,
                        MF_STRING,
                        IDM_TRAY_CHECK_UPDATE,
                        g_updateCoordinator.isChecking()
                            ? L"正在检查更新..."
                            : L"检查更新 (Gitee / GitHub)...");
            AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(hMenu, MF_STRING, IDM_TRAY_EXIT, L"退出 (Exit)");

            SetForegroundWindow(hWnd);
            SetModalSnowTimer(g_trayMenuTimer, true);
            TrackPopupMenu(hMenu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hWnd, NULL);
            SetModalSnowTimer(g_trayMenuTimer, false);
            DestroyMenu(hMenu);
        }
        break;

    case WM_COMMAND: {
        const int wmId = LOWORD(wParam);
        const auto persistAndSyncDialog = [&]() {
            ApplySnowConfig();
            UpdateNotifyIconTip();
            g_savedSettingsBaseline = g_appSettings;
            (void)yuki::windows::SaveAppSettings(g_settingsPath, g_appSettings);
            g_themeConsole.SyncFromExternalState();
            if (g_hSettingsDlg && IsWindow(g_hSettingsDlg))
                SyncSettingsDialogControls(g_hSettingsDlg);
        };
        switch (wmId)
        {
        case IDM_TRAY_PAUSE:
            g_appSettings.paused = !g_appSettings.paused;
            ResetFrameClock();
            persistAndSyncDialog();
            break;
        case IDM_TRAY_PALETTE_TWILIGHT:
            g_appSettings.snow.palette = yuki::DreamyPalette::twilightSnowscape;
            persistAndSyncDialog();
            break;
        case IDM_TRAY_PALETTE_Y2K:
            g_appSettings.snow.palette = yuki::DreamyPalette::y2kDreamy;
            persistAndSyncDialog();
            break;
        case IDM_TRAY_PALETTE_ICE:
            g_appSettings.snow.palette = yuki::DreamyPalette::pureIce;
            persistAndSyncDialog();
            break;
        case IDM_TRAY_PALETTE_WARM:
            g_appSettings.snow.palette = yuki::DreamyPalette::warmGlow;
            persistAndSyncDialog();
            break;
        case IDM_TRAY_TOGGLE_ACCUM:
            g_appSettings.snow.accumulationEnabled =
                !g_appSettings.snow.accumulationEnabled;
            persistAndSyncDialog();
            break;
        case IDM_TRAY_TOGGLE_MELT:
            g_appSettings.snow.bottomMeltEnabled =
                !g_appSettings.snow.bottomMeltEnabled;
            persistAndSyncDialog();
            break;
        case IDM_TRAY_TOGGLE_MOUSE:
            g_appSettings.snow.pointerInteractionEnabled =
                !g_appSettings.snow.pointerInteractionEnabled;
            persistAndSyncDialog();
            break;
        case IDM_TRAY_TOGGLE_FSPAUSE:
            g_appSettings.pauseOnFullscreen = !g_appSettings.pauseOnFullscreen;
            persistAndSyncDialog();
            break;
        case IDM_TRAY_TOGGLE_AUTOSTART: {
            const bool cur = yuki::windows::IsStartupShortcutEnabled();
            (void)yuki::windows::SetStartupShortcutEnabled(!cur);
            g_themeConsole.SyncFromExternalState();
            break;
        }
        case IDM_TRAY_CLEAR_SNOW:
            g_dreamyEngine.clearAccumulatedSnow();
            break;
        case IDM_TRAY_CHECK_UPDATE:
            TriggerAsyncUpdateCheck(
                g_themeConsole.isOpen() && !IsIconic(g_themeConsole.hwnd()));
            break;
        case IDM_TRAY_EXIT:
            DestroyWindow(hWnd);
            break;
        case IDM_TRAY_SETTING: {
            if (!g_themeConsole.isOpen())
                g_savedSettingsBaseline = g_appSettings;

            yuki::windows::ThemeConsoleCallbacks callbacks{};
            callbacks.liveSettings         = &g_appSettings;
            callbacks.onLivePreviewChanged = []() {
                ResetFrameClock();
                ApplySnowConfig();
                UpdateNotifyIconTip();
            };
            callbacks.onCommitSave = [](bool autoStart) {
                ResetFrameClock();
                ApplySnowConfig();
                UpdateNotifyIconTip();
                g_savedSettingsBaseline = g_appSettings;
                (void)yuki::windows::SaveAppSettings(g_settingsPath,
                                                     g_appSettings);
                (void)yuki::windows::SetStartupShortcutEnabled(autoStart);
            };
            callbacks.onCancelRollback = []() {
                g_appSettings = g_savedSettingsBaseline;
                ResetFrameClock();
                ApplySnowConfig();
                UpdateNotifyIconTip();
            };
            callbacks.onClearSnow = []() {
                g_dreamyEngine.clearAccumulatedSnow();
            };
            callbacks.onModalDragState = [](bool active) {
                SetModalSnowTimer(g_dlgSizeMoveTimer, active);
            };
            callbacks.onRequestUpdateCheck = []() {
                TriggerAsyncUpdateCheck(true);
            };

            if (!g_themeConsole.OpenOrFocus(hInst, hWnd, callbacks))
            {
                LogMessage(
                    L"WARNING: ThemeConsoleWindow failed, falling back to dialog");
                if (!g_hSettingsDlg)
                {
                    g_hSettingsDlg = CreateDialog(
                        hInst, MAKEINTRESOURCE(IDD_SETTINGS), hWnd, Settings);
                    if (g_hSettingsDlg)
                        ShowWindow(g_hSettingsDlg, SW_SHOW);
                }
                else
                {
                    SetForegroundWindow(g_hSettingsDlg);
                }
            }
            break;
        }

        case IDM_ABOUT:
            SetModalSnowTimer(g_aboutModalTimer, true);
            DialogBox(hInst, MAKEINTRESOURCE(IDD_ABOUTBOX), hWnd, About);
            SetModalSnowTimer(g_aboutModalTimer, false);
            break;
        case IDM_EXIT:
            DestroyWindow(hWnd);
            break;
        default:
            return DefWindowProc(hWnd, message, wParam, lParam);
        }
    }
    break;

    case WM_APP_UPDATE_RESULT: {
        const yuki::windows::UpdateCheckResult res =
            g_updateCoordinator.ConsumeResult();
        const bool consoleVisible =
            g_themeConsole.isOpen() && !IsIconic(g_themeConsole.hwnd());
        const HWND modalParent = consoleVisible ? g_themeConsole.hwnd() : hWnd;

        if (res.status == yuki::windows::UpdateCheckStatus::updateAvailable)
        {
            const std::wstring bubbleMsg =
                L"发现新版本 " + res.latestTag + L" (" + res.sourceName + L")！";
            g_themeConsole.NotifyUpdateResult(
                true, res.latestTag, bubbleMsg.c_str());

            std::wstring prompt = L"发现 Yuki 新版本：" + res.latestTag +
                                  L"（来源：" + res.sourceName +
                                  L"，当前版本：v" +
                                  yuki::windows::kCurrentVersionWide + L"）\n";
            if (!res.releaseNotes.empty())
            {
                prompt += L"\n更新说明：\n" + res.releaseNotes + L"\n";
            }
            prompt += L"\n是否立即打开浏览器前往下载页面？";

            SetModalSnowTimer(g_updateModalTimer, true);
            const int choice = MessageBoxW(modalParent,
                                           prompt.c_str(),
                                           L"Yuki 检查更新",
                                           MB_YESNO | MB_ICONINFORMATION);
            SetModalSnowTimer(g_updateModalTimer, false);

            if (choice == IDYES && !res.downloadUrl.empty())
            {
                ShellExecuteW(nullptr,
                              L"open",
                              res.downloadUrl.c_str(),
                              nullptr,
                              nullptr,
                              SW_SHOWNORMAL);
            }
        }
        else if (res.status == yuki::windows::UpdateCheckStatus::upToDate)
        {
            g_themeConsole.NotifyUpdateResult(
                false, {}, L"当前 v2.2 已经是最新版本啦~");
            if (!res.fromConsoleUi || !consoleVisible)
            {
                const std::wstring msg =
                    std::wstring(L"当前 Yuki v") +
                    yuki::windows::kCurrentVersionWide + L" 已经是最新版本！";
                SetModalSnowTimer(g_updateModalTimer, true);
                MessageBoxW(modalParent,
                            msg.c_str(),
                            L"Yuki 检查更新",
                            MB_OK | MB_ICONINFORMATION);
                SetModalSnowTimer(g_updateModalTimer, false);
            }
        }
        else
        {
            g_themeConsole.NotifyUpdateResult(
                false, {}, L"连接 Gitee/GitHub 超时，稍后再试~");
            if (!res.fromConsoleUi || !consoleVisible)
            {
                SetModalSnowTimer(g_updateModalTimer, true);
                MessageBoxW(
                    modalParent,
                    L"暂时无法连接 Gitee 或 GitHub 更新源，请检查网络后稍后再试。",
                    L"Yuki 检查更新",
                    MB_OK | MB_ICONWARNING);
                SetModalSnowTimer(g_updateModalTimer, false);
            }
        }
        return 0;
    }

    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hWnd, &ps);
        EndPaint(hWnd, &ps);
    }
    break;

    case WM_DESTROY:
        CleanupWindowResources(hWnd);
        DestroyAllOverlays();
        PostQuitMessage(0);
        break;

    case WM_NCDESTROY:
        if (g_controllerWindow == hWnd)
            g_controllerWindow = nullptr;
        return DefWindowProcW(hWnd, message, wParam, lParam);

    default:
        return DefWindowProc(hWnd, message, wParam, lParam);
    }
    return 0;
}

INT_PTR CALLBACK About(HWND hDlg, UINT message, WPARAM wParam, LPARAM lParam)
{
    UNREFERENCED_PARAMETER(lParam);
    switch (message)
    {
    case WM_INITDIALOG:
        return (INT_PTR)TRUE;

    case WM_COMMAND:
        if (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL)
        {
            EndDialog(hDlg, LOWORD(wParam));
            return (INT_PTR)TRUE;
        }
        break;
    }
    return (INT_PTR)FALSE;
}

LRESULT CALLBACK OverlayWndProc(HWND hWnd,
                                UINT message,
                                WPARAM wParam,
                                LPARAM lParam)
{
    switch (message)
    {
    case WM_NCCREATE: {
        const auto *create = reinterpret_cast<const CREATESTRUCTW *>(lParam);
        auto *overlay = static_cast<OverlayWindow *>(create->lpCreateParams);
        SetWindowLongPtrW(hWnd,
                          GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(overlay));
        if (overlay)
            overlay->window = hWnd;
        ++g_overlayCreateCount;
        return TRUE;
    }
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_DPICHANGED:
        if (g_controllerWindow)
            QueueDisplayRefresh(g_controllerWindow,
                                yuki::windows::DisplayRefreshReason::dpiChange,
                                L"WM_DPICHANGED",
                                ClassifyOverlayDpiRefreshRequest(hWnd, wParam));
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint = {};
        BeginPaint(hWnd, &paint);
        EndPaint(hWnd, &paint);
        return 0;
    }
    case WM_NCDESTROY: {
        auto *overlay = reinterpret_cast<OverlayWindow *>(
            GetWindowLongPtrW(hWnd, GWLP_USERDATA));
        if (overlay)
        {
            overlay->window = nullptr;
            ++g_overlayDestroyCount;
        }
        SetWindowLongPtrW(hWnd, GWLP_USERDATA, 0);
        return DefWindowProcW(hWnd, message, wParam, lParam);
    }
    default:
        return DefWindowProcW(hWnd, message, wParam, lParam);
    }
}
