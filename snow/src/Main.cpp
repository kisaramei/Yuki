// Main.cpp : 定义应用程序的入口点。

#include "framework.h"
#include "snow.h"
#include "WindowUtils.h"
#include "D2DParticleRenderer.h"
#include "DisplayRegistry.h"
#include "LegacySceneAdapter.h"
#include "yuki/config/SnowConfig.h"
#include "yuki/scene/SceneTracker.h"
#include "yuki/simulation/FixedStepScheduler.h"
#include "yuki/simulation/SnowSimulation.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>

#include <algorithm>
#include <chrono>
#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <cwchar>
#include <limits>
#include <memory>
#include <random>
#include <string>
#include <vector>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "comctl32.lib")
// shell32.lib 通常是默认链接的，如果报错请加上 #pragma comment(lib,
// "shell32.lib")

// --- 托盘图标相关的定义 ---
#define WM_TRAYICON      (WM_USER + 1)  // 自定义消息 ID
#define ID_TRAY_ICON     1001           // 图标 ID
#define IDM_TRAY_EXIT    1002           // 菜单：退出
#define IDT_TIMER_SNOW   1004           // 雪花刷新定时器
#define IDT_TIMER_DISPLAY_RETRY 1005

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
std::vector<Obstacle> g_Obstacles;
NOTIFYICONDATA g_nid = {};  // --- 露露叶新增：托盘图标数据结构 ---

struct OverlayWindow
{
    yuki::DisplayId                         displayId;
    HWND                                    window = nullptr;
    yuki::windows::D2DParticleRenderer      renderer;
};

yuki::windows::DisplayRegistry              g_displayRegistry;
std::vector<std::unique_ptr<OverlayWindow>> g_overlays;
HWND                                         g_controllerWindow = nullptr;
yuki::windows::D2DParticleRendererStats      g_retiredRendererStats;

struct AppOptions
{
    bool          hasRandomSeed = false;
    std::uint32_t randomSeed    = 0;
    std::uint32_t soakSeconds   = 0;
    bool          showM3DebugOverlay = false;

    bool IsM1Soak() const { return soakSeconds > 0; }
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

AppOptions     g_appOptions;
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
UINT           g_displayRefreshRetryDelayMs = 250;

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
void    DestroyAllOverlays();
bool    OverlayTopologyIsExact();

constexpr wchar_t kOverlayWindowClass[] = L"YukiDisplayOverlayClass";
constexpr UINT WM_REFRESH_DISPLAYS = WM_APP + 42;

// 全局设置状态
HWND  g_hSettingsDlg            = nullptr;  // 记录设置窗口是不是开着
int   g_snowCount               = 1000;     // 记住当前的雪量
float g_snowSpeed               = 1.0f;     // 记住当前的速度
float g_snowWind                = 0.0f;     // 记住当前的风力
bool  g_bEnableMouseInteraction = false;    // 交互功能开关，默认关闭

namespace
{
constexpr std::uint64_t kMaximumLogBytes = 1024 * 1024;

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
        overlay->renderer.DiscardDeviceResources();
}

void DiscardAllGraphicsResources()
{
    DestroyAllOverlays();
}

HRESULT RenderOverlays()
{
    HRESULT firstFailure = S_OK;
    for (const auto &overlay : g_overlays)
    {
        yuki::RenderFrame frame =
            g_simulation.buildRenderFrame(overlay->displayId);
        frame.showDisplayDebugOverlay = g_appOptions.showM3DebugOverlay;
        const HRESULT result = overlay->renderer.Render(overlay->window, frame);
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

void DestroyAllOverlays()
{
    for (auto &overlay : g_overlays)
    {
        overlay->renderer.DiscardAllResources();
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
    g_snowConfig.flakeCount = static_cast<std::uint32_t>(g_snowCount);
    g_snowConfig.fallSpeedScale = g_snowSpeed;
    g_snowConfig.windStrength = g_snowWind;
    g_snowConfig.pointerInteractionEnabled = g_bEnableMouseInteraction;
    g_simulation.setConfig(g_snowConfig);
    if (!g_snowConfig.pointerInteractionEnabled ||
        g_snowConfig.flakeCount == 0)
    {
        // Movement sampled while input has no consumer must not be replayed
        // after interaction or particles are enabled again.
        g_sceneTracker.consumePointerMovement();
    }
}

void ReconcileCurrentDesktop()
{
    std::vector<HWND> overlayWindows;
    overlayWindows.reserve(g_overlays.size());
    for (const auto &overlay : g_overlays)
        overlayWindows.push_back(overlay->window);
    g_Obstacles = WindowUtils::GetObstacles(overlayWindows);

    POINT pointer = {};
    const bool pointerValid = GetCursorPos(&pointer) != FALSE;
    const auto now = SteadyClock::now();
    const std::int64_t timestamp =
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            now.time_since_epoch()).count();
    g_trackedScene = g_sceneTracker.reconcile(g_sceneAdapter.BuildSnapshot(
        g_displayRegistry, g_Obstacles, pointer, pointerValid, timestamp));
    g_simulation.reconcileDisplayTopology(g_trackedScene);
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
INT_PTR CALLBACK Settings(HWND hDlg, UINT message, WPARAM wParam, LPARAM lParam)
{
    UNREFERENCED_PARAMETER(lParam);
    switch (message)
    {
    case WM_INITDIALOG: {
        // === 1. 窗口居中逻辑 (再也不用忍受左上角了) ===
        RECT rcOwner = {};
        RECT rcDlg   = {};
        if (GetWindowRect(GetDesktopWindow(), &rcOwner) &&
            GetWindowRect(hDlg, &rcDlg))
        {
            const int dlgW    = rcDlg.right - rcDlg.left;
            const int dlgH    = rcDlg.bottom - rcDlg.top;
            const int screenW = rcOwner.right - rcOwner.left;
            const int screenH = rcOwner.bottom - rcOwner.top;
            const int x       = (screenW - dlgW) / 2;
            const int y       = (screenH - dlgH) / 2;
            SetWindowPos(hDlg, HWND_TOP, x, y, 0, 0, SWP_NOSIZE);
        }
        else
        {
            LogMessage(L"WARNING: settings window centering failed error=%lu",
                       GetLastError());
        }

        // === 2. 初始化滑块范围 (更合理的范围) ===

        // [雪量] 范围 0 ~ 20。每格代表 100 片。最大 2000 片。
        SendDlgItemMessage(
            hDlg, IDC_SLIDER_COUNT, TBM_SETRANGE, TRUE, MAKELPARAM(0, 20));

        // [速度] 范围 1 ~ 30。代表 0.1x ~ 3.0x。之前是 50 太快了。
        SendDlgItemMessage(
            hDlg, IDC_SLIDER_SPEED, TBM_SETRANGE, TRUE, MAKELPARAM(1, 30));

        // [风力] 范围 0 ~ 40。中间是 20。代表 -2.0 ~ +2.0。之前是 -5~+5
        // 太大了。
        SendDlgItemMessage(
            hDlg, IDC_SLIDER_WIND, TBM_SETRANGE, TRUE, MAKELPARAM(0, 40));

        // === 3. 回显当前数据 (注意数学转换) ===

        // 全局变量是 500，滑块位置应该是 500 / 100 = 5
        SendDlgItemMessage(
            hDlg, IDC_SLIDER_COUNT, TBM_SETPOS, TRUE, g_snowCount / 100);

        // 速度: 1.0 -> 10
        SendDlgItemMessage(
            hDlg, IDC_SLIDER_SPEED, TBM_SETPOS, TRUE, (int)(g_snowSpeed * 10));

        // 风力: 0.0 -> 20 (20是中间点)
        SendDlgItemMessage(hDlg,
                           IDC_SLIDER_WIND,
                           TBM_SETPOS,
                           TRUE,
                           (int)(g_snowWind * 10 + 20));

        // 回显鼠标交互开关状态
        CheckDlgButton(hDlg,
                       IDC_CHECK_MOUSE,
                       g_bEnableMouseInteraction ? BST_CHECKED : BST_UNCHECKED);

        // === 4. 更新文字显示 ===
        wchar_t buf[32];
        wsprintf(buf, L"%d", g_snowCount);  // 显示实际数量
        SetDlgItemText(hDlg, IDC_LABEL_COUNT, buf);

        swprintf_s(buf, L"%.1f x", g_snowSpeed);
        SetDlgItemText(hDlg, IDC_LABEL_SPEED, buf);

        swprintf_s(buf, L"%.1f", g_snowWind);
        SetDlgItemText(hDlg, IDC_LABEL_WIND, buf);

        return (INT_PTR)TRUE;
    }

    case WM_HSCROLL:  // 拖动滑块时
    {
        // 获取控件的“刻度值”
        int countPos = static_cast<int>(
            SendDlgItemMessage(hDlg, IDC_SLIDER_COUNT, TBM_GETPOS, 0, 0));
        int speedPos = static_cast<int>(
            SendDlgItemMessage(hDlg, IDC_SLIDER_SPEED, TBM_GETPOS, 0, 0));
        int windPos = static_cast<int>(
            SendDlgItemMessage(hDlg, IDC_SLIDER_WIND, TBM_GETPOS, 0, 0));

        // === 数学转换 (刻度 -> 实际值) ===
        int   realCount = countPos * 100;          // 1格 = 100片
        float realSpeed = speedPos / 10.0f;        // 10 = 1.0x
        float realWind  = (windPos - 20) / 10.0f;  // 20 = 0.0, 40 = 2.0

        // === 更新 UI 文字 ===
        wchar_t buf[32];
        wsprintf(buf, L"%d", realCount);
        SetDlgItemText(hDlg, IDC_LABEL_COUNT, buf);

        swprintf_s(buf, L"%.1f x", realSpeed);
        SetDlgItemText(hDlg, IDC_LABEL_SPEED, buf);

        swprintf_s(buf, L"%.1f", realWind);
        SetDlgItemText(hDlg, IDC_LABEL_WIND, buf);

        // 实时预览解注这里：
        // To enable live preview, assign these values to g_snowConfig and call
        // g_simulation.setConfig(g_snowConfig).

        return (INT_PTR)TRUE;
    }

    case WM_COMMAND: {
        if (LOWORD(wParam) == IDC_BTN_RESET)
        {
            // 1. 恢复默认全局变量
            g_snowCount               = 1000;
            g_snowSpeed               = 1.0f;
            g_snowWind                = 0.0f;
            g_bEnableMouseInteraction = false;

            // 2. 立即应用到引擎 (所见即所得)
            ApplySnowConfig();

            // 3. 刷新界面控件位置 (让滑块跳回去)
            SendDlgItemMessage(hDlg,
                               IDC_SLIDER_COUNT,
                               TBM_SETPOS,
                               TRUE,
                               g_snowCount / 100);  // 500 -> 5
            SendDlgItemMessage(hDlg,
                               IDC_SLIDER_SPEED,
                               TBM_SETPOS,
                               TRUE,
                               (int)(g_snowSpeed * 10));  // 1.0 -> 10
            SendDlgItemMessage(hDlg,
                               IDC_SLIDER_WIND,
                               TBM_SETPOS,
                               TRUE,
                               (int)(g_snowWind * 10 + 20));  // 0.0 -> 20

            CheckDlgButton(hDlg, IDC_CHECK_MOUSE, BST_UNCHECKED);

            // 4. 刷新界面文字
            wchar_t buf[32];

            wsprintf(buf, L"%d", g_snowCount);
            SetDlgItemText(hDlg, IDC_LABEL_COUNT, buf);

            swprintf_s(buf, L"%.1f x", g_snowSpeed);
            SetDlgItemText(hDlg, IDC_LABEL_SPEED, buf);

            swprintf_s(buf, L"%.1f", g_snowWind);
            SetDlgItemText(hDlg, IDC_LABEL_WIND, buf);

            return (INT_PTR)TRUE;
        }
        else if (LOWORD(wParam) == IDOK)
        {
            // === 点击确定：计算并应用 ===
            int countPos = static_cast<int>(
                SendDlgItemMessage(hDlg, IDC_SLIDER_COUNT, TBM_GETPOS, 0, 0));
            int speedPos = static_cast<int>(
                SendDlgItemMessage(hDlg, IDC_SLIDER_SPEED, TBM_GETPOS, 0, 0));
            int windPos = static_cast<int>(
                SendDlgItemMessage(hDlg, IDC_SLIDER_WIND, TBM_GETPOS, 0, 0));

            // 1. 转换回实际参数
            int   realCount = countPos * 100;
            float realSpeed = speedPos / 10.0f;
            float realWind  = (windPos - 20) / 10.0f;

            // 2. 存入全局变量
            g_snowCount = realCount;
            g_snowSpeed = realSpeed;
            g_snowWind  = realWind;

            // 保存复选框状态
            if (IsDlgButtonChecked(hDlg, IDC_CHECK_MOUSE) == BST_CHECKED)
            {
                g_bEnableMouseInteraction = true;
            }
            else
            {
                g_bEnableMouseInteraction = false;
            }

            // 3. 应用到引擎
            ApplySnowConfig();

            return (INT_PTR)TRUE;
        }
        else if (LOWORD(wParam) == IDCANCEL)
        {
            DestroyWindow(hDlg);
            g_hSettingsDlg = nullptr;
            return (INT_PTR)TRUE;
        }
        break;
    }

    case WM_NCDESTROY:
        if (g_hSettingsDlg == hDlg)
            g_hSettingsDlg = nullptr;
        break;
    }
    return (INT_PTR)FALSE;
}

// 托盘图标管理函数
void InitNotifyIcon(HWND hWnd)
{
    g_nid.cbSize = sizeof(NOTIFYICONDATA);
    g_nid.hWnd   = hWnd;
    g_nid.uID    = ID_TRAY_ICON;
    // NIF_MESSAGE: 允许发送消息, NIF_ICON: 显示图标, NIF_TIP: 显示提示文字
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage =
        WM_TRAYICON;  // 当用户点击图标时，发送这个消息给 WndProc

    // 加载图标：优先尝试加载应用图标，如果没有就用系统默认图标
    g_nid.hIcon = LoadIcon(hInst, MAKEINTRESOURCE(IDI_SNOW));
    if (!g_nid.hIcon)
        g_nid.hIcon = LoadIcon(NULL, IDI_APPLICATION);

    // 鼠标悬停时的提示文字
    wcscpy_s(g_nid.szTip, L"Desktop Snow (右键菜单)");

    Shell_NotifyIcon(NIM_ADD, &g_nid);
}

void DeleteNotifyIcon() { Shell_NotifyIcon(NIM_DELETE, &g_nid); }

void CleanupWindowResources(HWND hWnd)
{
    KillTimer(hWnd, IDT_TIMER_SNOW);
    KillTimer(hWnd, IDT_TIMER_DISPLAY_RETRY);
    if (g_hSettingsDlg && IsWindow(g_hSettingsDlg))
        DestroyWindow(g_hSettingsDlg);
    DeleteNotifyIcon();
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

    UNREFERENCED_PARAMETER(hPrevInstance);
    UNREFERENCED_PARAMETER(lpCmdLine);

    InitializeLogging();
    if (!ParseOptions())
    {
        LogMessage(L"ERROR: invalid command line; supported options are "
                   L"--seed <uint32>, --m1-soak-seconds <seconds>, and "
                   L"--m3-debug-overlay");
        ShutdownLogging();
        return 1;
    }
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
    LogMessage(L"session_start configuration=%ls soak_seconds=%u log=%ls",
               configuration,
               g_appOptions.soakSeconds,
               g_logPath.empty() ? L"debug-output-only" : g_logPath.c_str());

    INITCOMMONCONTROLSEX icex = {};
    icex.dwSize = sizeof(INITCOMMONCONTROLSEX);
    icex.dwICC  = ICC_WIN95_CLASSES;  // 启用滑块等控件
    if (!InitCommonControlsEx(&icex))
        LogMessage(L"WARNING: InitCommonControlsEx failed error=%lu", GetLastError());

    LoadStringW(hInstance, IDS_APP_TITLE, szTitle, MAX_LOADSTRING);
    // 强制使用硬编码的类名，确保和 WindowUtils 匹配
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
        g_Obstacles,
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
    g_fixedStepScheduler.reset();
    g_previousFrameTime = initialTime;
    g_hasPreviousFrameTime = true;
    const yuki::SimulationStats initialStats = g_simulation.stats();
    LogMessage(L"engine_initialized seed=%u particles=%zu displays=%zu",
               initialStats.seed,
               initialStats.particleCount,
               g_displayRegistry.records().size());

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

    while ((getMessageResult = GetMessage(&msg, nullptr, 0, 0)) > 0)
    {
        // 如果消息是发给非模态对话框的，就让对话框自己处理
        // 否则才分发给主窗口
        if (!g_hSettingsDlg || !IsDialogMessage(g_hSettingsDlg, &msg))
        {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
    }

    if (getMessageResult == -1)
    {
        const DWORD error = GetLastError();
        LogMessage(L"ERROR: GetMessageW failed error=%lu", error);
        g_exitCode = 4;

        // GetMessage 失败不会产生 WM_DESTROY；显式销毁主窗口以复用正常的
        // timer、设置窗口和托盘清理路径。销毁本身失败时仍执行同一清理。
        if (!IsWindow(g_nid.hWnd) || !DestroyWindow(g_nid.hWnd))
            CleanupWindowResources(g_nid.hWnd);
    }

    DiscardAllGraphicsResources();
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
        g_overlays.empty();
    const bool systemResourcesStable =
        !g_appOptions.IsM1Soak() ||
        (g_systemResourceBaselineCaptured &&
         g_systemResourceFinalCaptured && g_systemResourcesStable);

    if (g_appOptions.IsM1Soak())
    {
        if ((!g_soakCompleted || g_failureSeen) && g_exitCode == 0)
            g_exitCode = 2;
        if (!resourcesBalanced && g_exitCode == 0)
            g_exitCode = 3;
        if (!systemResourcesStable && g_exitCode == 0)
            g_exitCode = 7;
    }
    LogMessage(
        L"session_end result=%d failure_seen=%u factory_create=%llu "
        L"factory_release=%llu target_create=%llu "
        L"target_release=%llu bitmap_create=%llu bitmap_release=%llu "
        L"overlay_create=%llu overlay_destroy=%llu "
        L"active_gdi=%lu/%lu active_user=%lu/%lu active_handles=%lu/%lu "
        L"shutdown_gdi=%lu shutdown_user=%lu shutdown_handles=%lu "
        L"shutdown_handles_captured=%u resources_balanced=%u system_stable=%u",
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
        systemResourcesStable ? 1u : 0u);

    if (g_appOptions.IsM1Soak())
    {
        const bool resultLogged =
            LogMessage(L"M1_SOAK_RESULT status=%ls exit_code=%d completed=%u "
                       L"invalid=%zu resources_balanced=%u frames=%llu "
                       L"max_gap_ms=%llu cycles=%zu resets=%zu system_stable=%u "
                       L"log_write_failed=%u",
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
                       g_logWriteFailed ? 1u : 0u);
        if (!resultLogged)
        {
            wchar_t fallback[512] = {};
            _snwprintf_s(
                fallback,
                ARRAYSIZE(fallback),
                _TRUNCATE,
                L"M1_SOAK_RESULT status=FAIL exit_code=%d completed=%u "
                L"invalid=%zu resources_balanced=%u frames=%llu "
                L"max_gap_ms=%llu cycles=%zu resets=%zu system_stable=0 "
                L"log_write_failed=1\r\n",
                g_exitCode,
                g_soakCompleted ? 1u : 0u,
                finalStats.invalidParticleCount,
                resourcesBalanced ? 1u : 0u,
                static_cast<unsigned long long>(g_totalFrameCount),
                static_cast<unsigned long long>(g_largestTickGapMs),
                g_cycleIndex,
                g_forcedResourceResetCount);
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
    if (!result.succeeded)
    {
        LogMessage(L"WARNING: display enumeration failed error=%lu", result.error);
        g_displayRefreshRetryPending = hadLastKnownGood;
        return hadLastKnownGood;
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
        restored = restored && hadLastKnownGood && OverlayTopologyIsExact();
        LogMessage(restored
                       ? L"WARNING: display topology transaction rolled back"
                       : L"ERROR: display topology rollback could not restore last-known-good state");
        g_displayRefreshRetryPending = restored;
        return restored;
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
                    WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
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
                DwmExtendFrameIntoClientArea(overlay->window, &margins);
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
            LogMessage(L"overlay_ready display=%llu rect=(%ld,%ld)-(%ld,%ld) dpi=%u",
                       static_cast<unsigned long long>(display.id.value),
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
                LogMessage(L"overlay_ready display=%llu rect=(%ld,%ld)-(%ld,%ld) dpi=%u",
                           static_cast<unsigned long long>(display.id.value),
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
    g_displayRefreshRetryPending = false;
    g_displayRefreshRetryDelayMs = 250;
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
    if (!RefreshDisplayOverlays(true))
    {
        DestroyWindow(hWnd);
        SetLastError(ERROR_INVALID_DATA);
        return FALSE;
    }

    // --- 预热障碍物 ---
    std::vector<HWND> overlayWindows;
    overlayWindows.reserve(g_overlays.size());
    for (const auto &overlay : g_overlays)
        overlayWindows.push_back(overlay->window);
    g_Obstacles = WindowUtils::GetObstacles(overlayWindows);

    // --- 露露叶新增：创建托盘图标 ---
    InitNotifyIcon(hWnd);

    return TRUE;
}

LRESULT CALLBACK WndProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    static ULONGLONG lastObstacleUpdate = 0;
    static ULONGLONG lastCursorErrorLog = 0;
    static ULONGLONG lastRenderErrorLog = 0;
    static unsigned  consecutiveRenderFailures = 0;

    switch (message)
    {
    case WM_DISPLAYCHANGE:
    case WM_SETTINGCHANGE:
        PostMessageW(hWnd, WM_REFRESH_DISPLAYS, 0, 0);
        break;

    case WM_REFRESH_DISPLAYS:
        if (!RefreshDisplayOverlays(false))
        {
            LogMessage(L"ERROR: display topology refresh is unusable; terminating");
            g_failureSeen = true;
            if (g_exitCode == 0)
                g_exitCode = g_appOptions.IsM1Soak() ? 2 : 8;
            DestroyWindow(hWnd);
        }
        else
        {
            if (g_displayRefreshRetryPending)
            {
                if (!SetTimer(hWnd,
                              IDT_TIMER_DISPLAY_RETRY,
                              g_displayRefreshRetryDelayMs,
                              nullptr))
                {
                    LogMessage(L"ERROR: display topology retry timer failed error=%lu",
                               GetLastError());
                    g_failureSeen = true;
                    if (g_exitCode == 0)
                        g_exitCode = g_appOptions.IsM1Soak() ? 2 : 8;
                    DestroyWindow(hWnd);
                    break;
                }
                g_displayRefreshRetryDelayMs =
                    std::min<UINT>(g_displayRefreshRetryDelayMs * 2, 2000);
            }
            else
            {
                KillTimer(hWnd, IDT_TIMER_DISPLAY_RETRY);
            }
            ReconcileCurrentDesktop();
        }
        break;

    case WM_CREATE:
        if (!SetTimer(hWnd, IDT_TIMER_SNOW, 33, nullptr))
        {
            LogMessage(L"ERROR: SetTimer failed error=%lu", GetLastError());
            return -1;
        }

        // 正常启动保持原有首次弹出设置窗口的行为；自动 soak 不打扰桌面。
        if (!g_appOptions.IsM1Soak())
            PostMessage(hWnd, WM_COMMAND, IDM_TRAY_SETTING, 0);
        break;

    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE)
            DestroyWindow(hWnd);
        break;

        // --- 露露叶新增：心脏跳动逻辑 ---
    case WM_TIMER:
        if (wParam == IDT_TIMER_DISPLAY_RETRY)
        {
            KillTimer(hWnd, IDT_TIMER_DISPLAY_RETRY);
            PostMessageW(hWnd, WM_REFRESH_DISPLAYS, 0, 0);
            break;
        }
        if (wParam == IDT_TIMER_SNOW)
        {
            LARGE_INTEGER workStart = {};
            QueryPerformanceCounter(&workStart);
            const SteadyClock::time_point frameTime = SteadyClock::now();

            const ULONGLONG tick = GetTickCount64();
            if (tick - lastObstacleUpdate > 500)
            {
                std::vector<HWND> overlayWindows;
                overlayWindows.reserve(g_overlays.size());
                for (const auto &overlay : g_overlays)
                    overlayWindows.push_back(overlay->window);
                g_Obstacles = WindowUtils::GetObstacles(overlayWindows);
                lastObstacleUpdate = tick;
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
                GetCursorPos(&mousePosition) != FALSE;
            const DWORD pointerSampleError =
                pointerSampleValid ? ERROR_SUCCESS : GetLastError();
            if (!pointerSampleValid)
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
                                             g_Obstacles,
                                             mousePosition,
                                             pointerSampleValid,
                                             timestampNanoseconds);
            g_trackedScene = g_sceneTracker.reconcile(snapshot);
            if (!g_snowConfig.pointerInteractionEnabled ||
                g_snowConfig.flakeCount == 0)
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
            for (std::uint32_t step = 0; step < fixedStepPlan.steps; ++step)
                g_simulation.step(g_trackedScene);
            if (fixedStepPlan.steps > 0)
                g_sceneTracker.consumePointerMovement();

            const HRESULT renderResult = RenderOverlays();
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

                // Direct2D and the graphics stack initialize process handles
                // lazily on their first successful frames. Capture the soak
                // baseline only after that warm-up, so shutdown is compared
                // with the same initialized runtime rather than startup.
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
                const bool finalCountMatches =
                    finalCycleStats.particleCount ==
                    static_cast<std::size_t>(g_expectedSoakParticleCount);
                const bool finalRenderHealthy =
                    SUCCEEDED(renderResult) && consecutiveRenderFailures == 0 &&
                    AllOverlayResourcesActive() &&
                    !g_resourceResetPending &&
                    !g_displayRefreshRetryPending;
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
                if (finalCycleStats.invalidParticleCount != 0 ||
                    !finalCountMatches || !finalRenderHealthy ||
                    !coverageComplete || !g_systemResourcesStable)
                    g_failureSeen = true;
                g_soakCompleted = true;
                g_exitCode = g_failureSeen ? 2 : 0;
                LogMessage(L"m1_soak_complete elapsed_ms=%llu invalid=%zu "
                           L"expected=%d actual=%zu render_healthy=%u "
                           L"frames=%llu cycles=%zu/%zu resets=%zu/%zu "
                           L"max_gap_ms=%llu coverage=%u topology_retry_pending=%u "
                           L"system_stable=%u "
                           L"active_gdi=%lu/%lu active_user=%lu/%lu "
                           L"active_handles=%lu/%lu status=%ls",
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
                           g_systemResourcesStable ? 1u : 0u,
                           g_initialGdiObjects,
                           g_finalActiveGdiObjects,
                           g_initialUserObjects,
                           g_finalActiveUserObjects,
                           g_initialProcessHandles,
                           g_finalActiveProcessHandles,
                           g_failureSeen ? L"FAIL" : L"PASS");
                DestroyWindow(hWnd);
            }
        }
        break;

    // --- 露露叶新增：处理托盘消息 ---
    case WM_TRAYICON:
        // lParam 包含了具体的鼠标事件 (如 WM_RBUTTONUP, WM_LBUTTONDBLCLK)
        if (lParam == WM_RBUTTONUP)
        {
            // 获取鼠标位置
            POINT pt = {};
            if (!GetCursorPos(&pt))
                LogMessage(L"WARNING: tray GetCursorPos failed error=%lu",
                           GetLastError());

            // 创建弹出菜单 (Popup Menu)
            HMENU hMenu = CreatePopupMenu();

            // 添加菜单项 (这里我们手动添加，不用资源文件，更灵活)
            // 参数: 菜单句柄, 标志位, 命令ID, 显示的文本
            AppendMenu(hMenu, MF_STRING, IDM_TRAY_SETTING, L"设置 (Settings)");
            AppendMenu(hMenu, MF_SEPARATOR, 0, nullptr);  // 分隔线
            AppendMenu(hMenu, MF_STRING, IDM_TRAY_EXIT, L"退出 (Exit)");

            // 这是一个 Win32 的怪癖：弹出菜单前必须把窗口设为前台，
            // 否则点击菜单外的地方，菜单不会自动消失。
            SetForegroundWindow(hWnd);

            // 在鼠标位置显示菜单
            TrackPopupMenu(hMenu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hWnd, NULL);

            // 用完销毁
            DestroyMenu(hMenu);
        }
        break;

    case WM_COMMAND: {
        int wmId = LOWORD(wParam);
        switch (wmId)
        {
        // 处理托盘菜单的点击
        case IDM_TRAY_EXIT:
            DestroyWindow(hWnd);  // 触发 WM_DESTROY
            break;
        case IDM_TRAY_SETTING:
            /*MessageBox(hWnd,
                       L"设置功能即将在下一个版本上线！\n请等待女仆酱的更新~",
                       L"提示",
                       MB_OK | MB_ICONINFORMATION);*/
            // 如果窗口还没创建，就创建它
            if (!g_hSettingsDlg)
            {
                g_hSettingsDlg = CreateDialog(
                    hInst, MAKEINTRESOURCE(IDD_SETTINGS), hWnd, Settings);
                ShowWindow(g_hSettingsDlg, SW_SHOW);
            }
            else
            {
                // 如果已经创建了（可能被最小化或挡住了），就把它带到前台
                SetForegroundWindow(g_hSettingsDlg);
            }
            break;

        case IDM_ABOUT:
            DialogBox(hInst, MAKEINTRESOURCE(IDD_ABOUTBOX), hWnd, About);
            break;
        case IDM_EXIT:
            DestroyWindow(hWnd);
            break;
        default:
            return DefWindowProc(hWnd, message, wParam, lParam);
        }
    }
    break;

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
            PostMessageW(g_controllerWindow, WM_REFRESH_DISPLAYS, 0, 0);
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
