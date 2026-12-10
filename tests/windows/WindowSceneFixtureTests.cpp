#include "WindowSceneProvider.h"
#include "DesktopSceneProjector.h"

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

[[nodiscard]] bool EnsurePerMonitorV2() noexcept
{
    if (SetProcessDpiAwarenessContext(
            DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) != FALSE)
    {
        return true;
    }
    return GetLastError() == ERROR_ACCESS_DENIED &&
        AreDpiAwarenessContextsEqual(
            GetThreadDpiAwarenessContext(),
            DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) != FALSE;
}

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

    // The first three windows lock the three explicit Region outcomes. Every
    // later window intentionally omits SetWindowRgn, making GetWindowRgn return
    // ERROR for an ordinary implicit rectangle.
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
    else if (index == 1U || index == 2U)
    {
        HRGN region = index == 1U
            ? CreateRectRgn(20, 15, width - 20, height - 15)
            : CreateRectRgn(0, 0, 0, 0);
        if (region == nullptr || SetWindowRgn(window, region, FALSE) == FALSE)
        {
            if (region != nullptr)
                static_cast<void>(DeleteObject(region));
            static_cast<void>(DestroyWindow(window));
            return nullptr;
        }
        // A successful SetWindowRgn transfers region ownership to USER.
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

[[nodiscard]] int QueryWindowRegionType(HWND window) noexcept
{
    HRGN region = CreateRectRgn(0, 0, 0, 0);
    if (region == nullptr)
        return -1;
    const int type = GetWindowRgn(window, region);
    if (DeleteObject(region) == FALSE)
        return -1;
    return type;
}

[[nodiscard]] bool QuerySimpleRegionDesktopBounds(HWND window,
                                                   Rect &bounds) noexcept
{
    HRGN region = CreateRectRgn(0, 0, 0, 0);
    if (region == nullptr)
        return false;
    RECT local{};
    RECT outer{};
    RECT frame{};
    const int type = GetWindowRgn(window, region);
    const int boxType = type == SIMPLEREGION
        ? GetRgnBox(region, &local)
        : ERROR;
    const bool deleted = DeleteObject(region) != FALSE;
    const bool haveOuter = GetWindowRect(window, &outer) != FALSE;
    const HRESULT frameResult = DwmGetWindowAttribute(
        window,
        DWMWA_EXTENDED_FRAME_BOUNDS,
        &frame,
        static_cast<DWORD>(sizeof(frame)));
    if (!deleted || boxType != SIMPLEREGION || !haveOuter ||
        FAILED(frameResult))
    {
        std::cerr << "simple region diagnostic type=" << type
                  << " box_type=" << boxType
                  << " deleted=" << deleted
                  << " outer=" << haveOuter
                  << " frame_hr=0x" << std::hex
                  << static_cast<unsigned long>(frameResult) << std::dec
                  << " local=" << local.left << ',' << local.top << ','
                  << local.right << ',' << local.bottom << '\n';
        return false;
    }
    const RECT desktopRegion{outer.left + local.left,
                             outer.top + local.top,
                             outer.left + local.right,
                             outer.top + local.bottom};
    const RECT visible{std::max(desktopRegion.left, frame.left),
                       std::max(desktopRegion.top, frame.top),
                       std::min(desktopRegion.right, frame.right),
                       std::min(desktopRegion.bottom, frame.bottom)};
    if (visible.left >= visible.right || visible.top >= visible.bottom)
    {
        std::cerr << "simple region diagnostic no_intersection outer="
                  << outer.left << ',' << outer.top << ',' << outer.right
                  << ',' << outer.bottom << " frame=" << frame.left << ','
                  << frame.top << ',' << frame.right << ',' << frame.bottom
                  << " local=" << local.left << ',' << local.top << ','
                  << local.right << ',' << local.bottom << '\n';
        return false;
    }
    bounds = {static_cast<SceneUnit>(visible.left),
              static_cast<SceneUnit>(visible.top),
              static_cast<SceneUnit>(visible.right),
              static_cast<SceneUnit>(visible.bottom)};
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
    const FixtureWindow simple = FindByIndex(windows, 1U);
    const FixtureWindow emptyRegion = FindByIndex(windows, 2U);
    Expect(rear.handle != nullptr && front.handle != nullptr &&
               shaped.handle != nullptr && simple.handle != nullptr &&
               emptyRegion.handle != nullptr,
           "functional fixture windows are addressable by stable titles");
    if (rear.handle == nullptr || front.handle == nullptr ||
        shaped.handle == nullptr || simple.handle == nullptr ||
        emptyRegion.handle == nullptr)
        return;

    Expect(QueryWindowRegionType(front.handle) == ERROR,
           "ordinary cross-process HWND has no explicit Region");
    Expect(QueryWindowRegionType(simple.handle) == SIMPLEREGION,
           "fixture creates a real explicit SIMPLEREGION");
    Expect(QueryWindowRegionType(shaped.handle) == COMPLEXREGION,
           "fixture creates a real explicit COMPLEXREGION");
    Expect(QueryWindowRegionType(emptyRegion.handle) == NULLREGION,
           "fixture creates a real explicit NULLREGION");

    static_cast<void>(DwmFlush());
    Rect rearBounds;
    Rect frontBounds;
    Rect shapedBounds;
    Rect simpleFrameBounds;
    Rect simpleBounds;
    Rect emptyRegionBounds;
    const bool rearBoundsKnown = QueryDwmBounds(rear.handle, rearBounds);
    const bool frontBoundsKnown = QueryDwmBounds(front.handle, frontBounds);
    const bool shapedBoundsKnown = QueryDwmBounds(shaped.handle, shapedBounds);
    const bool simpleFrameKnown = QueryDwmBounds(simple.handle,
                                                  simpleFrameBounds);
    const bool simpleBoundsKnown = QuerySimpleRegionDesktopBounds(
        simple.handle, simpleBounds);
    const bool emptyBoundsKnown = QueryDwmBounds(emptyRegion.handle,
                                                  emptyRegionBounds);
    Expect(rearBoundsKnown && frontBoundsKnown && shapedBoundsKnown &&
               simpleFrameKnown && emptyBoundsKnown,
           "real child HWNDs expose authoritative DWM frame bounds");
    Expect(simpleBoundsKnown,
           "real SIMPLEREGION exposes a translatable tight bounding box");
    if (!rearBoundsKnown || !frontBoundsKnown || !shapedBoundsKnown ||
        !simpleFrameKnown || !simpleBoundsKnown || !emptyBoundsKnown)
    {
        return;
    }
    Expect(!BoundsNear(simpleFrameBounds, simpleBounds),
           "inset SIMPLEREGION tight bounds differ from the outer DWM frame");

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
    const NativeWindowSceneInput *simpleInput = FindByBounds(initial,
                                                              simpleBounds);
    const NativeWindowSceneInput *emptyRegionInput = FindByBounds(
        initial, emptyRegionBounds);
    Expect(initial.enumerationSucceeded,
           "real EnumWindows capture completes atomically");
    Expect(rearInput != nullptr && frontInput != nullptr &&
               shapedInput != nullptr && simpleInput != nullptr,
           "provider captures non-empty child HWNDs through EnumWindows and DWM");
    Expect(emptyRegionInput == nullptr,
           "a real NULLREGION is excluded before Z occlusion and carriers");
    if (rearInput == nullptr || frontInput == nullptr ||
        shapedInput == nullptr || simpleInput == nullptr)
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
    Expect(simpleInput->role == WindowRole::application &&
               simpleInput->canCarrySnow &&
               simpleInput->participatesInWindowMode &&
               BoundsNear(simpleInput->desktopBoundsPixels, simpleBounds),
           "a real SIMPLEREGION publishes its tight rectangular carrier bounds");

    NativeDisplayRecord simpleFrameDisplay;
    simpleFrameDisplay.monitorRect = {
        static_cast<LONG>(simpleFrameBounds.left),
        static_cast<LONG>(simpleFrameBounds.top),
        static_cast<LONG>(simpleFrameBounds.right),
        static_cast<LONG>(simpleFrameBounds.bottom)};
    simpleFrameDisplay.workRect = simpleFrameDisplay.monitorRect;
    simpleFrameDisplay.dpi = USER_DEFAULT_SCREEN_DPI;
    simpleFrameDisplay.scale = 1.0F;
    simpleFrameDisplay.logicalSize = {
        static_cast<SceneUnit>(simpleFrameDisplay.monitorRect.right -
                               simpleFrameDisplay.monitorRect.left),
        static_cast<SceneUnit>(simpleFrameDisplay.monitorRect.bottom -
                               simpleFrameDisplay.monitorRect.top)};
    simpleFrameDisplay.primary = true;
    simpleFrameDisplay.deviceName = L"YUKI_M4_2_SIMPLE_FRAME";
    simpleFrameDisplay.stableKey = L"YUKI_M4_2_SIMPLE_FRAME";
    yuki::windows::DisplayRegistry simpleFrameRegistry;
    [[maybe_unused]] const auto simpleFrameDiff =
        simpleFrameRegistry.reconcile({simpleFrameDisplay});
    WindowSceneCapture simpleOnlyCapture = initial;
    simpleOnlyCapture.windows.erase(
        std::remove_if(simpleOnlyCapture.windows.begin(),
                       simpleOnlyCapture.windows.end(),
                       [simpleInput](const auto &window) {
                           return window.id != simpleInput->id;
                       }),
        simpleOnlyCapture.windows.end());
    const auto simpleFrameScene = yuki::windows::BuildWindowSceneSnapshot(
        simpleFrameRegistry, simpleOnlyCapture);
    const bool simpleHasCarrier = simpleFrameScene.displays.size() == 1U &&
        simpleFrameScene.displays.front().mode ==
            yuki::DisplaySceneMode::normal &&
        std::any_of(simpleFrameScene.displays.front().fragments.begin(),
                    simpleFrameScene.displays.front().fragments.end(),
                    [simpleInput](const yuki::WindowFragment &fragment) {
                        return fragment.id == simpleInput->id &&
                            fragment.canCarrySnow &&
                            !fragment.visibleTopSpans.empty();
                    });
    Expect(simpleHasCarrier,
           "inset SIMPLEREGION creates a Carrier but cannot make its outer frame fullscreen");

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

    RECT emptyOriginalOuter{};
    RECT frontOuter{};
    Expect(GetWindowRect(emptyRegion.handle, &emptyOriginalOuter) != FALSE &&
               GetWindowRect(front.handle, &frontOuter) != FALSE,
           "fixture records outer geometry for NULLREGION transitions");
    const int frontOuterWidth = frontOuter.right - frontOuter.left;
    const int frontOuterHeight = frontOuter.bottom - frontOuter.top;
    Expect(SetWindowPos(emptyRegion.handle,
                        HWND_TOP,
                        frontOuter.left,
                        frontOuter.top,
                        frontOuterWidth,
                        frontOuterHeight,
                        SWP_NOACTIVATE | SWP_SHOWWINDOW) != FALSE,
           "NULLREGION can be placed above an ordinary rear surface");
    static_cast<void>(DwmFlush());
    Rect emptyOverlapBounds;
    Expect(QueryDwmBounds(emptyRegion.handle, emptyOverlapBounds),
           "overlapping NULLREGION retains native geometry");
    const WindowSceneCapture overlapCapture = provider.capture({});
    WindowSceneCapture controlledOverlap = overlapCapture;
    controlledOverlap.windows.erase(
        std::remove_if(controlledOverlap.windows.begin(),
                       controlledOverlap.windows.end(),
                       [frontId, &emptyOverlapBounds](const auto &window) {
                           return window.id != frontId &&
                               !BoundsNear(window.desktopBoundsPixels,
                                           emptyOverlapBounds);
                       }),
        controlledOverlap.windows.end());
    const auto overlapScene = yuki::windows::BuildWindowSceneSnapshot(
        carrierRegistry, controlledOverlap);
    const bool rearTopStillVisible = !overlapScene.displays.empty() &&
        std::any_of(overlapScene.displays.front().fragments.begin(),
                    overlapScene.displays.front().fragments.end(),
                    [frontId](const yuki::WindowFragment &fragment) {
                        return fragment.id == frontId &&
                            !fragment.visibleTopSpans.empty();
                    });
    Expect(rearTopStillVisible,
           "NULLREGION above a rear window does not hide its visible top Carrier");

    const int uniqueX = GetSystemMetrics(SM_XVIRTUALSCREEN) +
        GetSystemMetrics(SM_CXVIRTUALSCREEN) + 5000;
    const int uniqueY = GetSystemMetrics(SM_YVIRTUALSCREEN) + 4000;
    Expect(SetWindowPos(emptyRegion.handle,
                        HWND_TOP,
                        uniqueX,
                        uniqueY,
                        1000,
                        700,
                        SWP_NOACTIVATE | SWP_SHOWWINDOW) != FALSE,
           "NULLREGION can cover a synthetic display without visible pixels");
    static_cast<void>(DwmFlush());
    Rect emptyFullscreenBounds;
    Expect(QueryDwmBounds(emptyRegion.handle, emptyFullscreenBounds),
           "near-fullscreen NULLREGION exposes testable native bounds");
    const WindowSceneCapture fullscreenCapture = provider.capture({});
    WindowSceneCapture nullCandidateCapture = fullscreenCapture;
    nullCandidateCapture.windows.erase(
        std::remove_if(nullCandidateCapture.windows.begin(),
                       nullCandidateCapture.windows.end(),
                       [&emptyFullscreenBounds](const auto &window) {
                           return !BoundsNear(window.desktopBoundsPixels,
                                              emptyFullscreenBounds);
                       }),
        nullCandidateCapture.windows.end());
    NativeDisplayRecord nullDisplay;
    nullDisplay.monitorRect = {
        static_cast<LONG>(emptyFullscreenBounds.left),
        static_cast<LONG>(emptyFullscreenBounds.top),
        static_cast<LONG>(emptyFullscreenBounds.right),
        static_cast<LONG>(emptyFullscreenBounds.bottom)};
    nullDisplay.workRect = nullDisplay.monitorRect;
    nullDisplay.dpi = USER_DEFAULT_SCREEN_DPI;
    nullDisplay.scale = 1.0F;
    nullDisplay.logicalSize = {
        static_cast<SceneUnit>(nullDisplay.monitorRect.right -
                               nullDisplay.monitorRect.left),
        static_cast<SceneUnit>(nullDisplay.monitorRect.bottom -
                               nullDisplay.monitorRect.top)};
    nullDisplay.primary = true;
    nullDisplay.deviceName = L"YUKI_M4_2_NULL_DISPLAY";
    nullDisplay.stableKey = L"YUKI_M4_2_NULL_DISPLAY";
    yuki::windows::DisplayRegistry nullRegistry;
    [[maybe_unused]] const auto nullDiff =
        nullRegistry.reconcile({nullDisplay});
    const auto nullScene = yuki::windows::BuildWindowSceneSnapshot(
        nullRegistry, nullCandidateCapture);
    Expect(nullCandidateCapture.windows.empty() &&
               nullScene.displays.size() == 1U &&
               nullScene.displays.front().mode ==
                   yuki::DisplaySceneMode::normal,
           "a near-fullscreen NULLREGION cannot trigger fullscreen-ground");

    Expect(SetWindowPos(emptyRegion.handle,
                        HWND_TOP,
                        emptyOriginalOuter.left,
                        emptyOriginalOuter.top,
                        emptyOriginalOuter.right - emptyOriginalOuter.left,
                        emptyOriginalOuter.bottom - emptyOriginalOuter.top,
                        SWP_NOACTIVATE | SWP_SHOWWINDOW) != FALSE,
           "NULLREGION fixture restores its original performance geometry");
    static_cast<void>(DwmFlush());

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

    // Keep added resize and minimize animations outside the established
    // 100-window performance fixture's geometry and timing sequence.
    RECT beforeResize{};
    Expect(GetWindowRect(rear.handle, &beforeResize) != FALSE,
           "fixture obtains the child HWND size before resizing");
    Expect(SetWindowPos(rear.handle,
                        nullptr,
                        0,
                        0,
                        beforeResize.right - beforeResize.left + 80,
                        beforeResize.bottom - beforeResize.top + 40,
                        SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) != FALSE,
           "fixture can resize a real child HWND");
    static_cast<void>(DwmFlush());
    Rect resizedBounds;
    Expect(WaitUntil(
               [&]() {
                   return QueryDwmBounds(rear.handle, resizedBounds) &&
                       !BoundsNear(resizedBounds, movedBounds);
               },
               2000),
           "DWM publishes the child HWND resize");
    const WindowSceneCapture resized = provider.capture({});
    const NativeWindowSceneInput *resizedRear = FindByBounds(resized,
                                                            resizedBounds);
    Expect(resizedRear != nullptr && resizedRear->id == rearId,
           "real resize updates bounds without changing WindowId");

    static_cast<void>(ShowWindowAsync(rear.handle, SW_SHOWMINNOACTIVE));
    Expect(WaitUntil(
               [&]() { return IsIconic(rear.handle) != FALSE; },
               2000),
           "child HWND minimization becomes observable");
    const WindowSceneCapture minimized = provider.capture({});
    Expect(!ContainsId(minimized, rearId),
           "minimized child HWND is excluded from the committed scene");
    static_cast<void>(ShowWindowAsync(rear.handle, SW_SHOWNOACTIVATE));
    Expect(WaitUntil(
               [&]() { return IsIconic(rear.handle) == FALSE &&
                   IsWindowVisible(rear.handle) != FALSE; },
               2000),
           "child HWND restores without activation");
    const WindowSceneCapture restored = provider.capture({});
    Expect(ContainsId(restored, rearId),
           "identity-only minimized capture preserves WindowId on restore");
}

}  // namespace

int main(int argumentCount, char **arguments)
{
    if (!EnsurePerMonitorV2())
    {
        std::cerr << "fixture failed to establish Per-Monitor V2 awareness\n";
        return 2;
    }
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
