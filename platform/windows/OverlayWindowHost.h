#pragma once

#include "DisplayRefreshRetry.h"
#include "DisplayRegistry.h"
#include "DreamySnowRenderer.h"
#include "WindowSceneProvider.h"
#include "WindowsLogger.h"
#include "yuki/runtime/AppRuntime.h"

#include <windows.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <vector>

namespace yuki::windows
{

struct OverlayEntry
{
    class OverlayWindowHost *owner = nullptr;
    DisplayId                displayId;
    HWND                     window = nullptr;
    DreamySnowRenderer       dreamyRenderer;
    DreamyRenderFrame        dreamyFrame;
    bool                     suppressedCleared = false;
};

class OverlayWindowHost
{
  public:
    static constexpr wchar_t kOverlayWindowClass[] = L"YukiDisplayOverlayClass";

    using DpiChangeCallback =
        std::function<void(HWND overlayHwnd, WPARAM dpiWParam)>;

    static bool registerWindowClass(HINSTANCE hInstance) noexcept;

    void setDpiChangeCallback(DpiChangeCallback callback)
    {
        onDpiChanged_ = std::move(callback);
    }

    [[nodiscard]] bool topologyIsExact(
        std::span<const NativeDisplayRecord> records) const noexcept;
    [[nodiscard]] bool allResourcesActive(
        std::span<const NativeDisplayRecord> records) const noexcept;
    [[nodiscard]] bool areAllFullscreenOverlaysCleared(
        const WindowSceneSnapshot &windowScene,
        bool                       pauseOnFullscreen) const noexcept;

    [[nodiscard]] DisplayRefreshRequestOrigin classifyDpiRefreshRequest(
        HWND                                 overlayWindow,
        WPARAM                               dpi,
        bool                                 refreshInFlight,
        std::span<const NativeDisplayRecord> records) const noexcept;

    void appendWindowTokens(std::vector<NativeWindowToken> &outTokens) const;

    // Synchronizes live overlay HWNDs to match newDisplays. On failure, rolls
    // back created/moved windows and restores registry to oldRecords.
    [[nodiscard]] bool syncOverlaysTransaction(
        HINSTANCE                                hInstance,
        HWND                                     controllerHwnd,
        const wchar_t                           *windowTitle,
        DisplayRegistry                         &registry,
        const std::vector<NativeDisplayRecord>  &oldRecords,
        const DisplayTopologyDiff               &diff,
        bool                                     initial,
        bool                                     hadLastKnownGood,
        bool                                    &outRetryPending,
        WindowsLogger                           &logger);

    HRESULT renderAll(const AppRuntime          &runtime,
                      const WindowSceneSnapshot &windowScene,
                      bool                       showDebugOverlay);

    void discardDeviceResources() noexcept;
    void destroyAll(WindowsLogger &logger) noexcept;

    [[nodiscard]] std::size_t   count() const noexcept { return overlays_.size(); }
    [[nodiscard]] std::uint64_t createCount() const noexcept
    {
        return createCount_;
    }
    [[nodiscard]] std::uint64_t destroyCount() const noexcept
    {
        return destroyCount_;
    }

  private:
    static LRESULT CALLBACK OverlayWndProc(HWND   hWnd,
                                           UINT   message,
                                           WPARAM wParam,
                                           LPARAM lParam);

    std::vector<std::unique_ptr<OverlayEntry>> overlays_;
    std::uint64_t                              createCount_  = 0;
    std::uint64_t                              destroyCount_ = 0;
    DpiChangeCallback                          onDpiChanged_;
};

}  // namespace yuki::windows
