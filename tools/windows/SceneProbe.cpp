#include "DisplayRegistry.h"
#include "DesktopSceneProjector.h"
#include "WindowSceneProvider.h"

#include <windows.h>
#include <objbase.h>

#include <algorithm>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace
{

using yuki::ApproximationReason;
using yuki::DisplayId;
using yuki::DisplaySceneMode;
using yuki::DisplayWindowScene;
using yuki::GeometryAccuracy;
using yuki::Rect;
using yuki::SnapshotHealth;
using yuki::TaskbarSnapshotHealth;
using yuki::WindowFragment;
using yuki::WindowId;
using yuki::WindowRole;
using yuki::WindowSceneInput;
using yuki::WorkspaceVisibilityCapability;
using yuki::windows::DisplayRegistry;
using yuki::windows::DisplayTaskbarSceneState;
using yuki::windows::NativeDisplayRecord;
using yuki::windows::WindowSceneCapture;
using yuki::windows::WindowSceneProvider;

class ScopedSta
{
  public:
    ScopedSta() noexcept
        : result_(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))
    {
    }

    ~ScopedSta()
    {
        if (SUCCEEDED(result_))
            CoUninitialize();
    }

    ScopedSta(const ScopedSta &) = delete;
    ScopedSta &operator=(const ScopedSta &) = delete;

    [[nodiscard]] bool initialized() const noexcept
    {
        return SUCCEEDED(result_);
    }

    [[nodiscard]] HRESULT result() const noexcept
    {
        return result_;
    }

  private:
    HRESULT result_ = E_FAIL;
};

[[nodiscard]] bool InitializePerMonitorV2() noexcept
{
    if (SetProcessDpiAwarenessContext(
            DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) != FALSE)
    {
        return true;
    }
    if (GetLastError() != ERROR_ACCESS_DENIED)
        return false;

    // A manifest may have established PMv2 before main. Access denied is
    // acceptable only when the effective context proves that exact policy.
    return AreDpiAwarenessContextsEqual(
               GetThreadDpiAwarenessContext(),
               DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) != FALSE;
}

[[nodiscard]] std::string_view HealthName(SnapshotHealth health) noexcept
{
    switch (health)
    {
    case SnapshotHealth::healthy:
        return "healthy";
    case SnapshotHealth::degraded:
        return "degraded";
    case SnapshotHealth::failed:
        return "failed";
    }
    return "unknown";
}

[[nodiscard]] std::string_view ModeName(DisplaySceneMode mode) noexcept
{
    switch (mode)
    {
    case DisplaySceneMode::normal:
        return "normal";
    case DisplaySceneMode::fullscreenGround:
        return "fullscreen_ground";
    case DisplaySceneMode::groundFallback:
        return "ground_fallback";
    }
    return "unknown";
}

[[nodiscard]] std::string_view TaskbarHealthName(
    TaskbarSnapshotHealth health) noexcept
{
    switch (health)
    {
    case TaskbarSnapshotHealth::ready:
        return "ready";
    case TaskbarSnapshotHealth::pending:
        return "pending";
    case TaskbarSnapshotHealth::recovered:
        return "recovered";
    }
    return "unknown";
}

[[nodiscard]] std::string_view WorkspaceCapabilityName(
    WorkspaceVisibilityCapability capability) noexcept
{
    switch (capability)
    {
    case WorkspaceVisibilityCapability::unavailable:
        return "unavailable";
    case WorkspaceVisibilityCapability::degraded:
        return "degraded";
    case WorkspaceVisibilityCapability::available:
        return "available";
    }
    return "unknown";
}

[[nodiscard]] std::string_view RoleName(WindowRole role) noexcept
{
    switch (role)
    {
    case WindowRole::application:
        return "application";
    case WindowRole::desktop:
        return "desktop";
    case WindowRole::taskbar:
        return "taskbar";
    case WindowRole::tool:
        return "tool";
    case WindowRole::menu:
        return "menu";
    case WindowRole::notification:
        return "notification";
    case WindowRole::overlay:
        return "overlay";
    case WindowRole::unknown:
        return "unknown";
    }
    return "unknown";
}

[[nodiscard]] std::string_view AccuracyName(
    GeometryAccuracy accuracy) noexcept
{
    switch (accuracy)
    {
    case GeometryAccuracy::exact:
        return "exact";
    case GeometryAccuracy::approximate:
        return "approximate";
    }
    return "unknown";
}

void AppendReason(std::string &result,
                  ApproximationReason reasons,
                  ApproximationReason flag,
                  std::string_view name)
{
    if (!yuki::hasApproximationReason(reasons, flag))
        return;
    if (!result.empty())
        result += '|';
    result.append(name);
}

[[nodiscard]] std::string ReasonNames(ApproximationReason reasons)
{
    if (reasons == ApproximationReason::none)
        return "none";

    std::string result;
    AppendReason(result, reasons, ApproximationReason::layered, "layered");
    AppendReason(result,
                 reasons,
                 ApproximationReason::transparent,
                 "transparent");
    AppendReason(result,
                 reasons,
                 ApproximationReason::toolWindow,
                 "tool_window");
    AppendReason(result,
                 reasons,
                 ApproximationReason::nonRectangular,
                 "non_rectangular");
    AppendReason(result,
                 reasons,
                 ApproximationReason::accessDenied,
                 "access_denied");
    AppendReason(result, reasons, ApproximationReason::unknown, "unknown");
    AppendReason(result,
                 reasons,
                 ApproximationReason::dwmBoundsUnavailable,
                 "dwm_bounds_unavailable");
    AppendReason(result,
                 reasons,
                 ApproximationReason::classificationHeuristic,
                 "classification_heuristic");
    AppendReason(result,
                 reasons,
                 ApproximationReason::identityUnverified,
                 "identity_unverified");
    return result.empty() ? "unrecognized" : result;
}

[[nodiscard]] const NativeDisplayRecord *FindNativeDisplay(
    const DisplayRegistry &registry,
    DisplayId id) noexcept
{
    const auto found = std::find_if(
        registry.records().begin(),
        registry.records().end(),
        [id](const NativeDisplayRecord &display) {
            return display.id == id;
        });
    return found == registry.records().end() ? nullptr : &*found;
}

[[nodiscard]] const WindowFragment *FindFragment(
    const DisplayWindowScene &display,
    WindowId id) noexcept
{
    const auto found = std::find_if(
        display.fragments.begin(),
        display.fragments.end(),
        [id](const WindowFragment &fragment) { return fragment.id == id; });
    return found == display.fragments.end() ? nullptr : &*found;
}

void PrintRect(std::ostream &output, Rect rectangle)
{
    output << '[' << rectangle.left << ',' << rectangle.top << ','
           << rectangle.right << ',' << rectangle.bottom << ']';
}

void PrintProjectedWindow(const WindowSceneInput &window,
                          const WindowFragment *fragment)
{
    const std::uint32_t reasonBits = static_cast<std::uint32_t>(
        window.approximationReason);
    std::cout << "  window id=" << window.id.value
              << " z=" << window.zOrder
              << " role=" << RoleName(window.role)
              << " accuracy=" << AccuracyName(window.accuracy)
              << " reasons=" << ReasonNames(window.approximationReason)
              << " reason_bits=0x" << std::hex << reasonBits << std::dec
              << " workspace_hidden=" << (window.workspaceHidden ? 1 : 0)
              << " foreground=" << (window.foreground ? 1 : 0)
              << " occludes=" << (window.occludesSnow ? 1 : 0)
              << " carries=" << (window.canCarrySnow ? 1 : 0)
              << " physical_top=" << (window.hasPhysicalTopEdge ? 1 : 0)
              << " owner_top=[" << window.ownerTopRange01.begin << ','
              << window.ownerTopRange01.end << ") frame=";
    PrintRect(std::cout, window.frameLocal);
    std::cout << " coverage=";
    PrintRect(std::cout, window.coverageLocal);
    std::cout << " spans="
              << (fragment == nullptr ? 0U
                                      : fragment->visibleTopSpans.size())
              << '\n';

    if (fragment == nullptr)
        return;
    for (const yuki::VisibleTopSpan &span : fragment->visibleTopSpans)
    {
        std::cout << "    span horizontal=[" << span.horizontal.begin << ','
                  << span.horizontal.end << ") height_limit="
                  << span.visibleHeightLimit << '\n';
    }
}

int RunOnce()
{
    if (!InitializePerMonitorV2())
    {
        std::cerr << "scene_probe error=dpi_pm_v2_initialization_failed"
                  << " win32=" << GetLastError() << '\n';
        return 2;
    }

    const ScopedSta com;
    if (!com.initialized())
    {
        std::cerr << "scene_probe error=sta_com_initialization_failed"
                  << " hresult=0x" << std::hex
                  << static_cast<std::uint32_t>(com.result()) << std::dec
                  << '\n';
        return 3;
    }

    DisplayRegistry registry;
    yuki::windows::DisplayTopologyDiff topologyDiff;
    const yuki::windows::DisplayEnumerationResult displayResult =
        registry.refresh(topologyDiff);
    if (!displayResult.succeeded || registry.records().empty())
    {
        std::cerr << "scene_probe error=display_enumeration_failed"
                  << " win32=" << displayResult.error
                  << " displays=" << registry.records().size() << '\n';
        return 4;
    }

    std::vector<DisplayTaskbarSceneState> taskbarStates;
    taskbarStates.reserve(registry.records().size());
    for (const NativeDisplayRecord &display : registry.records())
    {
        // SceneProbe does not own Shell/taskbar verification. Pending is the
        // only truthful state for this standalone one-shot diagnostic.
        taskbarStates.push_back(
            {display.id, TaskbarSnapshotHealth::pending});
    }

    WindowSceneProvider provider;
    const bool hookActive = provider.startEventMonitoring(nullptr, nullptr);
    const WindowSceneCapture capture = provider.capture({});
    provider.stopEventMonitoring();
    const std::vector<WindowSceneInput> projected =
        yuki::windows::ProjectNativeWindowScene(registry, capture.windows);
    const yuki::WindowSceneSnapshot scene =
        yuki::windows::BuildWindowSceneSnapshot(
            registry, capture, taskbarStates);

    std::cout << std::fixed << std::setprecision(2);
    std::cout << "scene_probe revision=" << capture.revision
              << " health=" << HealthName(scene.health)
              << " enumeration=" << (capture.enumerationSucceeded ? 1 : 0)
              << " hook_active=" << (hookActive ? 1 : 0)
              << " workspace_capability="
              << WorkspaceCapabilityName(
                     scene.workspaceVisibilityCapability)
              << " displays=" << scene.displays.size()
              << " native_windows=" << capture.windows.size()
              << " projected_windows=" << projected.size()
              << " active_ids=" << scene.activeWindowIds.size()
              << " workspace_hidden_ids="
              << scene.workspaceHiddenWindowIds.size() << '\n';

    for (const DisplayWindowScene &displayScene : scene.displays)
    {
        const NativeDisplayRecord *native = FindNativeDisplay(
            registry, displayScene.id);
        const std::size_t windowCount = static_cast<std::size_t>(
            std::count_if(
                projected.begin(),
                projected.end(),
                [&displayScene](const WindowSceneInput &window) {
                    return window.displayId == displayScene.id;
                }));
        const std::size_t applicationCount = static_cast<std::size_t>(
            std::count_if(
                projected.begin(),
                projected.end(),
                [&displayScene](const WindowSceneInput &window) {
                    return window.displayId == displayScene.id &&
                        window.role == WindowRole::application;
                }));
        const std::size_t carrierWindowCount = static_cast<std::size_t>(
            std::count_if(
                projected.begin(),
                projected.end(),
                [&displayScene](const WindowSceneInput &window) {
                    return window.displayId == displayScene.id &&
                        window.canCarrySnow;
                }));
        const std::size_t unknownNonCarrierCount = static_cast<std::size_t>(
            std::count_if(
                projected.begin(),
                projected.end(),
                [&displayScene](const WindowSceneInput &window) {
                    return window.displayId == displayScene.id &&
                        window.role == WindowRole::unknown &&
                        !window.canCarrySnow;
                }));
        std::cout << "display id=" << displayScene.id.value
                  << " health=" << HealthName(scene.health)
                  << " mode=" << ModeName(displayScene.mode)
                  << " taskbar_health="
                  << TaskbarHealthName(displayScene.taskbarHealth)
                  << " windows=" << windowCount
                  << " applications=" << applicationCount
                  << " carrier_windows=" << carrierWindowCount
                  << " unknown_noncarriers=" << unknownNonCarrierCount;
        if (native != nullptr)
        {
            std::cout << " logical_size=[" << native->logicalSize.width
                      << ',' << native->logicalSize.height << ']'
                      << " desktop_pixels=[" << native->monitorRect.left
                      << ',' << native->monitorRect.top << ','
                      << native->monitorRect.right << ','
                      << native->monitorRect.bottom << ']';
        }
        std::cout << '\n';

        for (const WindowSceneInput &window : projected)
        {
            if (!(window.displayId == displayScene.id))
                continue;
            PrintProjectedWindow(window,
                                 FindFragment(displayScene, window.id));
        }
    }

    for (const WindowId hiddenId : scene.workspaceHiddenWindowIds)
        std::cout << "workspace_hidden id=" << hiddenId.value << '\n';

    if (scene.health == SnapshotHealth::failed)
        return 5;
    return hookActive ? 0 : 6;
}

}  // namespace

int main(int argumentCount, char **arguments)
{
    if (argumentCount > 2 ||
        (argumentCount == 2 &&
         std::string_view(arguments[1]) != "--once"))
    {
        std::cerr << "usage: SceneProbe [--once]\n";
        return 64;
    }
    return RunOnce();
}
