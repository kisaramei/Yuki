#pragma once

#include "WindowsLogger.h"
#include "yuki/config/AppSettings.h"

#include <shellapi.h>
#include <windows.h>

#include <functional>

namespace yuki::windows
{

class TrayAndPowerMonitor
{
  public:
    static constexpr UINT kTrayCallbackMessage = WM_USER + 1;
    static constexpr UINT kTrayIconId          = 1001;

    void initialize(HINSTANCE hInstance,
                    HWND      controllerHwnd,
                    bool      currentlyPaused);
    void shutdown(HWND controllerHwnd) noexcept;

    void readdTrayIcon(bool currentlyPaused) noexcept;
    void updateTooltip(bool currentlyPaused) noexcept;

    void showContextMenu(HWND                               controllerHwnd,
                         const yuki::AppSettings           &settings,
                         bool                               autoStartEnabled,
                         bool                               updateCheckInFlight,
                         const std::function<void(bool)>   &onModalMenuLoop,
                         WindowsLogger                     &logger);

    // Returns true if a wake transition occurred (caller should reset frame clock).
    bool handleSessionChange(WPARAM wParam) noexcept;
    bool handlePowerBroadcast(WPARAM wParam, LPARAM lParam) noexcept;

    [[nodiscard]] UINT taskbarCreatedMessage() const noexcept
    {
        return taskbarCreatedMessage_;
    }
    [[nodiscard]] bool sessionLocked() const noexcept { return sessionLocked_; }
    [[nodiscard]] bool displayPoweredOff() const noexcept
    {
        return displayPoweredOff_;
    }

  private:
    void initNotifyIcon(HWND controllerHwnd, bool currentlyPaused) noexcept;

    HINSTANCE       hInstance_             = nullptr;
    NOTIFYICONDATAW nid_                   = {};
    UINT            taskbarCreatedMessage_ = 0;
    bool            wtsRegistered_         = false;
    HPOWERNOTIFY    displayPowerNotify_    = nullptr;
    bool            sessionLocked_         = false;
    bool            displayPoweredOff_     = false;
};

}  // namespace yuki::windows
