#include "WindowsAppHost.h"

#include "WallpaperBackdropDetector.h"
#include "WindowsPlatformContracts.h"

#include "resource.h"

#include <commctrl.h>
#include <shellapi.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cwchar>
#include <limits>
#include <random>

#pragma comment(lib, "comctl32.lib")

namespace yuki::windows
{
namespace
{
using SteadyClock = std::chrono::steady_clock;

[[nodiscard]] std::int64_t NowMonotonicNanoseconds() noexcept
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               SteadyClock::now().time_since_epoch())
        .count();
}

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

[[nodiscard]] bool IsWallpaperRelatedSettingChange(WPARAM action,
                                                   LPARAM section) noexcept
{
    if (action == SPI_SETDESKWALLPAPER)
        return true;
    if (section == 0)
        return false;
    const wchar_t *name = reinterpret_cast<const wchar_t *>(section);
    return _wcsicmp(name, L"Desktop") == 0 ||
           _wcsicmp(name, L"Control Panel\\Desktop") == 0 ||
           _wcsicmp(name, L"Control Panel\\Colors") == 0 ||
           _wcsicmp(name, L"ImmersiveColorSet") == 0;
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
}  // namespace

WindowsAppHost::~WindowsAppHost() noexcept
{
    if (singleInstanceMutex_ != nullptr)
    {
        CloseHandle(singleInstanceMutex_);
        singleInstanceMutex_ = nullptr;
    }
    logger_.shutdown();
}

int WindowsAppHost::run(HINSTANCE                   hInstance,
                        const WindowsLaunchOptions &options)
{
    hInstance_ = hInstance;
    options_   = options;
    logger_.initialize();

    singleInstanceMutex_ =
        CreateMutexW(nullptr, FALSE, kSingleInstanceMutexName);
    if (singleInstanceMutex_ != nullptr &&
        GetLastError() == ERROR_ALREADY_EXISTS)
    {
        if (!options_.silentStart)
        {
            if (const HWND existing =
                    FindWindowW(kControllerWindowClass, nullptr))
            {
                PostMessageW(existing, kOpenSettingsRemoteMsg, 0, 0);
            }
        }
        CloseHandle(singleInstanceMutex_);
        singleInstanceMutex_ = nullptr;
        logger_.shutdown();
        return 0;
    }

    settingsPath_ = DefaultSettingsFilePath();
    WindowsSystemServicesAdapter systemServices(trayAndPower_, settingsPath_);
    const yuki::AppSettings loadedSettings = systemServices.loadSettings();
    (void)systemServices.syncAutoStartIfPresent();

#ifdef _DEBUG
    constexpr const wchar_t *configuration = L"Debug";
#else
    constexpr const wchar_t *configuration = L"Release";
#endif
    logger_.write(
        L"session_start pid=%lu session=%llu configuration=%ls log=%ls",
        GetCurrentProcessId(),
        static_cast<unsigned long long>(logger_.sessionToken()),
        configuration,
        logger_.logPath().empty() ? L"debug-output-only"
                                  : logger_.logPath().c_str());

    INITCOMMONCONTROLSEX icex{};
    icex.dwSize = sizeof(INITCOMMONCONTROLSEX);
    icex.dwICC  = ICC_WIN95_CLASSES;
    if (!InitCommonControlsEx(&icex))
    {
        logger_.write(L"WARNING: InitCommonControlsEx failed error=%lu",
                      GetLastError());
    }

    if (LoadStringW(
            hInstance_, IDS_APP_TITLE, windowTitle_, ARRAYSIZE(windowTitle_)) ==
        0)
    {
        wcscpy_s(windowTitle_, L"Yuki");
    }

    overlayHost_.setDpiChangeCallback([this](HWND overlayHwnd, WPARAM dpiParam) {
        queueDisplayRefresh(DisplayRefreshReason::dpiChange,
                            L"WM_DPICHANGED",
                            overlayHost_.classifyDpiRefreshRequest(
                                overlayHwnd,
                                dpiParam,
                                displayRefreshRetry_.inFlight(),
                                displayRegistry_.records()));
    });

    if (!registerWindowClasses(hInstance_))
    {
        logger_.write(L"ERROR: RegisterClassExW failed error=%lu",
                      GetLastError());
        return 1;
    }

    runtime_.setLiveSettings(loadedSettings);
    runtime_.commitEditSession();

    if (!initControllerAndOverlays(hInstance_))
    {
        logger_.write(L"ERROR: window initialization failed error=%lu",
                      GetLastError());
        overlayHost_.destroyAll(logger_);
        return 1;
    }

    POINT      initialPointer      = {};
    const bool initialPointerValid = GetCursorPos(&initialPointer) != FALSE;
    const std::int64_t initialTimestampNs = NowMonotonicNanoseconds();
    const yuki::DesktopSnapshot initialSnapshot = sceneProjector_.BuildSnapshot(
        displayRegistry_,
        windowSceneSnapshot_,
        taskbarCollector_.systemObstacles(),
        initialPointer,
        initialPointerValid,
        initialTimestampNs);

    const std::uint32_t seed =
        options_.hasRandomSeed
            ? options_.randomSeed
            : static_cast<std::uint32_t>(std::random_device{}());
    runtime_.initialize(seed, loadedSettings, initialSnapshot);
    refreshDetectedWallpaperBackdrop(L"startup");
    sceneEpochVerified_ = true;

    const std::uint64_t initialCommittedSequence =
        logTopologyRefreshOutcome(L"committed", false, true);
    lastCommittedTopologySequence_ = initialCommittedSequence;
    taskbarCollector_.logCommittedCarrierState(
        initialCommittedSequence, logger_);
    pendingTopologySettled_ = {true,
                               true,
                               initialCommittedSequence,
                               GetTickCount64(),
                               taskbarCollector_.readinessState(),
                               taskbarCollector_.verifiedObservedCount()};
    logger_.write(L"engine_initialized seed=%u displays=%zu",
                  seed,
                  displayRegistry_.records().size());

    if (!QueryPerformanceFrequency(&frameStats_.frequency) ||
        frameStats_.frequency.QuadPart <= 0)
    {
        logger_.write(L"ERROR: QueryPerformanceFrequency failed error=%lu",
                      GetLastError());
        exitCode_ = 1;
        if (controllerWindow_)
            DestroyWindow(controllerWindow_);
    }
    runStartMs_ = GetTickCount64();

    MSG msg = {};
    if (!options_.silentStart && options_.quitAfterSeconds == 0 &&
        controllerWindow_ != nullptr)
    {
        PostMessageW(controllerWindow_, WM_COMMAND, IDM_TRAY_SETTING, 0);
    }
    const BOOL loopResult = runHighResolutionMessageLoop(msg);
    if (loopResult == -1)
    {
        const DWORD error = GetLastError();
        logger_.write(L"ERROR: message loop failed error=%lu", error);
        exitCode_ = 4;
        if (controllerWindow_ && IsWindow(controllerWindow_))
            DestroyWindow(controllerWindow_);
        else
            cleanupControllerResources();
    }

    overlayHost_.destroyAll(logger_);
    if (singleInstanceMutex_ != nullptr)
    {
        CloseHandle(singleInstanceMutex_);
        singleInstanceMutex_ = nullptr;
    }

    logger_.write(
        L"session_end pid=%lu session=%llu result=%d failure_seen=%u "
        L"overlay_create=%llu overlay_destroy=%llu",
        GetCurrentProcessId(),
        static_cast<unsigned long long>(logger_.sessionToken()),
        exitCode_,
        failureSeen_ ? 1u : 0u,
        static_cast<unsigned long long>(overlayHost_.createCount()),
        static_cast<unsigned long long>(overlayHost_.destroyCount()));
    logger_.shutdown();
    return exitCode_ != 0 ? exitCode_ : static_cast<int>(msg.wParam);
}

bool WindowsAppHost::registerWindowClasses(HINSTANCE hInstance)
{
    WNDCLASSEXW wcex{};
    wcex.cbSize        = sizeof(WNDCLASSEXW);
    wcex.style         = CS_HREDRAW | CS_VREDRAW;
    wcex.lpfnWndProc   = &WindowsAppHost::StaticControllerWndProc;
    wcex.hInstance     = hInstance;
    wcex.hIcon         = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_SNOW));
    wcex.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wcex.lpszClassName = kControllerWindowClass;
    wcex.hIconSm       = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_SMALL));

    if (!RegisterClassExW(&wcex) &&
        GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
    {
        return false;
    }
    return OverlayWindowHost::registerWindowClass(hInstance);
}

bool WindowsAppHost::initControllerAndOverlays(HINSTANCE hInstance)
{
    HWND hWnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                kControllerWindowClass,
                                windowTitle_,
                                WS_POPUP,
                                0,
                                0,
                                0,
                                0,
                                nullptr,
                                nullptr,
                                hInstance,
                                this);
    if (!hWnd)
        return false;

    controllerWindow_ = hWnd;
    WindowSceneProviderLimits sceneLimits;
    sceneLimits.eventCoalesceMilliseconds = 16;
    sceneLimits.periodicReconcileMilliseconds = 4000;
    windowSceneProvider_ = std::make_unique<WindowSceneProvider>(sceneLimits);
    windowSceneHookActive_ = windowSceneProvider_->startEventMonitoring(
        &WindowsAppHost::WakeWindowSceneController, this);
    if (windowSceneHookActive_)
        ++windowSceneHookStartCount_;
    logger_.write(
        L"window_scene_hook status=%ls starts=%llu",
        windowSceneHookActive_ ? L"active" : L"periodic_fallback",
        static_cast<unsigned long long>(windowSceneHookStartCount_));

    const ULONGLONG initialStartedAt = GetTickCount64();
    const ULONGLONG initialDeadline =
        initialStartedAt + DisplayRefreshRetry::kDeadlineMs;
    UINT initialRetryDelay       = DisplayRefreshRetry::kInitialDelayMs;
    bool initialRefreshSucceeded = false;

    for (std::uint32_t attempt = 1;
         attempt <= DisplayRefreshRetry::kMaximumAttempts;
         ++attempt)
    {
        if (GetTickCount64() >= initialDeadline)
            break;

        displayRegistry_ = DisplayRegistry{};
        taskbarCollector_.reset();
        resetWindowSceneSnapshotToFailure();

        if (WindowsDesktopSceneBackendAdapter(*this).refreshTopology(true))
        {
            if (GetTickCount64() <= initialDeadline)
            {
                initialRefreshSucceeded = true;
                break;
            }

            logger_.write(
                L"WARNING: initial display topology completed after deadline attempt=%u elapsed_ms=%llu action=reject",
                attempt,
                static_cast<unsigned long long>(GetTickCount64() -
                                                initialStartedAt));
            overlayHost_.destroyAll(logger_);
            displayRegistry_ = DisplayRegistry{};
            taskbarCollector_.reset();
            resetWindowSceneSnapshotToFailure();
            break;
        }

        if (overlayHost_.count() != 0 || !displayRegistry_.records().empty())
        {
            logger_.write(
                L"ERROR: initial display retry did not restore an empty transaction attempt=%u overlays=%zu displays=%zu",
                attempt,
                overlayHost_.count(),
                displayRegistry_.records().size());
            break;
        }

        const ULONGLONG now = GetTickCount64();
        if (attempt >= DisplayRefreshRetry::kMaximumAttempts ||
            now >= initialDeadline)
        {
            break;
        }
        const ULONGLONG remaining = initialDeadline - now;
        const UINT      delay =
            static_cast<UINT>(std::min<ULONGLONG>(initialRetryDelay, remaining));
        if (delay == 0)
            break;
        logger_.write(
            L"initial_display_retry attempt=%u delay_ms=%u remaining_ms=%llu scene_epoch_valid=0",
            attempt,
            delay,
            static_cast<unsigned long long>(remaining));
        Sleep(delay);
        initialRetryDelay = std::min(initialRetryDelay * 2U,
                                     DisplayRefreshRetry::kMaximumDelayMs);
    }

    if (!initialRefreshSucceeded)
    {
        [[maybe_unused]] const std::uint64_t terminalSeq =
            logTopologyRefreshOutcome(L"terminal", false, true);
        DestroyWindow(hWnd);
        SetLastError(ERROR_TIMEOUT);
        return false;
    }

    trayAndPower_.initialize(hInstance, hWnd, runtime_.liveSettings().paused);
    return true;
}

void WindowsAppHost::cleanupControllerResources() noexcept
{
    if (controllerWindow_)
    {
        KillTimer(controllerWindow_, kTimerSnow);
        KillTimer(controllerWindow_, kTimerDisplayRetry);
        KillTimer(controllerWindow_, kTimerWindowScene);
    }
    trayAndPower_.shutdown(controllerWindow_);
    stopWindowSceneProvider();
    themeConsole_.CloseWithoutRollback();
}

BOOL WindowsAppHost::runHighResolutionMessageLoop(MSG &message)
{
    HANDLE timer = CreateWaitableTimerExW(nullptr,
                                          nullptr,
                                          CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                          TIMER_ALL_ACCESS);
    if (!timer)
        timer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
    if (!timer)
        return -1;

    auto       deadline = SteadyClock::now();
    const auto computePeriod = [this] {
        const bool allCleared = overlayHost_.areAllFullscreenOverlaysCleared(
            windowSceneSnapshot_, runtime_.liveSettings().pauseOnFullscreen);
        const bool idle = runtime_.shouldIdleCadence(
            windowSceneSnapshot_,
            trayAndPower_.sessionLocked(),
            trayAndPower_.displayPoweredOff(),
            allCleared);
        const double seconds = idle ? 0.5 : (1.0 / 60.0);
        return std::chrono::duration_cast<SteadyClock::duration>(
            std::chrono::duration<double>(seconds));
    };
    auto cadence = computePeriod();

    for (;;)
    {
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
        {
            if (message.message == WM_QUIT)
            {
                CloseHandle(timer);
                return 0;
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
            if (SteadyClock::now() >= deadline)
                break;
        }

        const auto currentCadence = computePeriod();
        if (currentCadence != cadence)
        {
            cadence = currentCadence;
            runtime_.resetFrameClock();
            deadline = SteadyClock::now();
        }
        if (SteadyClock::now() >= deadline)
        {
            if (controllerWindow_)
                SendMessageW(controllerWindow_, WM_TIMER, kTimerSnow, 0);
            deadline += cadence;
            const auto now = SteadyClock::now();
            if (deadline <= now)
                deadline += cadence * ((now - deadline) / cadence + 1);
        }

        const auto    remaining = deadline - SteadyClock::now();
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

LRESULT CALLBACK WindowsAppHost::StaticControllerWndProc(HWND   hWnd,
                                                         UINT   message,
                                                         WPARAM wParam,
                                                         LPARAM lParam)
{
    WindowsAppHost *self = nullptr;
    if (message == WM_NCCREATE)
    {
        const auto *cs = reinterpret_cast<const CREATESTRUCTW *>(lParam);
        self           = static_cast<WindowsAppHost *>(cs->lpCreateParams);
        SetWindowLongPtrW(
            hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        if (self != nullptr)
            self->controllerWindow_ = hWnd;
    }
    else
    {
        self = reinterpret_cast<WindowsAppHost *>(
            GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    }

    if (self != nullptr)
        return self->handleControllerMessage(hWnd, message, wParam, lParam);
    return DefWindowProcW(hWnd, message, wParam, lParam);
}

void WindowsAppHost::WakeWindowSceneController(void *context) noexcept
{
    auto *self = static_cast<WindowsAppHost *>(context);
    if (self == nullptr)
        return;
    self->windowSceneEventWakeCount_.fetch_add(1, std::memory_order_relaxed);
    if (self->controllerWindow_ != nullptr)
        (void)PostMessageW(
            self->controllerWindow_, kMsgWindowSceneDirty, 0, 0);
}

LRESULT WindowsAppHost::handleControllerMessage(HWND   hWnd,
                                                UINT   message,
                                                WPARAM wParam,
                                                LPARAM lParam)
{
    const UINT taskbarMsg = trayAndPower_.taskbarCreatedMessage();
    if (taskbarMsg != 0 && message == taskbarMsg)
    {
        trayAndPower_.readdTrayIcon(runtime_.liveSettings().paused);
        return 0;
    }
    if (message == kOpenSettingsRemoteMsg)
    {
        SendMessageW(hWnd, WM_COMMAND, IDM_TRAY_SETTING, 0);
        return 0;
    }

    switch (message)
    {
    case WM_DISPLAYCHANGE:
        queueDisplayRefresh(
            DisplayRefreshReason::displayChange, L"WM_DISPLAYCHANGE");
        return 0;

    case WM_SETTINGCHANGE:
        if (IsDisplayRelatedSettingChange(wParam) ||
            IsDisplaySettingSection(lParam))
        {
            queueDisplayRefresh(
                DisplayRefreshReason::settingChange, L"WM_SETTINGCHANGE");
        }
        if (IsWallpaperRelatedSettingChange(wParam, lParam))
            refreshDetectedWallpaperBackdrop(L"WM_SETTINGCHANGE");
        return 0;

    case WM_SYSCOLORCHANGE:
        refreshDetectedWallpaperBackdrop(L"WM_SYSCOLORCHANGE");
        return 0;

    case WM_WTSSESSION_CHANGE:
        if (trayAndPower_.handleSessionChange(wParam))
            runtime_.resetFrameClock();
        return 0;

    case WM_POWERBROADCAST:
        if (trayAndPower_.handlePowerBroadcast(wParam, lParam))
            runtime_.resetFrameClock();
        return 0;

    case kMsgWindowSceneDirty: {
        const std::uint64_t now = GetTickCount64();
        taskbarCollector_.requestEventRefresh(now);
        scheduleWindowSceneRefresh(now);
        return 0;
    }

    case kMsgRefreshDisplays:
        handleDisplayRefreshMessage(hWnd);
        return 0;

    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE)
            DestroyWindow(hWnd);
        return 0;

    case WM_TIMER:
        if (wParam == kTimerDisplayRetry)
        {
            const DisplayRefreshAction action =
                displayRefreshRetry_.timerFired(GetTickCount64());
            if (action == DisplayRefreshAction::none)
                return 0;
            KillTimer(hWnd, kTimerDisplayRetry);
            if (action == DisplayRefreshAction::terminalExit)
            {
                failDisplayRefresh(L"timer_deadline");
                return 0;
            }
            if (!PostMessageW(hWnd, kMsgRefreshDisplays, 0, 0))
                failDisplayRefresh(L"retry_post_message");
            return 0;
        }
        if (wParam == kTimerWindowScene)
        {
            KillTimer(hWnd, kTimerWindowScene);
            scheduleWindowSceneRefresh(GetTickCount64());
            return 0;
        }
        if (wParam == kTimerSnow)
        {
            handleSnowTimerTick(hWnd);
            return 0;
        }
        break;

    case TrayAndPowerMonitor::kTrayCallbackMessage:
        if (lParam == WM_LBUTTONDBLCLK)
        {
            SendMessageW(hWnd, WM_COMMAND, IDM_TRAY_PAUSE, 0);
            return 0;
        }
        if (lParam == WM_RBUTTONUP)
        {
            trayAndPower_.showContextMenu(
                hWnd,
                runtime_.liveSettings(),
                IsStartupShortcutEnabled(),
                updateCoordinator_.isChecking(),
                [this](bool active) {
                    setModalSnowTimer(trayMenuTimer_, active);
                },
                logger_);
            return 0;
        }
        return 0;

    case WM_COMMAND:
        handleCommand(hWnd, LOWORD(wParam));
        return 0;

    case kMsgUpdateResult:
        handleUpdateCheckResult(hWnd);
        return 0;

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hWnd, &ps);
        EndPaint(hWnd, &ps);
        return 0;
    }

    case WM_DESTROY:
        cleanupControllerResources();
        overlayHost_.destroyAll(logger_);
        PostQuitMessage(0);
        return 0;

    case WM_NCDESTROY:
        if (controllerWindow_ == hWnd)
            controllerWindow_ = nullptr;
        SetWindowLongPtrW(hWnd, GWLP_USERDATA, 0);
        return DefWindowProcW(hWnd, message, wParam, lParam);

    default:
        break;
    }
    return DefWindowProcW(hWnd, message, wParam, lParam);
}

void WindowsAppHost::handleCommand(HWND hWnd, int commandId)
{
    auto &cfg = runtime_.mutableLiveSettings();
    switch (commandId)
    {
    case IDM_TRAY_PAUSE:
        cfg.paused = !cfg.paused;
        runtime_.resetFrameClock();
        persistCurrentSettings();
        break;
    case IDM_TRAY_PALETTE_TWILIGHT:
        cfg.snow.palette = yuki::DreamyPalette::twilightSnowscape;
        persistCurrentSettings();
        break;
    case IDM_TRAY_PALETTE_SAKURA:
        cfg.snow.palette = yuki::DreamyPalette::sakuraBlossom;
        persistCurrentSettings();
        break;
    case IDM_TRAY_BACKDROP_AUTO:
        cfg.snow.backdropMode = yuki::DreamyBackdropMode::autoDetect;
        persistCurrentSettings();
        break;
    case IDM_TRAY_BACKDROP_DARK:
        cfg.snow.backdropMode = yuki::DreamyBackdropMode::darkBackdrop;
        persistCurrentSettings();
        break;
    case IDM_TRAY_BACKDROP_LIGHT:
        cfg.snow.backdropMode = yuki::DreamyBackdropMode::lightBackdrop;
        persistCurrentSettings();
        break;
    case IDM_TRAY_TOGGLE_FRONTSNOW:
        cfg.snow.snowInFrontOfWindows = !cfg.snow.snowInFrontOfWindows;
        persistCurrentSettings();
        break;
    case IDM_TRAY_TOGGLE_ACCUM:
        cfg.snow.accumulationEnabled = !cfg.snow.accumulationEnabled;
        persistCurrentSettings();
        break;
    case IDM_TRAY_TOGGLE_MELT:
        cfg.snow.bottomMeltEnabled = !cfg.snow.bottomMeltEnabled;
        persistCurrentSettings();
        break;
    case IDM_TRAY_TOGGLE_MOUSE:
        cfg.snow.pointerInteractionEnabled =
            !cfg.snow.pointerInteractionEnabled;
        persistCurrentSettings();
        break;
    case IDM_TRAY_TOGGLE_FSPAUSE:
        cfg.pauseOnFullscreen = !cfg.pauseOnFullscreen;
        persistCurrentSettings();
        break;
    case IDM_TRAY_TOGGLE_AUTOSTART:
        (void)SetStartupShortcutEnabled(!IsStartupShortcutEnabled());
        themeConsole_.SyncFromExternalState();
        break;
    case IDM_TRAY_CLEAR_SNOW:
        runtime_.clearAccumulatedSnow();
        break;
    case IDM_TRAY_CHECK_UPDATE:
        triggerAsyncUpdateCheck(themeConsole_.isOpen() &&
                                !IsIconic(themeConsole_.hwnd()));
        break;
    case IDM_TRAY_SETTING:
        (void)WindowsConsoleShellAdapter(*this).openOrFocusConsole();
        break;
    case IDM_TRAY_EXIT:
        DestroyWindow(hWnd);
        break;
    default:
        break;
    }
}

void WindowsAppHost::refreshDetectedWallpaperBackdrop(const wchar_t *reason)
{
    const WallpaperBackdropSample sample = DetectDesktopWallpaperBackdrop();
    runtime_.setDetectedLightBackdrop(sample.isLight);
    logger_.write(
        L"wallpaper_backdrop reason=%ls luminance=%.3f is_light=%u from_image=%u",
        reason ? reason : L"unknown",
        static_cast<double>(sample.luminance),
        sample.isLight ? 1u : 0u,
        sample.fromImageFile ? 1u : 0u);
    if (themeConsole_.isOpen())
        InvalidateRect(themeConsole_.hwnd(), nullptr, FALSE);
}

void WindowsAppHost::persistCurrentSettings()
{
    runtime_.commitEditSession();
    trayAndPower_.updateTooltip(runtime_.liveSettings().paused);
    (void)SaveAppSettings(settingsPath_, runtime_.liveSettings());
    themeConsole_.SyncFromExternalState();
}

bool WindowsAppHost::openOrFocusConsole()
{
    if (!themeConsole_.isOpen())
        runtime_.beginEditSession();

    ThemeConsoleCallbacks callbacks{};
    callbacks.liveSettings         = &runtime_.mutableLiveSettings();
    callbacks.onLivePreviewChanged = [this]() {
        runtime_.resetFrameClock();
        runtime_.applyLiveSettings();
        trayAndPower_.updateTooltip(runtime_.liveSettings().paused);
    };
    callbacks.onCommitSave = [this](bool autoStart) {
        runtime_.resetFrameClock();
        runtime_.commitEditSession();
        trayAndPower_.updateTooltip(runtime_.liveSettings().paused);
        (void)SaveAppSettings(settingsPath_, runtime_.liveSettings());
        (void)SetStartupShortcutEnabled(autoStart);
    };
    callbacks.onCancelRollback = [this]() {
        runtime_.rollbackEditSession();
        trayAndPower_.updateTooltip(runtime_.liveSettings().paused);
    };
    callbacks.onClearSnow = [this]() { runtime_.clearAccumulatedSnow(); };
    callbacks.queryEngineStats = [this]() { return runtime_.stats(); };
    callbacks.queryDetectedLightBackdrop = [this]() {
        return runtime_.detectedLightBackdrop();
    };
    callbacks.onModalDragState = [this](bool active) {
        setModalSnowTimer(dlgSizeMoveTimer_, active);
    };
    callbacks.onRequestUpdateCheck = [this]() {
        triggerAsyncUpdateCheck(true);
    };
    callbacks.onSceneWindowEvent = [this](HWND                  consoleHwnd,
                                          NativeWindowEventKind kind) {
        if (!windowSceneProvider_ || consoleHwnd == nullptr)
            return;
        const auto nowMs = static_cast<std::uint64_t>(GetTickCount64());
        (void)windowSceneProvider_->recordEvent(
            {kind,
             static_cast<NativeWindowToken>(
                 reinterpret_cast<std::uintptr_t>(consoleHwnd)),
             static_cast<std::uint32_t>(GetCurrentProcessId()),
             nowMs});
        if (!displayRefreshRetryPending_ && !displayRefreshRetry_.active() &&
            (kind == NativeWindowEventKind::show ||
             kind == NativeWindowEventKind::hide ||
             kind == NativeWindowEventKind::destroy ||
             kind == NativeWindowEventKind::minimize ||
             kind == NativeWindowEventKind::restore ||
             kind == NativeWindowEventKind::foreground))
        {
            if (const auto request =
                    windowSceneProvider_->beginImmediateRefresh(nowMs))
            {
                (void)captureAndPublishWindowScene(
                    *request, nowMs, L"console_window");
            }
        }
        else
        {
            scheduleWindowSceneRefresh(nowMs);
        }
    };

    if (!themeConsole_.OpenOrFocus(hInstance_, controllerWindow_, callbacks))
    {
        logger_.write(L"WARNING: ThemeConsoleWindow failed to open");
        return false;
    }
    return true;
}

void WindowsAppHost::handleSnowTimerTick(HWND hWnd)
{
    if (options_.quitAfterSeconds != 0 &&
        GetTickCount64() - runStartMs_ >=
            static_cast<ULONGLONG>(options_.quitAfterSeconds) * 1000ULL)
    {
        DestroyWindow(hWnd);
        return;
    }

    if (runtime_.liveSettings().paused || trayAndPower_.sessionLocked() ||
        trayAndPower_.displayPoweredOff())
    {
        runtime_.resetFrameClock();
        recordFrame(0.0, GetTickCount64());
        return;
    }

    LARGE_INTEGER workStart{};
    QueryPerformanceCounter(&workStart);
    const std::int64_t frameTimestampNs = NowMonotonicNanoseconds();
    const ULONGLONG    tick             = GetTickCount64();

    const bool refreshInFlight =
        displayRefreshRetryPending_ || displayRefreshRetry_.active();
    if (!refreshInFlight && windowSceneProvider_ &&
        windowSceneProvider_->millisecondsUntilScheduledRefresh(tick) == 0)
    {
        (void)refreshWindowSceneIfDue(tick, L"periodic_or_event");
    }
    if (!refreshInFlight && taskbarCollector_.takeEventIfDue(tick))
    {
        (void)taskbarCollector_.refreshForCurrentTopology(
            displayRegistry_.records(),
            lastCommittedTopologySequence_,
            tick,
            sceneEpochVerified_,
            logger_);
        updateWindowSceneTaskbarHealth();
    }
    if (!refreshInFlight && taskbarCollector_.shouldRunPeriodic(tick, 2500))
    {
        (void)taskbarCollector_.refreshForCurrentTopology(
            displayRegistry_.records(),
            lastCommittedTopologySequence_,
            tick,
            sceneEpochVerified_,
            logger_);
        updateWindowSceneTaskbarHealth();
    }

    const bool allSuppressedCleared =
        WindowsOverlayBackendAdapter(overlayHost_, logger_).areAllFullscreenOverlaysCleared(
            windowSceneSnapshot_, runtime_.liveSettings().pauseOnFullscreen);
    if (!refreshInFlight &&
        runtime_.shouldIdleCadence(windowSceneSnapshot_,
                                   trayAndPower_.sessionLocked(),
                                   trayAndPower_.displayPoweredOff(),
                                   allSuppressedCleared))
    {
        runtime_.resetFrameClock();
        recordFrame(0.0, tick);
        return;
    }

    const yuki::DesktopSnapshot snapshot =
        buildDesktopSnapshot(NowMonotonicNanoseconds(), refreshInFlight);

    yuki::RuntimeTickInput tickInput{};
    tickInput.frameTimestampNanoseconds = frameTimestampNs;
    tickInput.sessionLocked             = trayAndPower_.sessionLocked();
    tickInput.displayPoweredOff         = trayAndPower_.displayPoweredOff();
    tickInput.allSuppressedCleared      = allSuppressedCleared;
    tickInput.topologyRefreshInFlight   = refreshInFlight;
    (void)runtime_.tickFrame(tickInput, snapshot, windowSceneSnapshot_);

    const HRESULT renderResult = overlayHost_.renderAll(
        runtime_, windowSceneSnapshot_, options_.showDebugOverlay);
    logTopologySettledIfReady(renderResult);
    if (FAILED(renderResult))
    {
        ++consecutiveRenderFails_;
        if (consecutiveRenderFails_ == 1 ||
            tick - lastRenderErrorLogMs_ >= 5000)
        {
            logger_.write(L"WARNING: render failed hr=0x%08X consecutive=%u",
                          static_cast<unsigned int>(renderResult),
                          consecutiveRenderFails_);
            lastRenderErrorLogMs_ = tick;
        }
        if (consecutiveRenderFails_ >= 30)
        {
            logger_.write(L"ERROR: render did not recover within 30 frames");
            failureSeen_ = true;
        }
    }
    else
    {
        consecutiveRenderFails_ = 0;
    }

    LARGE_INTEGER workEnd{};
    QueryPerformanceCounter(&workEnd);
    const double workMs =
        frameStats_.frequency.QuadPart > 0
            ? static_cast<double>(workEnd.QuadPart - workStart.QuadPart) *
                  1000.0 / static_cast<double>(frameStats_.frequency.QuadPart)
            : 0.0;
    recordFrame(workMs, tick);
}

void WindowsAppHost::handleDisplayRefreshMessage(HWND hWnd)
{
    const ULONGLONG            attemptStartedAt = GetTickCount64();
    const DisplayRefreshAction attemptAction =
        displayRefreshRetry_.beginAttempt(attemptStartedAt);
    if (attemptAction == DisplayRefreshAction::none)
        return;
    if (attemptAction == DisplayRefreshAction::terminalExit)
    {
        failDisplayRefresh(L"before_attempt");
        return;
    }

    logger_.write(
        L"display_refresh_attempt attempt=%u elapsed_ms=%llu reasons=0x%08X overlays=%zu displays=%zu",
        displayRefreshRetry_.attempts(),
        static_cast<unsigned long long>(attemptStartedAt -
                                        displayRefreshRetry_.startedAt()),
        static_cast<unsigned int>(displayRefreshRetry_.reasons()),
        overlayHost_.count(),
        displayRegistry_.records().size());

    if (!refreshDisplayOverlays(false))
    {
        if (displayRefreshRetry_.unrecoverableFailure() ==
            DisplayRefreshAction::terminalExit)
        {
            failDisplayRefresh(L"unrecoverable_refresh");
        }
        return;
    }

    if (displayRefreshRetryPending_)
    {
        armDisplayRefreshRetry();
        return;
    }

    const UINT      attempts          = displayRefreshRetry_.attempts();
    const ULONGLONG sequenceStartedAt = displayRefreshRetry_.startedAt();
    const auto      reasons           = displayRefreshRetry_.reasons();
    KillTimer(hWnd, kTimerDisplayRetry);
    reconcileCurrentDesktop();
    if (themeConsole_.isOpen())
        InvalidateRect(themeConsole_.hwnd(), nullptr, FALSE);

    const ULONGLONG commitCompletedAt = GetTickCount64();
    const ULONGLONG elapsed =
        commitCompletedAt >= sequenceStartedAt
            ? commitCompletedAt - sequenceStartedAt
            : 0;
    const bool currentSequenceExpired =
        displayRefreshRetry_.deadlineExpired(commitCompletedAt);
    const DisplayRefreshAction successAction =
        displayRefreshRetry_.succeeded(commitCompletedAt);
    const DisplayRefreshCompletionRoute completionRoute =
        RouteDisplayRefreshCompletion(successAction);

    if (currentSequenceExpired)
    {
        displayRefreshRetryPending_ = true;
        runtime_.resetSceneTracker();
        sceneEpochVerified_ = false;
        failDisplayRefreshAt(L"commit_deadline", commitCompletedAt);
        return;
    }

    const bool followUpQueued =
        completionRoute == DisplayRefreshCompletionRoute::postFollowUp;
    const bool completionFailed =
        completionRoute == DisplayRefreshCompletionRoute::failTerminal ||
        completionRoute == DisplayRefreshCompletionRoute::failContract;
    displayRefreshRetryPending_ = followUpQueued || completionFailed;
    if (displayRefreshRetryPending_)
    {
        runtime_.resetSceneTracker();
        sceneEpochVerified_ = false;
    }

    if (completionRoute == DisplayRefreshCompletionRoute::failContract)
    {
        logger_.write(
            L"ERROR: display refresh completion contract violated stage=success_action action=%u",
            static_cast<unsigned int>(successAction));
        failDisplayRefreshAt(L"success_action_contract", commitCompletedAt);
        return;
    }

    const std::uint64_t committedSequence = logTopologyRefreshOutcomeAt(
        L"committed", displayRefreshRetryPending_, false, elapsed);
    lastCommittedTopologySequence_ = committedSequence;
    taskbarCollector_.logCommittedCarrierState(committedSequence, logger_);

    const bool topologyChanged =
        lastDisplayRefreshDiff_.added != 0 ||
        lastDisplayRefreshDiff_.updated != 0 ||
        lastDisplayRefreshDiff_.removed != 0;
    if (!completionFailed &&
        (topologyChanged || !pendingTopologySettled_.active))
    {
        pendingTopologySettled_ = {
            true,
            false,
            committedSequence,
            commitCompletedAt,
            taskbarCollector_.readinessState(),
            taskbarCollector_.verifiedObservedCount()};
    }

    logger_.write(
        L"display_refresh_committed attempts=%u elapsed_ms=%llu reasons=0x%08X overlays=%zu displays=%zu action=%u",
        attempts,
        static_cast<unsigned long long>(elapsed),
        static_cast<unsigned int>(reasons),
        overlayHost_.count(),
        displayRegistry_.records().size(),
        static_cast<unsigned int>(successAction));

    switch (completionRoute)
    {
    case DisplayRefreshCompletionRoute::complete:
        displayRefreshRetryPending_ = false;
        break;
    case DisplayRefreshCompletionRoute::postFollowUp:
        if (!PostMessageW(hWnd, kMsgRefreshDisplays, 0, 0))
            failDisplayRefreshAt(L"followup_post_message", commitCompletedAt);
        break;
    case DisplayRefreshCompletionRoute::failTerminal:
        failDisplayRefreshAt(L"followup_deadline", commitCompletedAt);
        break;
    case DisplayRefreshCompletionRoute::failContract:
        break;
    }
}

void WindowsAppHost::handleUpdateCheckResult(HWND hWnd)
{
    const WideUpdateCheckResult res = updateCoordinator_.ConsumeResult();
    const bool consoleVisible =
        themeConsole_.isOpen() && !IsIconic(themeConsole_.hwnd());
    const HWND modalParent = consoleVisible ? themeConsole_.hwnd() : hWnd;

    themeConsole_.NotifyUpdateResult(res);
    if (res.status == yuki::UpdateCheckStatus::updateAvailable)
    {
        std::wstring prompt = L"发现 Yuki 新版本：" + res.latestTag +
                              L"（来源：" + res.sourceName + L"，当前版本：v" +
                              kCurrentVersionWide + L"）\n";
        if (!res.releaseNotes.empty())
            prompt += L"\n更新说明：\n" + res.releaseNotes + L"\n";
        prompt += L"\n是否立即打开浏览器前往下载页面？";

        setModalSnowTimer(updateModalTimer_, true);
        const int choice = MessageBoxW(modalParent,
                                       prompt.c_str(),
                                       L"Yuki 检查更新",
                                       MB_YESNO | MB_ICONINFORMATION);
        setModalSnowTimer(updateModalTimer_, false);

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
    else if (res.status == yuki::UpdateCheckStatus::upToDate)
    {
        if (!res.fromConsoleUi || !consoleVisible)
        {
            const std::wstring msg = std::wstring(L"当前 Yuki v") +
                                     kCurrentVersionWide + L" 已经是最新版本！";
            setModalSnowTimer(updateModalTimer_, true);
            MessageBoxW(
                modalParent, msg.c_str(), L"Yuki 检查更新", MB_OK | MB_ICONINFORMATION);
            setModalSnowTimer(updateModalTimer_, false);
        }
    }
    else
    {
        if (!res.fromConsoleUi || !consoleVisible)
        {
            setModalSnowTimer(updateModalTimer_, true);
            MessageBoxW(
                modalParent,
                L"暂时无法连接 Gitee 或 GitHub 更新源，请检查网络后稍后再试。",
                L"Yuki 检查更新",
                MB_OK | MB_ICONWARNING);
            setModalSnowTimer(updateModalTimer_, false);
        }
    }
}

bool WindowsAppHost::refreshDisplayOverlays(bool initial)
{
    const std::vector<NativeDisplayRecord> oldRecords =
        displayRegistry_.records();
    const bool hadLastKnownGood =
        !oldRecords.empty() && overlayHost_.topologyIsExact(oldRecords);
    if ((!oldRecords.empty() || overlayHost_.count() != 0) && !hadLastKnownGood)
    {
        logger_.write(
            L"ERROR: existing overlay topology is not exact before refresh");
        return false;
    }

    DisplayTopologyDiff diff;
    const DisplayEnumerationResult result = displayRegistry_.refresh(diff);
    lastDisplayRefreshDiff_ = {
        diff.added.size(), diff.updated.size(), diff.removed.size()};
    if (!result.succeeded)
    {
        logger_.write(L"WARNING: display enumeration failed error=%lu",
                      result.error);
        displayRefreshRetryPending_ = hadLastKnownGood;
        if (hadLastKnownGood)
        {
            [[maybe_unused]] const std::uint64_t rollbackSeq =
                logTopologyRefreshOutcome(L"rolled_back", true, false);
        }
        return hadLastKnownGood;
    }

    VerifiedObstacleCapture preObstacles =
        taskbarCollector_.captureVerifiedObstacles(
            displayRegistry_.records(),
            oldRecords,
            initial ? L"initial_pre_overlay" : L"refresh_pre_overlay",
            logger_);
    if (!preObstacles.succeeded)
    {
        taskbarCollector_.logVerifiedObstacleFailure(
            initial ? L"initial_pre_overlay" : L"refresh_pre_overlay",
            preObstacles,
            result.records.size(),
            L"continue_taskbar_pending",
            sceneEpochVerified_,
            logger_);
    }

    bool retryPending = false;
    if (!overlayHost_.syncOverlaysTransaction(hInstance_,
                                              controllerWindow_,
                                              windowTitle_,
                                              displayRegistry_,
                                              oldRecords,
                                              diff,
                                              initial,
                                              hadLastKnownGood,
                                              retryPending,
                                              logger_))
    {
        displayRefreshRetryPending_ = retryPending;
        if (retryPending)
        {
            [[maybe_unused]] const std::uint64_t rollbackSeq =
                logTopologyRefreshOutcome(L"rolled_back", true, false);
        }
        return false;
    }

    VerifiedObstacleCapture finalObstacles =
        taskbarCollector_.captureVerifiedObstacles(
            displayRegistry_.records(),
            oldRecords,
            initial ? L"initial_pre_commit" : L"refresh_pre_commit",
            logger_);
    if (!finalObstacles.succeeded)
    {
        taskbarCollector_.logVerifiedObstacleFailure(
            initial ? L"initial_pre_commit" : L"refresh_pre_commit",
            finalObstacles,
            displayRegistry_.records().size(),
            L"commit_taskbar_pending",
            sceneEpochVerified_,
            logger_);
    }

    const bool topologyChanged = initial || !hadLastKnownGood || !diff.empty();
    const std::uint64_t nowMs  = GetTickCount64();
    taskbarCollector_.commitTopologyObstacles(
        topologyChanged, std::move(finalObstacles), nowMs);
    (void)refreshWindowSceneForTopology(
        nowMs, initial ? L"initial_topology" : L"display_topology");
    displayRefreshRetryPending_ = false;
    return true;
}

void WindowsAppHost::queueDisplayRefresh(DisplayRefreshReason        reason,
                                         const wchar_t              *source,
                                         DisplayRefreshRequestOrigin origin)
{
    if (!controllerWindow_ || !IsWindow(controllerWindow_))
        return;

    const ULONGLONG            now       = GetTickCount64();
    const bool                 wasActive = displayRefreshRetry_.active();
    const DisplayRefreshAction action =
        displayRefreshRetry_.request(reason, now, origin);
    const bool isActive         = displayRefreshRetry_.active();
    displayRefreshRetryPending_ = isActive;
    if (!wasActive && isActive)
    {
        runtime_.resetSceneTracker();
        sceneEpochVerified_ = false;
    }
    if (action == DisplayRefreshAction::terminalExit)
    {
        failDisplayRefresh(L"request_deadline");
        return;
    }
    if (action == DisplayRefreshAction::attemptNow)
    {
        if (!PostMessageW(controllerWindow_, kMsgRefreshDisplays, 0, 0))
        {
            failDisplayRefresh(L"post_message");
            return;
        }
    }

    const ULONGLONG remaining =
        isActive && now < displayRefreshRetry_.deadlineAt()
            ? displayRefreshRetry_.deadlineAt() - now
            : 0;
    logger_.write(
        L"display_refresh_request source=%ls origin=%ls merged=%u reasons=0x%08X followup_reasons=0x%08X attempts=%u deadline_ms=%llu",
        source,
        origin == DisplayRefreshRequestOrigin::transactionGenerated
            ? L"transaction_generated"
            : L"observed",
        wasActive ? 1u : 0u,
        static_cast<unsigned int>(displayRefreshRetry_.reasons()),
        static_cast<unsigned int>(displayRefreshRetry_.followUpReasons()),
        displayRefreshRetry_.attempts(),
        static_cast<unsigned long long>(remaining));
}

bool WindowsAppHost::armDisplayRefreshRetry()
{
    const ULONGLONG            now = GetTickCount64();
    const DisplayRefreshAction action =
        displayRefreshRetry_.transientFailure(now);
    if (action == DisplayRefreshAction::terminalExit)
    {
        failDisplayRefresh(L"deadline");
        return false;
    }
    const ULONGLONG remaining = displayRefreshRetry_.deadlineAt() - now;
    const UINT      delay     = displayRefreshRetry_.retryDelay(now);
    if (delay == 0 ||
        !SetTimer(controllerWindow_, kTimerDisplayRetry, delay, nullptr))
    {
        logger_.write(L"ERROR: display topology retry timer failed error=%lu",
                      GetLastError());
        failDisplayRefresh(L"set_timer");
        return false;
    }
    displayRefreshRetry_.retryScheduled();
    logger_.write(
        L"display_refresh_retry_scheduled attempt=%u delay_ms=%u remaining_ms=%llu reasons=0x%08X",
        displayRefreshRetry_.attempts(),
        delay,
        static_cast<unsigned long long>(remaining),
        static_cast<unsigned int>(displayRefreshRetry_.reasons()));
    return true;
}

void WindowsAppHost::failDisplayRefresh(const wchar_t *stage)
{
    failDisplayRefreshAt(stage, GetTickCount64());
}

void WindowsAppHost::failDisplayRefreshAt(const wchar_t *stage,
                                          std::uint64_t  observedAtMs)
{
    const ULONGLONG elapsed =
        observedAtMs >= displayRefreshRetry_.startedAt()
            ? observedAtMs - displayRefreshRetry_.startedAt()
            : 0;
    logger_.write(
        L"display_refresh_terminal stage=%ls attempts=%u elapsed_ms=%llu started_at_ms=%llu deadline_at_ms=%llu reasons=0x%08X overlays=%zu displays=%zu action=exit",
        stage,
        displayRefreshRetry_.attempts(),
        static_cast<unsigned long long>(elapsed),
        static_cast<unsigned long long>(displayRefreshRetry_.startedAt()),
        static_cast<unsigned long long>(displayRefreshRetry_.deadlineAt()),
        static_cast<unsigned int>(displayRefreshRetry_.reasons()),
        overlayHost_.count(),
        displayRegistry_.records().size());
    [[maybe_unused]] const std::uint64_t terminalSeq =
        logTopologyRefreshOutcomeAt(L"terminal", false, false, elapsed);

    if (controllerWindow_)
        KillTimer(controllerWindow_, kTimerDisplayRetry);
    displayRefreshRetryPending_ = true;
    failureSeen_                = true;
    if (exitCode_ == 0)
        exitCode_ = 8;
    if (!controllerWindow_ || !DestroyWindow(controllerWindow_))
    {
        cleanupControllerResources();
        overlayHost_.destroyAll(logger_);
        PostQuitMessage(exitCode_);
    }
}

std::uint64_t WindowsAppHost::logTopologyRefreshOutcomeAt(
    const wchar_t *status,
    bool           retryPending,
    bool           initial,
    std::uint64_t  elapsedMs)
{
    const yuki::DreamyEngineStats engineStats = runtime_.stats();
    const std::uint64_t           sequence    = ++topologyRefreshLogSequence_;
    logger_.write(
        L"topology_refresh session=%llu sequence=%llu initial=%u status=%ls elapsed_ms=%llu displays=%zu overlays=%zu added=%zu updated=%zu removed=%zu airborne=%zu overlay_create=%llu overlay_destroy=%llu scene_epoch_valid=%u taskbar_observed=%zu mismatch=%llu retry_pending=%u taskbar_state=%ls",
        static_cast<unsigned long long>(logger_.sessionToken()),
        static_cast<unsigned long long>(sequence),
        initial ? 1u : 0u,
        status,
        static_cast<unsigned long long>(elapsedMs),
        displayRegistry_.records().size(),
        overlayHost_.count(),
        lastDisplayRefreshDiff_.added,
        lastDisplayRefreshDiff_.updated,
        lastDisplayRefreshDiff_.removed,
        engineStats.airborneFlakeCount,
        static_cast<unsigned long long>(overlayHost_.createCount()),
        static_cast<unsigned long long>(overlayHost_.destroyCount()),
        sceneEpochVerified_ ? 1u : 0u,
        taskbarCollector_.verifiedObservedCount(),
        static_cast<unsigned long long>(taskbarCollector_.mismatchCount()),
        retryPending ? 1u : 0u,
        taskbarCollector_.readinessStateName());
    return sequence;
}

std::uint64_t WindowsAppHost::logTopologyRefreshOutcome(const wchar_t *status,
                                                        bool retryPending,
                                                        bool initial)
{
    const ULONGLONG now = GetTickCount64();
    const ULONGLONG elapsed =
        displayRefreshRetry_.active() &&
                now >= displayRefreshRetry_.startedAt()
            ? now - displayRefreshRetry_.startedAt()
            : 0;
    return logTopologyRefreshOutcomeAt(status, retryPending, initial, elapsed);
}

void WindowsAppHost::logTopologySettledIfReady(HRESULT renderResult)
{
    if (!pendingTopologySettled_.active || FAILED(renderResult) ||
        displayRefreshRetryPending_ || displayRefreshRetry_.active() ||
        !sceneEpochVerified_ ||
        !overlayHost_.allResourcesActive(displayRegistry_.records()) ||
        windowSceneSnapshot_.health == yuki::SnapshotHealth::failed ||
        !windowSceneSnapshotIsCoherent())
    {
        return;
    }

    const yuki::DreamyEngineStats engineStats = runtime_.stats();
    const std::uint64_t           created     = overlayHost_.createCount();
    const std::uint64_t           destroyed   = overlayHost_.destroyCount();
    const std::uint64_t outstanding = created >= destroyed ? created - destroyed : 0;

    logger_.write(
        L"topology_settled session=%llu sequence=%llu initial=%u elapsed_ms=%llu displays=%zu overlays=%zu airborne=%zu overlay_create=%llu overlay_destroy=%llu overlay_outstanding=%llu scene_epoch_valid=1 taskbar_observed=%zu mismatch=%llu retry_pending=0 taskbar_state=%ls",
        static_cast<unsigned long long>(logger_.sessionToken()),
        static_cast<unsigned long long>(pendingTopologySettled_.refreshSequence),
        pendingTopologySettled_.initial ? 1u : 0u,
        static_cast<unsigned long long>(GetTickCount64() -
                                        pendingTopologySettled_.committedAtMs),
        displayRegistry_.records().size(),
        overlayHost_.count(),
        engineStats.airborneFlakeCount,
        static_cast<unsigned long long>(created),
        static_cast<unsigned long long>(destroyed),
        static_cast<unsigned long long>(outstanding),
        pendingTopologySettled_.taskbarObserved,
        static_cast<unsigned long long>(taskbarCollector_.mismatchCount()),
        pendingTopologySettled_.taskbarState == TaskbarSceneState::ready
            ? L"ready"
            : L"pending");
    pendingTopologySettled_ = {};
}

DesktopSnapshot WindowsAppHost::buildDesktopSnapshot(
    std::int64_t timestampNanoseconds, bool suppressPointer)
{
    POINT pointer{};
    const bool pointerValid = !suppressPointer && GetCursorPos(&pointer) != FALSE;
    if (!pointerValid && !suppressPointer)
    {
        const auto error = GetLastError();
        const auto now = GetTickCount64();
        if (now - lastCursorErrorLogMs_ >= 5000)
        {
            logger_.write(L"WARNING: GetCursorPos failed error=%lu", error);
            lastCursorErrorLogMs_ = now;
        }
    }
    return sceneProjector_.BuildSnapshot(displayRegistry_, windowSceneSnapshot_,
                                          taskbarCollector_.systemObstacles(),
                                          pointer, pointerValid, timestampNanoseconds);
}

void WindowsAppHost::reconcileCurrentDesktop()
{
    runtime_.reconcileTopology(buildDesktopSnapshot(NowMonotonicNanoseconds(), false));
    sceneEpochVerified_ = true;
}

void WindowsAppHost::recordFrame(double workMilliseconds, ULONGLONG tick)
{
    ++frameStats_.frameCount;
    frameStats_.totalWorkMs += workMilliseconds;
    if (workMilliseconds > frameStats_.maximumWorkMs)
        frameStats_.maximumWorkMs = workMilliseconds;

    if (frameStats_.previousTickMs != 0)
    {
        const ULONGLONG interval = tick - frameStats_.previousTickMs;
        if (interval > frameStats_.maximumTickMs)
            frameStats_.maximumTickMs = interval;
    }
    frameStats_.previousTickMs = tick;

    if (frameStats_.intervalStartMs == 0)
        frameStats_.intervalStartMs = tick;
    if (tick - frameStats_.intervalStartMs < 10000)
        return;

    const yuki::DreamyEngineStats ds = runtime_.stats();
    const double                  avgMs =
        frameStats_.frameCount == 0
            ? 0.0
            : frameStats_.totalWorkMs /
                  static_cast<double>(frameStats_.frameCount);
    logger_.write(
        L"dreamy_stats frames=%llu work_avg_ms=%.3f work_max_ms=%.3f displays=%zu airborne=%zu sand_grains=%zu roof_grains=%zu avalanche=%zu paused=%u",
        static_cast<unsigned long long>(frameStats_.frameCount),
        avgMs,
        frameStats_.maximumWorkMs,
        ds.displayCount,
        ds.airborneFlakeCount,
        ds.sandGrainCount,
        ds.roofGrainCount,
        ds.avalancheCount,
        runtime_.liveSettings().paused ? 1u : 0u);
    frameStats_.frameCount      = 0;
    frameStats_.totalWorkMs     = 0.0;
    frameStats_.maximumWorkMs   = 0.0;
    frameStats_.maximumTickMs   = 0;
    frameStats_.intervalStartMs = tick;
}

void WindowsAppHost::resetWindowSceneSnapshotToFailure() noexcept
{
    windowSceneSnapshot_        = {};
    windowSceneSnapshot_.health = yuki::SnapshotHealth::failed;
}

void WindowsAppHost::publishWindowSceneCapture(
    const WindowSceneCapture &capture,
    const wchar_t            *source,
    std::uint64_t             elapsedMilliseconds)
{
    const std::vector<DisplayTaskbarSceneState> taskbarStates =
        taskbarCollector_.displayStates(displayRegistry_.records());
    yuki::WindowSceneSnapshot next =
        BuildWindowSceneSnapshot(displayRegistry_, capture, taskbarStates);

    std::size_t fragmentCount   = 0;
    std::size_t spanCount       = 0;
    std::size_t normalCount     = 0;
    std::size_t fullscreenCount = 0;
    std::size_t fallbackCount   = 0;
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

    windowSceneSnapshot_ = std::move(next);
    ++windowSceneCaptureCount_;
    if (capture.health == yuki::SnapshotHealth::failed)
        ++windowSceneFailureCount_;

    const auto motionActiveCount = static_cast<std::size_t>(std::count_if(
        capture.windows.begin(),
        capture.windows.end(),
        [](const NativeWindowSceneInput &w) { return w.motionActive; }));

    const WindowSceneFingerprint fingerprint{
        capture.health, capture.windows.size(), fragmentCount, spanCount,
        normalCount, fullscreenCount, fallbackCount, motionActiveCount};
    const bool topologyCapture = std::wcscmp(source, L"initial_topology") == 0 ||
                                 std::wcscmp(source, L"display_topology") == 0;
    if (lastWindowSceneFingerprint_ == fingerprint && !topologyCapture &&
        capture.health == yuki::SnapshotHealth::healthy)
    {
        return;
    }
    lastWindowSceneFingerprint_ = fingerprint;

    logger_.write(
        L"window_scene_capture session=%llu revision=%llu source=%ls health=%ls enumeration=%u windows=%zu fragments=%zu spans=%zu normal=%zu fullscreen_ground=%zu ground_fallback=%zu workspace_capability=%ls workspace_hidden=%zu identity_bindings=%zu queued_hints=%zu hook_active=%u motion_active=%zu elapsed_ms=%llu",
        static_cast<unsigned long long>(logger_.sessionToken()),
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
        WorkspaceVisibilityCapabilityName(capture.workspaceVisibilityCapability),
        windowSceneSnapshot_.workspaceHiddenWindowIds.size(),
        windowSceneProvider_ ? windowSceneProvider_->identityBindingCount() : 0U,
        windowSceneProvider_ ? windowSceneProvider_->queuedIdentityHintCount()
                             : 0U,
        windowSceneHookActive_ ? 1u : 0u,
        motionActiveCount,
        static_cast<unsigned long long>(elapsedMilliseconds));
}

bool WindowsAppHost::captureAndPublishWindowScene(
    const WindowSceneRefreshRequest &request,
    std::uint64_t                    startedAtMilliseconds,
    const wchar_t                   *source)
{
    if (!windowSceneProvider_)
        return false;

    std::vector<NativeWindowToken> ignored;
    ignored.reserve(overlayHost_.count() + 1U);
    if (controllerWindow_ != nullptr)
    {
        ignored.push_back(static_cast<NativeWindowToken>(
            reinterpret_cast<std::uintptr_t>(controllerWindow_)));
    }
    overlayHost_.appendWindowTokens(ignored);

    std::vector<NativeWindowToken> includedSelf;
    if (themeConsole_.isOpen())
    {
        includedSelf.push_back(static_cast<NativeWindowToken>(
            reinterpret_cast<std::uintptr_t>(themeConsole_.hwnd())));
    }

    const WindowSceneCapture capture =
        windowSceneProvider_->capture(ignored, &request, includedSelf);
    const std::uint64_t completedAtMs = GetTickCount64();
    const std::uint64_t elapsedMs =
        completedAtMs >= startedAtMilliseconds
            ? completedAtMs - startedAtMilliseconds
            : 0;
    publishWindowSceneCapture(capture, source, elapsedMs);
    const bool succeeded = capture.health != yuki::SnapshotHealth::failed;
    windowSceneProvider_->finishScheduledRefresh(succeeded, completedAtMs);
    return succeeded;
}

void WindowsAppHost::updateWindowSceneTaskbarHealth() noexcept
{
    const yuki::TaskbarSnapshotHealth health =
        taskbarCollector_.snapshotHealth();
    for (yuki::DisplayWindowScene &display : windowSceneSnapshot_.displays)
        display.taskbarHealth = health;
}

bool WindowsAppHost::windowSceneSnapshotIsCoherent() const noexcept
{
    if (windowSceneCaptureCount_ == 0 ||
        windowSceneSnapshot_.displays.size() !=
            displayRegistry_.records().size())
    {
        return false;
    }

    const yuki::TaskbarSnapshotHealth expectedHealth =
        taskbarCollector_.snapshotHealth();
    for (const NativeDisplayRecord &record : displayRegistry_.records())
    {
        const yuki::DisplayWindowScene *matched = nullptr;
        for (const yuki::DisplayWindowScene &candidate :
             windowSceneSnapshot_.displays)
        {
            if (candidate.id != record.id)
                continue;
            if (matched != nullptr)
                return false;
            matched = &candidate;
        }
        if (matched == nullptr || matched->taskbarHealth != expectedHealth)
            return false;
    }
    return true;
}

bool WindowsAppHost::refreshWindowSceneForTopology(std::uint64_t  nowMs,
                                                   const wchar_t *source)
{
    if (!windowSceneProvider_)
    {
        publishWindowSceneCapture({}, source, 0);
        return false;
    }
    windowSceneProvider_->requestCalibration(nowMs);
    const std::optional<WindowSceneRefreshRequest> request =
        windowSceneProvider_->beginImmediateRefresh(nowMs);
    if (!request)
    {
        publishWindowSceneCapture({}, source, 0);
        return false;
    }
    return captureAndPublishWindowScene(*request, nowMs, source);
}

bool WindowsAppHost::refreshWindowSceneIfDue(std::uint64_t  nowMs,
                                             const wchar_t *source)
{
    if (!windowSceneProvider_)
        return false;
    const std::optional<WindowSceneRefreshRequest> request =
        windowSceneProvider_->beginScheduledRefresh(nowMs);
    if (!request)
        return false;
    return captureAndPublishWindowScene(*request, nowMs, source);
}

void WindowsAppHost::scheduleWindowSceneRefresh(std::uint64_t nowMs)
{
    if (!windowSceneProvider_ || displayRefreshRetryPending_ ||
        displayRefreshRetry_.active() || !controllerWindow_)
    {
        return;
    }
    const std::uint64_t remaining =
        windowSceneProvider_->millisecondsUntilScheduledRefresh(nowMs);
    if (remaining == 0)
    {
        (void)refreshWindowSceneIfDue(nowMs, L"event_or_calibration");
        return;
    }
    if (remaining == (std::numeric_limits<std::uint64_t>::max)())
        return;
    const UINT delay = static_cast<UINT>(
        std::clamp<std::uint64_t>(remaining, 1U, USER_TIMER_MAXIMUM));
    if (!SetTimer(controllerWindow_, kTimerWindowScene, delay, nullptr))
    {
        logger_.write(L"window_scene_timer status=unavailable error=%lu",
                      GetLastError());
    }
}

void WindowsAppHost::stopWindowSceneProvider() noexcept
{
    if (!windowSceneProvider_)
        return;
    if (windowSceneHookActive_)
    {
        windowSceneProvider_->stopEventMonitoring();
        windowSceneHookActive_ = false;
    }
    windowSceneProvider_.reset();
}

void WindowsAppHost::triggerAsyncUpdateCheck(bool fromConsoleUi)
{
    if (!controllerWindow_)
        return;
    (void)updateCoordinator_.StartCheck(
        controllerWindow_, kMsgUpdateResult, fromConsoleUi);
    themeConsole_.NotifyUpdateChecking();
}

void WindowsAppHost::setModalSnowTimer(bool &slot, bool active) noexcept
{
    if (slot == active)
        return;
    slot = active;
    if (!controllerWindow_)
        return;
    if (active)
    {
        if (modalSnowTimerRefs_++ == 0U)
            SetTimer(controllerWindow_, kTimerSnow, 16, nullptr);
    }
    else if (modalSnowTimerRefs_ > 0U && --modalSnowTimerRefs_ == 0U)
    {
        KillTimer(controllerWindow_, kTimerSnow);
    }
}

}  // namespace yuki::windows
