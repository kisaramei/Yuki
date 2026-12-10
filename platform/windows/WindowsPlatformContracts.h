#pragma once

#include "yuki/platform/IConsoleShell.h"
#include "yuki/platform/IDesktopSceneBackend.h"
#include "yuki/platform/IOverlayBackend.h"
#include "yuki/platform/ISystemServices.h"

#include <filesystem>

namespace yuki::windows
{

class OverlayWindowHost;
class TrayAndPowerMonitor;
class WindowsAppHost;
class WindowsLogger;

class WindowsOverlayBackendAdapter final : public platform::IOverlayBackend
{
  public:
    WindowsOverlayBackendAdapter(OverlayWindowHost &host, WindowsLogger &logger)
        noexcept : host_(host), logger_(logger) {}

    bool areAllFullscreenOverlaysCleared(
        const WindowSceneSnapshot &windowScene, bool pauseOnFullscreen)
        const noexcept override;
    bool renderAll(const AppRuntime &runtime, const WindowSceneSnapshot &windowScene,
                   bool showDebugOverlay) override;
    void discardDeviceResources() noexcept override;
    void destroyAll() noexcept override;

  private:
    OverlayWindowHost &host_;
    WindowsLogger &logger_;
};

class WindowsSystemServicesAdapter final : public platform::ISystemServices
{
  public:
    WindowsSystemServicesAdapter(const TrayAndPowerMonitor &monitor,
                                 const std::filesystem::path &settingsPath)
        noexcept : monitor_(monitor), settingsPath_(settingsPath) {}

    AppSettings loadSettings() const override;
    bool saveSettings(const AppSettings &cfg) override;
    bool isAutoStartEnabled() const override;
    bool setAutoStartEnabled(bool enable) override;
    bool syncAutoStartIfPresent() override;
    bool isSessionLocked() const noexcept override;
    bool isDisplayPoweredOff() const noexcept override;
    HttpFetchResponse fetchHttpsJson(const char *hostUtf8,
                                     const char *pathUtf8) const override;
    bool openExternalUrl(std::string_view urlUtf8) const override;

  private:
    const TrayAndPowerMonitor &monitor_;
    const std::filesystem::path &settingsPath_;
};

class WindowsConsoleShellAdapter final : public platform::IConsoleShell
{
  public:
    explicit WindowsConsoleShellAdapter(WindowsAppHost &host) noexcept
        : host_(host) {}

    bool openOrFocusConsole() override;
    void syncExternalState() noexcept override;
    void closeConsoleWithoutRollback() noexcept override;
    void updateTrayStatus(bool paused) noexcept override;
    void notifyUpdateChecking() override;
    void notifyUpdateResult(bool hasUpdate, std::string_view latestTagUtf8,
                            std::string_view speechLineUtf8) override;

  private:
    WindowsAppHost &host_;
};

class WindowsDesktopSceneBackendAdapter final : public platform::IDesktopSceneBackend
{
  public:
    explicit WindowsDesktopSceneBackendAdapter(WindowsAppHost &host) noexcept
        : host_(host) {}

    bool refreshTopology(bool initial) override;
    platform::CapturedDesktopScene captureScene(
        std::int64_t timestampNanoseconds) override;
    const WindowSceneSnapshot &windowSceneSnapshot() const noexcept override;
    std::size_t displayCount() const noexcept override;

  private:
    WindowsAppHost &host_;
};

}  // namespace yuki::windows
