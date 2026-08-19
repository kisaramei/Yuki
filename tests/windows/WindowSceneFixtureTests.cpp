#include "WindowSceneProvider.h"
#include "LegacySceneAdapter.h"

#include "yuki/scene/WindowScene.h"

#include <windows.h>
#include <dwmapi.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace
{

using yuki::GeometryAccuracy;
using yuki::Rect;
using yuki::SceneUnit;
using yuki::WindowId;
using yuki::WindowRole;
using yuki::windows::NativeDisplayRecord;
using yuki::windows::NativeWindowSceneInput;
using yuki::windows::NativeWindowToken;
using yuki::windows::WindowSceneCapture;
using yuki::windows::WindowSceneProvider;

constexpr wchar_t kFixtureClassName[] =
    L"YukiM4WindowSceneChildFixture";
constexpr UINT kCreateFixtureWindowMessage = WM_APP + 41U;
constexpr std::size_t kInitialWindowCount = 100U;
constexpr std::size_t kPerformanceSamples = 30U;

int g_checks = 0;
int g_failures = 0;

void Expect(bool condition, std::string_view description)
{
    ++g_checks;
    if (!condition)
    {
        ++g_failures;
        std::cerr << "FAIL: " << description << '\n';
    }
}

struct ChildState
{
    HINSTANCE instance = nullptr;
    std::wstring titlePrefix;
    std::vector<HWND> windows;
    std::uint32_t nextIndex = 0;
    bool initializationComplete = false;
};

[[nodiscard]] HWND CreateChildFixtureWindow(ChildState &state);

LRESULT CALLBACK ChildFixtureWindowProc(HWND window,
                                        UINT message,
                                        WPARAM wordParameter,
                                        LPARAM longParameter)
{
    ChildState *state = reinterpret_cast<ChildState *>(
        GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE)
    {
        const auto *create = reinterpret_cast<const CREATESTRUCTW *>(
            longParameter);
        state = static_cast<ChildState *>(create->lpCreateParams);
        SetLastError(ERROR_SUCCESS);
        const LONG_PTR previous = SetWindowLongPtrW(
            window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        if (previous == 0 && GetLastError() != ERROR_SUCCESS)
            return FALSE;
    }

    if (state != nullptr)
    {
        if (message == kCreateFixtureWindowMessage)
        {
            return reinterpret_cast<LRESULT>(
                CreateChildFixtureWindow(*state));
        }
        if (message == WM_CLOSE)
        {
            static_cast<void>(DestroyWindow(window));
            return 0;
        }
        if (message == WM_NCDESTROY)
        {
            const auto found = std::find(
                state->windows.begin(), state->windows.end(), window);
            if (found != state->windows.end())
                state->windows.erase(found);
            if (state->initializationComplete && state->windows.empty())
                PostQuitMessage(0);
        }
    }

    return DefWindowProcW(window, message, wordParameter, longParameter);
}

[[nodiscard]] HWND CreateChildFixtureWindow(ChildState &state)
{
    const std::uint32_t index = state.nextIndex++;
    const int virtualRight = GetSystemMetrics(SM_XVIRTUALSCREEN) +
        GetSystemMetrics(SM_CXVIRTUALSCREEN);
    const int virtualTop = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int column = static_cast<int>(index % 10U);
    const int row = static_cast<int>((index / 10U) % 20U);
    const int x = virtualRight + 300 + column * 31;
    const int y = virtualTop + 80 + row * 27;
    const int width = 160 + static_cast<int>(index % 7U);
    const int height = 100 + static_cast<int>(index % 5U);
    const std::wstring title = state.titlePrefix + std::to_wstring(index);

    HWND window = CreateWindowExW(WS_EX_NOACTIVATE,
                                  kFixtureClassName,
                                  title.c_str(),
                                  WS_OVERLAPPEDWINDOW,
                                  x,
                                  y,
                                  width,
                                  height,
                                  nullptr,
                                  nullptr,
                                  state.instance,
                                  &state);
    if (window == nullptr)
        return nullptr;

    // Index zero is deliberately shaped so the real-HWND fixture also locks
    // the conservative COMPLEXREGION path. Every other window intentionally
    // does not call SetWindowRgn: GetWindowRgn returns ERROR for this ordinary
    // implicit rectangle, which must remain an application carrier.
    if (index == 0U)
    {
        HRGN region = CreateRectRgn(0, 0, width, height);
        HRGN hole = CreateRectRgn(width / 3,
                                  height / 3,
                                  (width * 2) / 3,
                                  (height * 2) / 3);
        if (region == nullptr || hole == nullptr ||
            CombineRgn(region, region, hole, RGN_DIFF) != COMPLEXREGION ||
            SetWindowRgn(window, region, FALSE) == FALSE)
        {
            if (region != nullptr)
                static_cast<void>(DeleteObject(region));
            if (hole != nullptr)
                static_cast<void>(DeleteObject(hole));
            static_cast<void>(DestroyWindow(window));
            return nullptr;
        }
        // A successful SetWindowRgn transfers region ownership to USER.
        static_cast<void>(DeleteObject(hole));
    }

    state.windows.push_back(window);
    ShowWindow(window, SW_SHOWNOACTIVATE);
    if (SetWindowPos(window,
                     HWND_TOP,
                     x,
                     y,
                     width,
                     height,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW) == FALSE)
    {
        static_cast<void>(DestroyWindow(window));
        return nullptr;
    }
    return window;
}

int RunChildProcess(std::uint64_t nonce, std::size_t windowCount)
{
    ChildState state;
    state.instance = GetModuleHandleW(nullptr);
    state.titlePrefix = L"YukiM4Fixture-" + std::to_wstring(nonce) + L"-";

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = static_cast<UINT>(sizeof(windowClass));
    windowClass.lpfnWndProc = &ChildFixtureWindowProc;
    windowClass.hInstance = state.instance;
    windowClass.lpszClassName = kFixtureClassName;
    if (RegisterClassExW(&windowClass) == 0)
        return 2;

    state.windows.reserve(windowCount + 1U);
    for (std::size_t index = 0; index < windowCount; ++index)
    {
        if (CreateChildFixtureWindow(state) == nullptr)
        {
            for (HWND window : state.windows)
                static_cast<void>(DestroyWindow(window));
            static_cast<void>(UnregisterClassW(kFixtureClassName,
                                               state.instance));
            return 3;
        }
    }
    state.initializationComplete = true;

    MSG message{};
    int getMessageResult = 0;
    while ((getMessageResult = GetMessageW(&message, nullptr, 0, 0)) > 0)
    {
        static_cast<void>(TranslateMessage(&message));
        static_cast<void>(DispatchMessageW(&message));
    }

    static_cast<void>(UnregisterClassW(kFixtureClassName, state.instance));
    return getMessageResult < 0 ? 4 : static_cast<int>(message.wParam);
}

struct FixtureWindow
{
    HWND handle = nullptr;
    std::uint32_t index = 0;
};

struct EnumerationContext
{
    DWORD processId = 0;
    std::wstring_view prefix;
    bool visibleOnly = false;
    std::vector<FixtureWindow> windows;
};

BOOL CALLBACK EnumerateFixtureWindow(HWND window, LPARAM parameter)
{
    auto &context = *reinterpret_cast<EnumerationContext *>(parameter);
    DWORD processId = 0;
    static_cast<void>(GetWindowThreadProcessId(window, &processId));
    if (processId != context.processId ||
        (context.visibleOnly && IsWindowVisible(window) == FALSE))
    {
        return TRUE;
    }

    std::array<wchar_t, 256> title{};
    const int titleLength = GetWindowTextW(
        window, title.data(), static_cast<int>(title.size()));
    if (titleLength <= 0)
        return TRUE;
    const std::wstring_view titleView(
        title.data(), static_cast<std::size_t>(titleLength));
    if (!titleView.starts_with(context.prefix))
        return TRUE;

    const std::wstring suffix(titleView.substr(context.prefix.size()));
    wchar_t *end = nullptr;
    const unsigned long parsed = std::wcstoul(suffix.c_str(), &end, 10);
    if (end == suffix.c_str() || *end != L'\0' ||
        parsed > (std::numeric_limits<std::uint32_t>::max)())
    {
        return TRUE;
    }
    context.windows.push_back(
        {window, static_cast<std::uint32_t>(parsed)});
    return TRUE;
}

[[nodiscard]] std::vector<FixtureWindow> FindFixtureWindows(
    DWORD processId,
    std::wstring_view prefix,
    bool visibleOnly)
{
    EnumerationContext context{processId, prefix, visibleOnly, {}};
    static_cast<void>(EnumWindows(
        &EnumerateFixtureWindow, reinterpret_cast<LPARAM>(&context)));
    std::sort(context.windows.begin(),
              context.windows.end(),
              [](const FixtureWindow &left, const FixtureWindow &right) {
                  return left.index < right.index;
              });
    return context.windows;
}

template <typename Predicate>
[[nodiscard]] bool WaitUntil(Predicate predicate,
                             DWORD timeoutMilliseconds)
{
    const ULONGLONG deadline = GetTickCount64() + timeoutMilliseconds;
    do
    {
        if (predicate())
            return true;
        Sleep(10);
    } while (GetTickCount64() < deadline);
    return predicate();
}

class ChildFixtureProcess
{
  public:
    ChildFixtureProcess() = default;
    ChildFixtureProcess(const ChildFixtureProcess &) = delete;
    ChildFixtureProcess &operator=(const ChildFixtureProcess &) = delete;

    ~ChildFixtureProcess()
    {
        stop();
    }

    [[nodiscard]] bool start(std::size_t windowCount)
    {
        std::array<wchar_t, 32768> executablePath{};
        const DWORD pathLength = GetModuleFileNameW(
            nullptr,
            executablePath.data(),
            static_cast<DWORD>(executablePath.size()));
        if (pathLength == 0 || pathLength >= executablePath.size())
            return false;

        nonce_ = (static_cast<std::uint64_t>(GetCurrentProcessId()) << 32U) ^
            GetTickCount64();
        prefix_ = L"YukiM4Fixture-" + std::to_wstring(nonce_) + L"-";
        std::wstring command = L"\"";
        command.append(executablePath.data(), pathLength);
        command += L"\" --fixture-child ";
        command += std::to_wstring(nonce_);
        command += L" ";
        command += std::to_wstring(windowCount);

        STARTUPINFOW startup{};
        startup.cb = static_cast<DWORD>(sizeof(startup));
        PROCESS_INFORMATION processInfo{};
        const BOOL created = CreateProcessW(nullptr,
                                            command.data(),
                                            nullptr,
                                            nullptr,
                                            FALSE,
                                            CREATE_NO_WINDOW,
                                            nullptr,
                                            nullptr,
                                            &startup,
                                            &processInfo);
        if (created == FALSE)
            return false;

        process_ = processInfo.hProcess;
        processId_ = processInfo.dwProcessId;
        static_cast<void>(CloseHandle(processInfo.hThread));
        return true;
    }

    void stop() noexcept
    {
        if (process_ == nullptr)
            return;

        for (const FixtureWindow &window :
             FindFixtureWindows(processId_, prefix_, false))
        {
            static_cast<void>(PostMessageW(window.handle, WM_CLOSE, 0, 0));
        }

        if (WaitForSingleObject(process_, 3000) != WAIT_OBJECT_0)
        {
            // This is an owned, purpose-built child. Forced cleanup prevents
            // a failed assertion from leaking one hundred hidden HWNDs.
            static_cast<void>(TerminateProcess(process_, 5));
            static_cast<void>(WaitForSingleObject(process_, 3000));
        }
        static_cast<void>(CloseHandle(process_));
        process_ = nullptr;
        processId_ = 0;
    }

    [[nodiscard]] DWORD processId() const noexcept
    {
        return processId_;
    }

    [[nodiscard]] const std::wstring &prefix() const noexcept
    {
        return prefix_;
    }

  private:
    HANDLE process_ = nullptr;
    DWORD processId_ = 0;
    std::uint64_t nonce_ = 0;
    std::wstring prefix_;
};

[[nodiscard]] bool QueryDwmBounds(HWND window, Rect &bounds) noexcept
{
    RECT native{};
    const HRESULT result = DwmGetWindowAttribute(
        window,
        DWMWA_EXTENDED_FRAME_BOUNDS,
        &native,
        static_cast<DWORD>(sizeof(native)));
    if (FAILED(result) || native.left >= native.right ||
        native.top >= native.bottom)
    {
        return false;
    }
    bounds = {static_cast<SceneUnit>(native.left),
              static_cast<SceneUnit>(native.top),
              static_cast<SceneUnit>(native.right),
              static_cast<SceneUnit>(native.bottom)};
    return true;
}

[[nodiscard]] bool BoundsNear(const Rect &left, const Rect &right) noexcept
{
    constexpr SceneUnit tolerance = 2.0F;
    return std::fabs(left.left - right.left) <= tolerance &&
        std::fabs(left.top - right.top) <= tolerance &&
        std::fabs(left.right - right.right) <= tolerance &&
        std::fabs(left.bottom - right.bottom) <= tolerance;
}

[[nodiscard]] const NativeWindowSceneInput *FindByBounds(
    const WindowSceneCapture &capture,
    const Rect &bounds) noexcept
{
    for (const NativeWindowSceneInput &window : capture.windows)
    {
        if (BoundsNear(window.desktopBoundsPixels, bounds))
            return &window;
    }
    return nullptr;
}

[[nodiscard]] bool ContainsId(const WindowSceneCapture &capture,
                              WindowId id) noexcept
{
    return std::any_of(
        capture.windows.begin(),
        capture.windows.end(),
        [id](const NativeWindowSceneInput &window) {
            return window.id == id;
        });
}

[[nodiscard]] FixtureWindow FindByIndex(
    const std::vector<FixtureWindow> &windows,
    std::uint32_t index) noexcept
{
    const auto found = std::find_if(
        windows.begin(),
        windows.end(),
        [index](const FixtureWindow &window) { return window.index == index; });
    return found == windows.end() ? FixtureWindow{} : *found;
}

[[nodiscard]] std::uint64_t Percentile(
    std::vector<std::uint64_t> samples,
    std::size_t percentile)
{
    std::sort(samples.begin(), samples.end());
    if (samples.empty())
        return 0;
    const std::size_t rank =
        (percentile * samples.size() + 99U) / 100U;
    return samples[std::max<std::size_t>(rank, 1U) - 1U];
}

void RunPerformanceReport(WindowSceneProvider &provider,
                          const std::vector<FixtureWindow> &fixtureWindows)
{
    Rect fixtureExtent{(std::numeric_limits<SceneUnit>::max)(),
                       (std::numeric_limits<SceneUnit>::max)(),
                       (std::numeric_limits<SceneUnit>::lowest)(),
                       (std::numeric_limits<SceneUnit>::lowest)()};
    std::size_t validBounds = 0;
    for (const FixtureWindow &window : fixtureWindows)
    {
        Rect bounds;
        if (!QueryDwmBounds(window.handle, bounds))
            continue;
        fixtureExtent.left = std::min(fixtureExtent.left, bounds.left);
        fixtureExtent.top = std::min(fixtureExtent.top, bounds.top);
        fixtureExtent.right = std::max(fixtureExtent.right, bounds.right);
        fixtureExtent.bottom = std::max(fixtureExtent.bottom, bounds.bottom);
        ++validBounds;
    }
    Expect(validBounds == kInitialWindowCount,
           "all 100 real HWNDs expose DWM bounds for performance fixture");
    if (validBounds != kInitialWindowCount)
        return;

    constexpr SceneUnit margin = 16.0F;
    const RECT fixtureMonitor{
        static_cast<LONG>(std::floor(fixtureExtent.left - margin)),
        static_cast<LONG>(std::floor(fixtureExtent.top - margin)),
        static_cast<LONG>(std::ceil(fixtureExtent.right + margin)),
        static_cast<LONG>(std::ceil(fixtureExtent.bottom + margin))};
    NativeDisplayRecord fixtureDisplay;
    fixtureDisplay.monitorRect = fixtureMonitor;
    fixtureDisplay.workRect = fixtureMonitor;
    fixtureDisplay.dpi = USER_DEFAULT_SCREEN_DPI;
    fixtureDisplay.scale = 1.0F;
    fixtureDisplay.logicalSize = {
        static_cast<SceneUnit>(fixtureMonitor.right - fixtureMonitor.left),
        static_cast<SceneUnit>(fixtureMonitor.bottom - fixtureMonitor.top)};
    fixtureDisplay.primary = true;
    fixtureDisplay.deviceName = L"YUKI_M4_PERF_DISPLAY";
    fixtureDisplay.stableKey = L"YUKI_M4_PERF_DISPLAY";
    yuki::windows::DisplayRegistry fixtureRegistry;
    [[maybe_unused]] const auto displayDiff =
        fixtureRegistry.reconcile({fixtureDisplay});
    Expect(fixtureRegistry.records().size() == 1U,
           "performance fixture reconciles one projection display");
    if (fixtureRegistry.records().size() != 1U)
        return;

    std::vector<std::uint64_t> samples;
    samples.reserve(kPerformanceSamples);
    std::size_t checksum = 0;
    for (std::size_t sample = 0; sample < kPerformanceSamples; ++sample)
    {
        const auto started = std::chrono::steady_clock::now();
        const WindowSceneCapture capture = provider.capture({});
        const auto scene = yuki::windows::BuildWindowSceneSnapshot(
            fixtureRegistry, capture);
        const auto stopped = std::chrono::steady_clock::now();
        samples.push_back(static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                stopped - started)
                .count()));
        checksum += capture.windows.size();
        if (!scene.displays.empty())
            checksum += scene.displays.front().fragments.size();
    }

    const std::uint64_t p95 = Percentile(samples, 95U);
    const std::uint64_t p99 = Percentile(samples, 99U);
    const std::uint64_t maximum = *std::max_element(samples.begin(),
                                                     samples.end());
    Expect(checksum != 0U,
           "capture and BuildWindowScene results remain observable");
#if defined(NDEBUG)
    Expect(p95 <= 4000U,
           "100-window capture plus BuildWindowScene p95 is at most 4000 us");
    Expect(p99 <= 8000U,
           "100-window capture plus BuildWindowScene p99 is at most 8000 us");
#endif
    std::cout << "M4 HWND fixture perf: windows=" << fixtureWindows.size()
              << " samples=" << samples.size()
              << " capture_build_p95_us=" << p95
              << " capture_build_p99_us=" << p99
              << " max_us=" << maximum
#if defined(NDEBUG)
              << " release_gate=enabled"
#else
              << " release_gate=report_only"
#endif
              << '\n';
}

void TestRealChildProcessFixture()
{
    ChildFixtureProcess child;
    Expect(child.start(kInitialWindowCount),
           "child-process HWND fixture starts without a visible console");
    if (child.processId() == 0)
        return;

    std::vector<FixtureWindow> windows;
    const bool ready = WaitUntil(
        [&]() {
            windows = FindFixtureWindows(
                child.processId(), child.prefix(), true);
            return windows.size() == kInitialWindowCount;
        },
        10000);
    Expect(ready, "child publishes 100 visible ordinary top-level HWNDs");
    if (!ready)
        return;

    const FixtureWindow rear = FindByIndex(windows, 98U);
    const FixtureWindow front = FindByIndex(windows, 99U);
    const FixtureWindow shaped = FindByIndex(windows, 0U);
    Expect(rear.handle != nullptr && front.handle != nullptr &&
               shaped.handle != nullptr,
           "functional fixture windows are addressable by stable titles");
    if (rear.handle == nullptr || front.handle == nullptr ||
        shaped.handle == nullptr)
        return;

    static_cast<void>(DwmFlush());
    Rect rearBounds;
    Rect frontBounds;
    Rect shapedBounds;
    Expect(QueryDwmBounds(rear.handle, rearBounds) &&
               QueryDwmBounds(front.handle, frontBounds) &&
               QueryDwmBounds(shaped.handle, shapedBounds),
           "real child HWNDs expose authoritative DWM frame bounds");

    WindowSceneProvider provider;
    const bool monitoringStarted = provider.startEventMonitoring(nullptr,
                                                                 nullptr);
    Expect(monitoringStarted && provider.eventMonitoringActive(),
           "fixture enables production WinEvent identity monitoring");
    if (!monitoringStarted)
        return;
    const WindowSceneCapture initial = provider.capture({});
    const NativeWindowSceneInput *rearInput = FindByBounds(initial,
                                                           rearBounds);
    const NativeWindowSceneInput *frontInput = FindByBounds(initial,
                                                            frontBounds);
    const NativeWindowSceneInput *shapedInput = FindByBounds(initial,
                                                             shapedBounds);
    Expect(initial.enumerationSucceeded,
           "real EnumWindows capture completes atomically");
    Expect(rearInput != nullptr && frontInput != nullptr &&
               shapedInput != nullptr,
           "provider captures child HWNDs through EnumWindows and DWM");
    if (rearInput == nullptr || frontInput == nullptr ||
        shapedInput == nullptr)
        return;

    const WindowId rearId = rearInput->id;
    const WindowId frontId = frontInput->id;
    Expect(frontInput->zOrder < rearInput->zOrder,
           "EnumWindows capture preserves child front-to-back Z order");
    Expect(frontInput->role == WindowRole::application &&
               rearInput->role == WindowRole::application &&
               frontInput->canCarrySnow && rearInput->canCarrySnow &&
               frontInput->participatesInWindowMode &&
               rearInput->participatesInWindowMode,
           "cross-process windows without SetWindowRgn remain application carriers");
    Expect(shapedInput->role == WindowRole::application &&
               !shapedInput->canCarrySnow &&
               !shapedInput->participatesInWindowMode,
           "a real COMPLEXREGION window remains a conservative non-carrier");

    NativeDisplayRecord carrierDisplay;
    carrierDisplay.monitorRect = {
        static_cast<LONG>(std::floor(frontBounds.left - 4.0F)),
        static_cast<LONG>(std::floor(frontBounds.top - 4.0F)),
        static_cast<LONG>(std::ceil(frontBounds.right + 4.0F)),
        static_cast<LONG>(std::ceil(frontBounds.bottom + 4.0F))};
    carrierDisplay.workRect = carrierDisplay.monitorRect;
    carrierDisplay.dpi = USER_DEFAULT_SCREEN_DPI;
    carrierDisplay.scale = 1.0F;
    carrierDisplay.logicalSize = {
        static_cast<SceneUnit>(carrierDisplay.monitorRect.right -
                               carrierDisplay.monitorRect.left),
        static_cast<SceneUnit>(carrierDisplay.monitorRect.bottom -
                               carrierDisplay.monitorRect.top)};
    carrierDisplay.primary = true;
    carrierDisplay.deviceName = L"YUKI_M4_1_CARRIER_DISPLAY";
    carrierDisplay.stableKey = L"YUKI_M4_1_CARRIER_DISPLAY";
    yuki::windows::DisplayRegistry carrierRegistry;
    [[maybe_unused]] const auto carrierDiff =
        carrierRegistry.reconcile({carrierDisplay});
    const auto carrierScene = yuki::windows::BuildWindowSceneSnapshot(
        carrierRegistry, initial);
    const bool hasOrdinaryCarrier = !carrierScene.displays.empty() &&
        std::any_of(carrierScene.displays.front().fragments.begin(),
                    carrierScene.displays.front().fragments.end(),
                    [frontInput](const yuki::WindowFragment &fragment) {
                        return fragment.id == frontInput->id &&
                            fragment.canCarrySnow &&
                            !fragment.visibleTopSpans.empty();
                    });
    Expect(hasOrdinaryCarrier,
           "ordinary no-region HWND produces a visible top Carrier fragment");
    Expect(frontInput->accuracy == GeometryAccuracy::exact &&
               rearInput->accuracy == GeometryAccuracy::exact,
           "DWM geometry and child-process identity are exact");

    Expect(SetWindowPos(rear.handle,
                        HWND_TOP,
                        0,
                        0,
                        0,
                        0,
                        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE) != FALSE,
           "fixture can reorder a child HWND without activation");
    static_cast<void>(DwmFlush());
    const WindowSceneCapture reordered = provider.capture({});
    const NativeWindowSceneInput *reorderedRear = FindByBounds(reordered,
                                                               rearBounds);
    const NativeWindowSceneInput *reorderedFront = FindByBounds(reordered,
                                                                frontBounds);
    Expect(reorderedRear != nullptr && reorderedFront != nullptr &&
               reorderedRear->zOrder < reorderedFront->zOrder,
           "real Z-order mutation is reflected by the next capture");
    Expect(reorderedRear != nullptr && reorderedRear->id == rearId,
           "Z-order mutation preserves WindowId");

    const int movedX = GetSystemMetrics(SM_XVIRTUALSCREEN) +
        GetSystemMetrics(SM_CXVIRTUALSCREEN) + 1300;
    const int movedY = GetSystemMetrics(SM_YVIRTUALSCREEN) + 700;
    Expect(SetWindowPos(rear.handle,
                        HWND_TOP,
                        movedX,
                        movedY,
                        0,
                        0,
                        SWP_NOSIZE | SWP_NOACTIVATE) != FALSE,
           "fixture can move a real child HWND");
    static_cast<void>(DwmFlush());
    Rect movedBounds;
    const bool movedReady = WaitUntil(
        [&]() {
            return QueryDwmBounds(rear.handle, movedBounds) &&
                !BoundsNear(movedBounds, rearBounds);
        },
        2000);
    Expect(movedReady, "DWM publishes the child HWND move");
    const WindowSceneCapture moved = provider.capture({});
    const NativeWindowSceneInput *movedRear = FindByBounds(moved,
                                                           movedBounds);
    Expect(movedRear != nullptr && movedRear->id == rearId,
           "real move updates bounds without changing WindowId");

    const NativeWindowToken ignoredToken =
        static_cast<NativeWindowToken>(reinterpret_cast<std::uintptr_t>(
            rear.handle));
    const std::array<NativeWindowToken, 1> ignored{ignoredToken};
    const WindowSceneCapture explicitlyIgnored = provider.capture(ignored);
    Expect(!ContainsId(explicitlyIgnored, rearId) &&
               ContainsId(explicitlyIgnored, frontId),
           "Yuki-style explicit HWND exclusion removes only that window");
    const WindowSceneCapture unignored = provider.capture({});
    Expect(ContainsId(unignored, rearId),
           "removing explicit exclusion restores the same WindowId");

    static_cast<void>(ShowWindowAsync(front.handle, SW_HIDE));
    Expect(WaitUntil(
               [&]() { return IsWindowVisible(front.handle) == FALSE; },
               2000),
           "child HWND hide becomes observable");
    const WindowSceneCapture hidden = provider.capture({});
    Expect(!ContainsId(hidden, frontId),
           "hidden child HWND is excluded from the committed scene");
    static_cast<void>(ShowWindowAsync(front.handle, SW_SHOWNOACTIVATE));
    Expect(WaitUntil(
               [&]() { return IsWindowVisible(front.handle) != FALSE; },
               2000),
           "child HWND show becomes observable");
    const WindowSceneCapture shown = provider.capture({});
    Expect(ContainsId(shown, frontId),
           "hide/show continuity restores the same WindowId");

    DWORD_PTR createResult = 0;
    const LRESULT createDelivered = SendMessageTimeoutW(
        rear.handle,
        kCreateFixtureWindowMessage,
        0,
        0,
        SMTO_ABORTIFHUNG | SMTO_BLOCK,
        3000,
        &createResult);
    const HWND replacement = reinterpret_cast<HWND>(createResult);
    Expect(createDelivered != 0 && replacement != nullptr,
           "child creates a distinct replacement while old HWND is alive");
    if (replacement == nullptr)
        return;

    Expect(WaitUntil(
               [&]() {
                   return FindFixtureWindows(
                              child.processId(), child.prefix(), true)
                              .size() == kInitialWindowCount + 1U;
               },
               3000),
           "replacement child HWND enters EnumWindows");
    static_cast<void>(DwmFlush());
    Rect replacementBounds;
    Expect(QueryDwmBounds(replacement, replacementBounds),
           "replacement exposes DWM frame bounds");
    const WindowSceneCapture withReplacement = provider.capture({});
    const NativeWindowSceneInput *replacementInput = FindByBounds(
        withReplacement, replacementBounds);
    Expect(replacementInput != nullptr && replacementInput->id != frontId,
           "new real HWND receives a new WindowId");
    const WindowId replacementId = replacementInput == nullptr
        ? WindowId{}
        : replacementInput->id;

    DWORD_PTR closeResult = 0;
    const LRESULT closeDelivered = SendMessageTimeoutW(front.handle,
                                                       WM_CLOSE,
                                                       0,
                                                       0,
                                                       SMTO_ABORTIFHUNG |
                                                           SMTO_BLOCK,
                                                       3000,
                                                       &closeResult);
    Expect(closeDelivered != 0 &&
               WaitUntil([&]() { return IsWindow(front.handle) == FALSE; },
                         3000),
           "destroyed child HWND leaves the native Z order");
    const WindowSceneCapture afterDestroy = provider.capture({});
    Expect(!ContainsId(afterDestroy, frontId) &&
               replacementId.value != 0U &&
               ContainsId(afterDestroy, replacementId),
           "destroy retires old WindowId while replacement remains distinct");

    windows = FindFixtureWindows(child.processId(), child.prefix(), true);
    Expect(windows.size() == kInitialWindowCount,
           "fixture returns to exactly 100 windows before timing");
    if (windows.size() == kInitialWindowCount)
        RunPerformanceReport(provider, windows);
}

}  // namespace

int main(int argumentCount, char **arguments)
{
    if (argumentCount == 4 &&
        std::string_view(arguments[1]) == "--fixture-child")
    {
        char *nonceEnd = nullptr;
        char *countEnd = nullptr;
        const unsigned long long nonce = std::strtoull(
            arguments[2], &nonceEnd, 10);
        const unsigned long count = std::strtoul(
            arguments[3], &countEnd, 10);
        if (nonceEnd == arguments[2] || *nonceEnd != '\0' ||
            countEnd == arguments[3] || *countEnd != '\0' || count == 0 ||
            count > 1000UL)
        {
            return 1;
        }
        return RunChildProcess(static_cast<std::uint64_t>(nonce),
                               static_cast<std::size_t>(count));
    }

    TestRealChildProcessFixture();
    if (g_failures != 0)
    {
        std::cerr << g_failures << " of " << g_checks
                  << " real HWND fixture checks failed\n";
        return 1;
    }
    std::cout << "PASS: " << g_checks
              << " real HWND fixture checks\n";
    return 0;
}
