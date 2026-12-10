#include "WindowsPlatformContracts.h"

#include "WindowsAppHost.h"

#include <shellapi.h>

namespace yuki::windows
{

bool WindowsOverlayBackendAdapter::areAllFullscreenOverlaysCleared(
    const WindowSceneSnapshot &windowScene, bool pauseOnFullscreen) const noexcept
{
    return host_.areAllFullscreenOverlaysCleared(windowScene, pauseOnFullscreen);
}

bool WindowsOverlayBackendAdapter::renderAll(
    const AppRuntime &runtime, const WindowSceneSnapshot &windowScene,
    bool showDebugOverlay)
{
    return SUCCEEDED(host_.renderAll(runtime, windowScene, showDebugOverlay));
}

void WindowsOverlayBackendAdapter::discardDeviceResources() noexcept
{
    host_.discardDeviceResources();
}

void WindowsOverlayBackendAdapter::destroyAll() noexcept
{
    host_.destroyAll(logger_);
}

AppSettings WindowsSystemServicesAdapter::loadSettings() const
{
    return LoadAppSettings(settingsPath_);
}

bool WindowsSystemServicesAdapter::saveSettings(const AppSettings &cfg)
{
    return SaveAppSettings(settingsPath_, cfg);
}

bool WindowsSystemServicesAdapter::isAutoStartEnabled() const
{
    return IsStartupShortcutEnabled();
}

bool WindowsSystemServicesAdapter::setAutoStartEnabled(bool enable)
{
    return SetStartupShortcutEnabled(enable);
}

bool WindowsSystemServicesAdapter::syncAutoStartIfPresent()
{
    return SyncStartupShortcutIfPresent();
}

bool WindowsSystemServicesAdapter::isSessionLocked() const noexcept
{
    return monitor_.sessionLocked();
}

bool WindowsSystemServicesAdapter::isDisplayPoweredOff() const noexcept
{
    return monitor_.displayPoweredOff();
}

HttpFetchResponse WindowsSystemServicesAdapter::fetchHttpsJson(
    const char *hostUtf8, const char *pathUtf8) const
{
    return FetchHttpsJsonWinHttp(hostUtf8, pathUtf8);
}

bool WindowsSystemServicesAdapter::openExternalUrl(std::string_view urlUtf8) const
{
    const std::wstring url = Utf8ToWideString(urlUtf8);
    return !url.empty() &&
           reinterpret_cast<INT_PTR>(
               ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr,
                             SW_SHOWNORMAL)) > 32;
}

bool WindowsConsoleShellAdapter::openOrFocusConsole()
{
    return host_.controllerWindow_ != nullptr && host_.openOrFocusConsole();
}

void WindowsConsoleShellAdapter::syncExternalState() noexcept
{
    host_.themeConsole_.SyncFromExternalState();
}

void WindowsConsoleShellAdapter::closeConsoleWithoutRollback() noexcept
{
    host_.themeConsole_.CloseWithoutRollback();
}

void WindowsConsoleShellAdapter::updateTrayStatus(bool paused) noexcept
{
    host_.trayAndPower_.updateTooltip(paused);
}

void WindowsConsoleShellAdapter::notifyUpdateChecking()
{
    host_.themeConsole_.NotifyUpdateChecking();
}

void WindowsConsoleShellAdapter::notifyUpdateResult(
    bool hasUpdate, std::string_view latestTagUtf8, std::string_view speechLineUtf8)
{
    WideUpdateCheckResult result;
    result.status = hasUpdate ? UpdateCheckStatus::updateAvailable
                              : UpdateCheckStatus::upToDate;
    result.latestTag = Utf8ToWideString(latestTagUtf8);
    result.latestTagUtf8 = latestTagUtf8;
    host_.themeConsole_.NotifyUpdateResult(result, speechLineUtf8);
}

bool WindowsDesktopSceneBackendAdapter::refreshTopology(bool initial)
{
    // The host owns native capture, overlay rollback, and taskbar readiness.
    return host_.controllerWindow_ != nullptr &&
           host_.refreshDisplayOverlays(initial) && !host_.displayRefreshRetryPending_;
}

platform::CapturedDesktopScene WindowsDesktopSceneBackendAdapter::captureScene(
    std::int64_t timestampNanoseconds)
{
    const bool refreshInFlight =
        host_.displayRefreshRetryPending_ || host_.displayRefreshRetry_.active();
    return {host_.buildDesktopSnapshot(timestampNanoseconds, refreshInFlight),
            host_.windowSceneSnapshot_, refreshInFlight};
}

const WindowSceneSnapshot &WindowsDesktopSceneBackendAdapter::windowSceneSnapshot()
    const noexcept
{
    return host_.windowSceneSnapshot_;
}

std::size_t WindowsDesktopSceneBackendAdapter::displayCount() const noexcept
{
    return host_.displayRegistry_.records().size();
}

}  // namespace yuki::windows
