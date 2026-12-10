#include "OverlayWindowHost.h"

#include "yuki/runtime/SuspendPolicy.h"

#include <algorithm>

namespace yuki::windows
{

bool OverlayWindowHost::registerWindowClass(HINSTANCE hInstance) noexcept
{
    static ATOM registered = 0;
    if (registered != 0)
        return true;

    WNDCLASSEXW overlayClass{};
    overlayClass.cbSize        = sizeof(WNDCLASSEXW);
    overlayClass.style         = CS_HREDRAW | CS_VREDRAW;
    overlayClass.lpfnWndProc   = &OverlayWindowHost::OverlayWndProc;
    overlayClass.hInstance     = hInstance;
    overlayClass.hCursor       = nullptr;
    overlayClass.hbrBackground = nullptr;
    overlayClass.lpszClassName = kOverlayWindowClass;
    registered                 = RegisterClassExW(&overlayClass);
    return registered != 0;
}

bool OverlayWindowHost::topologyIsExact(
    std::span<const NativeDisplayRecord> records) const noexcept
{
    if (overlays_.empty() || overlays_.size() != records.size())
        return false;

    for (const auto &display : records)
    {
        const auto found = std::find_if(
            overlays_.begin(),
            overlays_.end(),
            [&display](const auto &entry) {
                return entry->displayId == display.id;
            });
        if (found == overlays_.end() || !IsWindow((*found)->window))
            return false;
        RECT actual = {};
        if (!GetWindowRect((*found)->window, &actual) ||
            actual.left != display.monitorRect.left ||
            actual.top != display.monitorRect.top ||
            actual.right != display.monitorRect.right ||
            actual.bottom != display.monitorRect.bottom)
        {
            return false;
        }
    }
    return true;
}

bool OverlayWindowHost::allResourcesActive(
    std::span<const NativeDisplayRecord> records) const noexcept
{
    if (!topologyIsExact(records))
        return false;
    for (const auto &overlay : overlays_)
    {
        if (!overlay->dreamyRenderer.GetStats().active)
            return false;
    }
    return true;
}

bool OverlayWindowHost::areAllFullscreenOverlaysCleared(
    const WindowSceneSnapshot &windowScene,
    bool                       pauseOnFullscreen) const noexcept
{
    for (const auto &overlay : overlays_)
    {
        if (yuki::isDisplayFullscreenSuppressed(
                overlay->displayId, windowScene, pauseOnFullscreen) &&
            !overlay->suppressedCleared)
        {
            return false;
        }
    }
    return true;
}

DisplayRefreshRequestOrigin OverlayWindowHost::classifyDpiRefreshRequest(
    HWND                                 overlayWindow,
    WPARAM                               dpi,
    bool                                 refreshInFlight,
    std::span<const NativeDisplayRecord> records) const noexcept
{
    if (!refreshInFlight)
        return DisplayRefreshRequestOrigin::observed;

    const auto *overlay = reinterpret_cast<const OverlayEntry *>(
        GetWindowLongPtrW(overlayWindow, GWLP_USERDATA));
    if (overlay == nullptr)
        return DisplayRefreshRequestOrigin::observed;

    const UINT dpiX = LOWORD(dpi);
    const UINT dpiY = HIWORD(dpi);
    for (const auto &record : records)
    {
        if (record.id == overlay->displayId && dpiX == record.dpi &&
            dpiY == record.dpi)
        {
            return DisplayRefreshRequestOrigin::transactionGenerated;
        }
    }
    return DisplayRefreshRequestOrigin::observed;
}

void OverlayWindowHost::appendWindowTokens(
    std::vector<NativeWindowToken> &outTokens) const
{
    for (const auto &overlay : overlays_)
    {
        if (overlay->window != nullptr)
        {
            outTokens.push_back(static_cast<NativeWindowToken>(
                reinterpret_cast<std::uintptr_t>(overlay->window)));
        }
    }
}

bool OverlayWindowHost::syncOverlaysTransaction(
    HINSTANCE                               hInstance,
    HWND                                    controllerHwnd,
    const wchar_t                          *windowTitle,
    DisplayRegistry                        &registry,
    const std::vector<NativeDisplayRecord> &oldRecords,
    const DisplayTopologyDiff              &diff,
    bool                                    initial,
    bool                                    hadLastKnownGood,
    bool                                   &outRetryPending,
    WindowsLogger                          &logger)
{
    struct OldOverlayPlacement
    {
        OverlayEntry *overlay = nullptr;
        RECT          rect{};
        bool          valid = false;
    };

    std::vector<OldOverlayPlacement> oldPlacements;
    oldPlacements.reserve(overlays_.size());
    for (const auto &overlay : overlays_)
    {
        OldOverlayPlacement placement;
        placement.overlay = overlay.get();
        placement.valid   = overlay->window && IsWindow(overlay->window) &&
                          GetWindowRect(overlay->window, &placement.rect);
        oldPlacements.push_back(placement);
    }

    const auto rectsEqual = [](const RECT &lhs, const RECT &rhs) noexcept {
        return lhs.left == rhs.left && lhs.top == rhs.top &&
               lhs.right == rhs.right && lhs.bottom == rhs.bottom;
    };
    const auto recordFor =
        [](const std::vector<NativeDisplayRecord> &records,
           DisplayId id) -> const NativeDisplayRecord * {
        for (const auto &record : records)
        {
            if (record.id == id)
                return &record;
        }
        return nullptr;
    };

    std::vector<OverlayEntry *> createdOverlays;

    const auto rollback = [&]() -> bool {
        bool restored = true;
        for (OverlayEntry *created : createdOverlays)
        {
            const auto found = std::find_if(
                overlays_.begin(),
                overlays_.end(),
                [created](const auto &item) { return item.get() == created; });
            if (found == overlays_.end())
                continue;
            (*found)->dreamyRenderer.DiscardAllResources();
            if ((*found)->window && IsWindow((*found)->window) &&
                !DestroyWindow((*found)->window))
            {
                logger.write(
                    L"ERROR: rollback overlay destroy failed display=%llu error=%lu",
                    static_cast<unsigned long long>((*found)->displayId.value),
                    GetLastError());
                restored = false;
                continue;
            }
            overlays_.erase(found);
        }
        for (const OldOverlayPlacement &placement : oldPlacements)
        {
            if (!placement.valid || !placement.overlay->window ||
                !IsWindow(placement.overlay->window))
            {
                continue;
            }
            if (!SetWindowPos(placement.overlay->window,
                              HWND_TOPMOST,
                              placement.rect.left,
                              placement.rect.top,
                              placement.rect.right - placement.rect.left,
                              placement.rect.bottom - placement.rect.top,
                              SWP_NOACTIVATE | SWP_SHOWWINDOW))
            {
                restored = false;
            }
        }
        [[maybe_unused]] const DisplayTopologyDiff rollbackDiff =
            registry.reconcile(oldRecords);
        const DisplayRollbackState rollbackState =
            ClassifyDisplayRollbackState(restored,
                                         hadLastKnownGood,
                                         topologyIsExact(registry.records()),
                                         registry.records().empty(),
                                         overlays_.empty());
        const bool restoredToLastKnownGood =
            rollbackState == DisplayRollbackState::lastKnownGood;
        const bool restoredToEmpty =
            rollbackState == DisplayRollbackState::empty;
        if (restoredToLastKnownGood || restoredToEmpty)
        {
            logger.write(
                L"WARNING: display topology transaction rolled back state=%ls",
                restoredToLastKnownGood ? L"last_known_good" : L"empty");
        }
        else
        {
            logger.write(
                L"ERROR: display topology rollback could not restore previous state");
        }
        outRetryPending = restoredToLastKnownGood;
        return restoredToLastKnownGood;
    };

    bool transactionSucceeded = true;
    for (const auto &display : registry.records())
    {
        auto existing = std::find_if(
            overlays_.begin(),
            overlays_.end(),
            [&display](const auto &entry) {
                return entry->displayId == display.id;
            });
        const int width  = display.monitorRect.right - display.monitorRect.left;
        const int height = display.monitorRect.bottom - display.monitorRect.top;
        if (existing == overlays_.end())
        {
            auto overlay       = std::make_unique<OverlayEntry>();
            overlay->owner     = this;
            overlay->displayId = display.id;
            overlay->window    = CreateWindowExW(
                WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST |
                    WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE |
                    WS_EX_NOREDIRECTIONBITMAP,
                kOverlayWindowClass,
                windowTitle,
                WS_POPUP,
                display.monitorRect.left,
                display.monitorRect.top,
                width,
                height,
                controllerHwnd,
                nullptr,
                hInstance,
                overlay.get());
            if (!overlay->window)
            {
                logger.write(
                    L"ERROR: overlay create failed display=%llu error=%lu",
                    static_cast<unsigned long long>(display.id.value),
                    GetLastError());
                transactionSucceeded = false;
                break;
            }
            if (!SetLayeredWindowAttributes(overlay->window, 0, 255, LWA_ALPHA))
            {
                logger.write(L"WARNING: overlay alpha setup failed error=%lu",
                             GetLastError());
                transactionSucceeded = false;
            }
            ShowWindow(overlay->window, SW_SHOWNOACTIVATE);
            UpdateWindow(overlay->window);
            RECT actual = {};
            if (!GetWindowRect(overlay->window, &actual) ||
                !rectsEqual(actual, display.monitorRect))
            {
                logger.write(L"ERROR: overlay rect mismatch display=%llu",
                             static_cast<unsigned long long>(display.id.value));
                transactionSucceeded = false;
            }
            logger.write(
                L"overlay_ready display=%llu device=%ls stable_key=%ls "
                L"rect=(%ld,%ld)-(%ld,%ld) dpi=%u",
                static_cast<unsigned long long>(display.id.value),
                display.deviceName.c_str(),
                display.stableKey.empty() ? L"-" : display.stableKey.c_str(),
                display.monitorRect.left,
                display.monitorRect.top,
                display.monitorRect.right,
                display.monitorRect.bottom,
                display.dpi);
            OverlayEntry *created = overlay.get();
            overlays_.push_back(std::move(overlay));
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
                logger.write(
                    L"WARNING: overlay update failed display=%llu error=%lu",
                    static_cast<unsigned long long>(display.id.value),
                    GetLastError());
                transactionSucceeded = false;
                break;
            }
            RECT actual = {};
            if (!GetWindowRect((*existing)->window, &actual) ||
                !rectsEqual(actual, display.monitorRect))
            {
                logger.write(L"ERROR: overlay rect mismatch display=%llu",
                             static_cast<unsigned long long>(display.id.value));
                transactionSucceeded = false;
                break;
            }
            if (initial || !diff.empty())
            {
                logger.write(
                    L"overlay_ready display=%llu device=%ls stable_key=%ls "
                    L"rect=(%ld,%ld)-(%ld,%ld) dpi=%u",
                    static_cast<unsigned long long>(display.id.value),
                    display.deviceName.c_str(),
                    display.stableKey.empty() ? L"-"
                                              : display.stableKey.c_str(),
                    display.monitorRect.left,
                    display.monitorRect.top,
                    display.monitorRect.right,
                    display.monitorRect.bottom,
                    display.dpi);
            }
        }
    }

    if (!transactionSucceeded)
        return rollback();

    for (auto it = overlays_.begin(); it != overlays_.end();)
    {
        if (recordFor(registry.records(), (*it)->displayId))
        {
            ++it;
            continue;
        }
        (*it)->dreamyRenderer.DiscardAllResources();
        const HWND removedWindow = (*it)->window;
        if (removedWindow && IsWindow(removedWindow) &&
            !DestroyWindow(removedWindow))
        {
            logger.write(
                L"ERROR: overlay destroy failed display=%llu error=%lu",
                static_cast<unsigned long long>((*it)->displayId.value),
                GetLastError());
            ++it;
            transactionSucceeded = false;
            break;
        }
        it = overlays_.erase(it);
    }

    if (initial || !diff.empty())
    {
        logger.write(
            L"display_topology displays=%zu overlays=%zu added=%zu updated=%zu removed=%zu",
            registry.records().size(),
            overlays_.size(),
            diff.added.size(),
            diff.updated.size(),
            diff.removed.size());
    }
    if (!transactionSucceeded || !topologyIsExact(registry.records()))
    {
        logger.write(L"ERROR: display topology commit is partial; terminating");
        outRetryPending = false;
        return false;
    }
    outRetryPending = false;
    return true;
}

HRESULT OverlayWindowHost::renderAll(const AppRuntime          &runtime,
                                     const WindowSceneSnapshot &windowScene,
                                     bool                       showDebugOverlay)
{
    HRESULT    firstFailure      = S_OK;
    const bool pauseOnFullscreen = runtime.liveSettings().pauseOnFullscreen;

    for (const auto &overlay : overlays_)
    {
        const bool suppressed = yuki::isDisplayFullscreenSuppressed(
            overlay->displayId, windowScene, pauseOnFullscreen);
        if (suppressed)
        {
            if (!overlay->suppressedCleared)
            {
                overlay->dreamyFrame = {};
                for (const auto &disp : runtime.trackedScene().displays)
                {
                    if (disp.id == overlay->displayId)
                    {
                        overlay->dreamyFrame.logicalSize = disp.logicalSize;
                        overlay->dreamyFrame.pixelSize   = disp.pixelSize;
                        overlay->dreamyFrame.devicePixelsPerLogicalUnit =
                            disp.devicePixelsPerLogicalUnit;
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
        runtime.buildRenderFrame(
            overlay->displayId, overlay->dreamyFrame, showDebugOverlay);
        const HRESULT result = overlay->dreamyRenderer.Render(
            overlay->window, overlay->dreamyFrame);
        if (FAILED(result) && SUCCEEDED(firstFailure))
            firstFailure = result;
    }
    return firstFailure;
}

void OverlayWindowHost::discardDeviceResources() noexcept
{
    for (const auto &overlay : overlays_)
        overlay->dreamyRenderer.DiscardDeviceResources();
}

void OverlayWindowHost::destroyAll(WindowsLogger &logger) noexcept
{
    for (auto &overlay : overlays_)
    {
        overlay->dreamyRenderer.DiscardAllResources();
        if (overlay->window && IsWindow(overlay->window))
        {
            const HWND window = overlay->window;
            if (!DestroyWindow(window))
            {
                logger.write(
                    L"ERROR: shutdown overlay destroy failed display=%llu error=%lu",
                    static_cast<unsigned long long>(overlay->displayId.value),
                    GetLastError());
                SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            }
        }
        overlay->window = nullptr;
    }
    overlays_.clear();
}

LRESULT CALLBACK OverlayWindowHost::OverlayWndProc(HWND   hWnd,
                                                   UINT   message,
                                                   WPARAM wParam,
                                                   LPARAM lParam)
{
    switch (message)
    {
    case WM_NCCREATE: {
        const auto *create = reinterpret_cast<const CREATESTRUCTW *>(lParam);
        auto *entry = static_cast<OverlayEntry *>(create->lpCreateParams);
        SetWindowLongPtrW(
            hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(entry));
        if (entry != nullptr)
        {
            entry->window = hWnd;
            if (entry->owner != nullptr)
                ++entry->owner->createCount_;
        }
        return TRUE;
    }
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_DPICHANGED: {
        const auto *entry = reinterpret_cast<const OverlayEntry *>(
            GetWindowLongPtrW(hWnd, GWLP_USERDATA));
        if (entry != nullptr && entry->owner != nullptr &&
            entry->owner->onDpiChanged_)
        {
            entry->owner->onDpiChanged_(hWnd, wParam);
        }
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint = {};
        BeginPaint(hWnd, &paint);
        EndPaint(hWnd, &paint);
        return 0;
    }
    case WM_NCDESTROY: {
        auto *entry = reinterpret_cast<OverlayEntry *>(
            GetWindowLongPtrW(hWnd, GWLP_USERDATA));
        if (entry != nullptr)
        {
            entry->window = nullptr;
            if (entry->owner != nullptr)
                ++entry->owner->destroyCount_;
        }
        SetWindowLongPtrW(hWnd, GWLP_USERDATA, 0);
        return DefWindowProcW(hWnd, message, wParam, lParam);
    }
    default:
        return DefWindowProcW(hWnd, message, wParam, lParam);
    }
}

}  // namespace yuki::windows
