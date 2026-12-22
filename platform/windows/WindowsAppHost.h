#pragma once

#include "DesktopSceneProjector.h"
#include "DisplayRefreshRetry.h"
#include "DisplayRegistry.h"
#include "OverlayWindowHost.h"
#include "TaskbarSceneCollector.h"
#include "ThemeConsoleWindow.h"
#include "TrayAndPowerMonitor.h"
#include "WinHttpUpdater.h"
#include "WindowSceneProvider.h"
#include "WindowsLogger.h"
#include "WindowsStartup.h"
#include "yuki/runtime/AppRuntime.h"

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <tuple>

namespace yuki::windows
{

struct WindowsLaunchOptions
{
    bool          hasRandomSeed    = false;
    std::uint32_t randomSeed       = 0;
    bool          showDebugOverlay = false;
    bool          silentStart      = false;
    std::uint32_t quitAfterSeconds = 0;
};

class WindowsAppHost
{
  public:
    static constexpr wchar_t kControllerWindowClass[] = L"SnowWindowClass";
    static constexpr wchar_t kSingleInstanceMutexName[] =
        L"Local\\YukiDreamySnowSingleInstanceMutex";
    static constexpr UINT kOpenSettingsRemoteMsg = WM_USER + 2;

    WindowsAppHost() = default;
    ~WindowsAppHost() noexcept;

    WindowsAppHost(const WindowsAppHost &)            = delete;
    WindowsAppHost &operator=(const WindowsAppHost &) = delete;

    [[nodiscard]] int run(HINSTANCE                   hInstance,
                          const WindowsLaunchOptions &options);

  private:
    friend class WindowsConsoleShellAdapter;
    friend class WindowsDesktopSceneBackendAdapter;

    static constexpr UINT kTimerSnow         = 1004;
    static constexpr UINT kTimerDisplayRetry = 1005;
    static constexpr UINT kTimerWindowScene  = 1006;

    static constexpr UINT kMsgRefreshDisplays  = WM_APP + 42;
    static constexpr UINT kMsgWindowSceneDirty = WM_APP + 43;
    static constexpr UINT kMsgUpdateResult     = WM_APP + 44;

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

    struct PendingTopologySettled
    {
        bool              active          = false;
        bool              initial         = false;
        std::uint64_t     refreshSequence = 0;
        ULONGLONG         committedAtMs   = 0;
        TaskbarSceneState taskbarState    = TaskbarSceneState::pending;
        std::size_t       taskbarObserved = 0;
    };

    struct DisplayRefreshDiffCounts
    {
        std::size_t added   = 0;
        std::size_t updated = 0;
        std::size_t removed = 0;
    };

    static LRESULT CALLBACK StaticControllerWndProc(HWND   hWnd,
                                                    UINT   message,
                                                    WPARAM wParam,
                                                    LPARAM lParam);
    static void             WakeWindowSceneController(void *context) noexcept;

    bool registerWindowClasses(HINSTANCE hInstance);
    bool initControllerAndOverlays(HINSTANCE hInstance);
    void cleanupControllerResources() noexcept;
    BOOL runHighResolutionMessageLoop(MSG &message);

    LRESULT handleControllerMessage(HWND   hWnd,
                                    UINT   message,
                                    WPARAM wParam,
                                    LPARAM lParam);
    void    handleCommand(HWND hWnd, int commandId);
    void    handleSnowTimerTick(HWND hWnd);
    void    handleDisplayRefreshMessage(HWND hWnd);
    void    handleUpdateCheckResult(HWND hWnd);

    bool refreshDisplayOverlays(bool initial);
    void queueDisplayRefresh(
        DisplayRefreshReason        reason,
        const wchar_t              *source,
        DisplayRefreshRequestOrigin origin =
            DisplayRefreshRequestOrigin::observed);
    bool          armDisplayRefreshRetry();
    void          failDisplayRefresh(const wchar_t *stage);
    void          failDisplayRefreshAt(const wchar_t *stage,
                                       std::uint64_t  observedAtMs);
    std::uint64_t logTopologyRefreshOutcome(const wchar_t *status,
                                            bool           retryPending,
                                            bool           initial);
    std::uint64_t logTopologyRefreshOutcomeAt(const wchar_t *status,
                                              bool           retryPending,
                                              bool           initial,
                                              std::uint64_t  elapsedMs);
    void          logTopologySettledIfReady(HRESULT renderResult);

    void reconcileCurrentDesktop();
    void refreshDetectedWallpaperBackdrop(const wchar_t *reason);
    DesktopSnapshot buildDesktopSnapshot(std::int64_t timestampNanoseconds,
                                         bool suppressPointer);
    void recordFrame(double workMilliseconds, ULONGLONG tick);

    void resetWindowSceneSnapshotToFailure() noexcept;
    void publishWindowSceneCapture(const WindowSceneCapture &capture,
                                   const wchar_t            *source,
                                   std::uint64_t elapsedMilliseconds);
    bool captureAndPublishWindowScene(const WindowSceneRefreshRequest &request,
                                      std::uint64_t startedAtMilliseconds,
                                      const wchar_t *source);
    void updateWindowSceneTaskbarHealth() noexcept;
    [[nodiscard]] bool windowSceneSnapshotIsCoherent() const noexcept;
    bool               refreshWindowSceneForTopology(std::uint64_t  nowMs,
                                                     const wchar_t *source);
    bool               refreshWindowSceneIfDue(std::uint64_t  nowMs,
                                               const wchar_t *source);
    void               scheduleWindowSceneRefresh(std::uint64_t nowMs);
    void               stopWindowSceneProvider() noexcept;

    bool openOrFocusConsole();
    void persistCurrentSettings();
    void triggerAsyncUpdateCheck(bool fromConsoleUi);
    void setModalSnowTimer(bool &slot, bool active) noexcept;

    HINSTANCE             hInstance_           = nullptr;
    HWND                  controllerWindow_    = nullptr;
    HANDLE                singleInstanceMutex_ = nullptr;
    wchar_t               windowTitle_[100]    = L"Yuki";
    WindowsLaunchOptions  options_{};
    std::filesystem::path settingsPath_;

    WindowsLogger          logger_;
    yuki::AppRuntime       runtime_;
    DisplayRegistry        displayRegistry_;
    DisplayRefreshRetry    displayRefreshRetry_;
    DesktopSceneProjector  sceneProjector_;
    TaskbarSceneCollector  taskbarCollector_;
    OverlayWindowHost      overlayHost_;
    TrayAndPowerMonitor    trayAndPower_;
    ThemeConsoleWindow     themeConsole_;
    AsyncUpdateCoordinator updateCoordinator_;

    std::unique_ptr<WindowSceneProvider> windowSceneProvider_;
    yuki::WindowSceneSnapshot            windowSceneSnapshot_;
    using WindowSceneFingerprint =
        std::tuple<yuki::SnapshotHealth, std::size_t, std::size_t, std::size_t,
                   std::size_t, std::size_t, std::size_t, std::size_t>;
    std::optional<WindowSceneFingerprint> lastWindowSceneFingerprint_;
    std::uint64_t                        windowSceneCaptureCount_  = 0;
    std::uint64_t                        windowSceneFailureCount_  = 0;
    std::atomic<std::uint64_t>           windowSceneEventWakeCount_{0};
    bool                                 windowSceneHookActive_    = false;
    std::uint64_t                        windowSceneHookStartCount_ = 0;

    bool                     displayRefreshRetryPending_    = false;
    bool                     sceneEpochVerified_            = false;
    std::uint64_t            topologyRefreshLogSequence_    = 0;
    std::uint64_t            lastCommittedTopologySequence_ = 0;
    PendingTopologySettled   pendingTopologySettled_{};
    DisplayRefreshDiffCounts lastDisplayRefreshDiff_{};

    FrameStatistics frameStats_{};
    ULONGLONG       runStartMs_            = 0;
    ULONGLONG       lastCursorErrorLogMs_  = 0;
    ULONGLONG       lastRenderErrorLogMs_  = 0;
    unsigned        consecutiveRenderFails_ = 0;
    int             exitCode_              = 0;
    bool            failureSeen_           = false;

    unsigned modalSnowTimerRefs_ = 0;
    bool     dlgSizeMoveTimer_   = false;
    bool     trayMenuTimer_      = false;
    bool     updateModalTimer_   = false;
};

}  // namespace yuki::windows
