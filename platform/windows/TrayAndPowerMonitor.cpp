#include "TrayAndPowerMonitor.h"

#include "resource.h"

#include <wtsapi32.h>

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "wtsapi32.lib")

namespace yuki::windows
{

void TrayAndPowerMonitor::initialize(HINSTANCE hInstance,
                                     HWND      controllerHwnd,
                                     bool      currentlyPaused)
{
    hInstance_             = hInstance;
    taskbarCreatedMessage_ = RegisterWindowMessageW(L"TaskbarCreated");

    initNotifyIcon(controllerHwnd, currentlyPaused);

    wtsRegistered_ =
        (WTSRegisterSessionNotification(controllerHwnd, NOTIFY_FOR_THIS_SESSION) !=
         FALSE);
    displayPowerNotify_ = RegisterPowerSettingNotification(
        controllerHwnd,
        &GUID_CONSOLE_DISPLAY_STATE,
        DEVICE_NOTIFY_WINDOW_HANDLE);
}

void TrayAndPowerMonitor::shutdown(HWND controllerHwnd) noexcept
{
    if (displayPowerNotify_ != nullptr)
    {
        (void)UnregisterPowerSettingNotification(displayPowerNotify_);
        displayPowerNotify_ = nullptr;
    }
    if (wtsRegistered_ && controllerHwnd != nullptr)
    {
        (void)WTSUnRegisterSessionNotification(controllerHwnd);
        wtsRegistered_ = false;
    }
    if (nid_.hWnd != nullptr)
    {
        (void)Shell_NotifyIconW(NIM_DELETE, &nid_);
        nid_.hWnd = nullptr;
    }
}

void TrayAndPowerMonitor::initNotifyIcon(HWND controllerHwnd,
                                         bool currentlyPaused) noexcept
{
    nid_                  = {};
    nid_.cbSize           = sizeof(NOTIFYICONDATAW);
    nid_.hWnd             = controllerHwnd;
    nid_.uID              = kTrayIconId;
    nid_.uFlags           = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid_.uCallbackMessage = kTrayCallbackMessage;

    const int cxSm = GetSystemMetrics(SM_CXSMICON);
    const int cySm = GetSystemMetrics(SM_CYSMICON);
    nid_.hIcon     = static_cast<HICON>(LoadImageW(hInstance_,
                                               MAKEINTRESOURCEW(IDI_SNOW),
                                               IMAGE_ICON,
                                               cxSm > 0 ? cxSm : 16,
                                               cySm > 0 ? cySm : 16,
                                               LR_DEFAULTCOLOR));
    if (!nid_.hIcon && hInstance_ != nullptr)
        nid_.hIcon = LoadIconW(hInstance_, MAKEINTRESOURCEW(IDI_SNOW));
    if (!nid_.hIcon)
        nid_.hIcon = LoadIconW(nullptr, IDI_APPLICATION);

    wcscpy_s(nid_.szTip,
             currentlyPaused
                 ? L"Yuki 桌面梦幻飘雪 · 已暂停 (双击恢复 / 右键执勤台)"
                 : L"Yuki 桌面梦幻飘雪 · 飘雪中 (双击暂停 / 右键执勤台)");
    (void)Shell_NotifyIconW(NIM_ADD, &nid_);
}

void TrayAndPowerMonitor::readdTrayIcon(bool currentlyPaused) noexcept
{
    if (nid_.hWnd != nullptr)
        initNotifyIcon(nid_.hWnd, currentlyPaused);
}

void TrayAndPowerMonitor::updateTooltip(bool currentlyPaused) noexcept
{
    if (!nid_.hWnd)
        return;
    wcscpy_s(nid_.szTip,
             currentlyPaused
                 ? L"Yuki 桌面梦幻飘雪 · 已暂停 (双击恢复 / 右键执勤台)"
                 : L"Yuki 桌面梦幻飘雪 · 飘雪中 (双击暂停 / 右键执勤台)");
    nid_.uFlags = NIF_TIP;
    (void)Shell_NotifyIconW(NIM_MODIFY, &nid_);
    nid_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
}

void TrayAndPowerMonitor::showContextMenu(
    HWND                             controllerHwnd,
    const yuki::AppSettings         &settings,
    bool                             autoStartEnabled,
    bool                             updateCheckInFlight,
    const std::function<void(bool)> &onModalMenuLoop,
    WindowsLogger                   &logger)
{
    POINT pt = {};
    if (!GetCursorPos(&pt))
    {
        logger.write(L"WARNING: tray GetCursorPos failed error=%lu",
                     GetLastError());
    }

    const HMENU hMenu = CreatePopupMenu();
    if (!hMenu)
        return;

    const auto &s = settings.snow;

    AppendMenuW(hMenu,
                MF_STRING,
                IDM_TRAY_PAUSE,
                settings.paused ? L"▶ 继续飘雪" : L"⏸ 暂停飘雪");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(hMenu,
                MF_STRING |
                    (s.palette == yuki::DreamyPalette::twilightSnowscape
                         ? MF_CHECKED
                         : 0),
                IDM_TRAY_PALETTE_TWILIGHT,
                L"风格 · 暮色漫雪 (默认)");
    AppendMenuW(hMenu,
                MF_STRING |
                    (s.palette == yuki::DreamyPalette::sakuraBlossom
                         ? MF_CHECKED
                         : 0),
                IDM_TRAY_PALETTE_SAKURA,
                L"风格 · 春樱吹雪");
    if (const HMENU backdropMenu = CreatePopupMenu())
    {
        AppendMenuW(backdropMenu,
                    MF_STRING |
                        (s.backdropMode == yuki::DreamyBackdropMode::autoDetect
                             ? MF_CHECKED
                             : 0),
                    IDM_TRAY_BACKDROP_AUTO,
                    L"自动识别壁纸明暗 (默认)");
        AppendMenuW(backdropMenu,
                    MF_STRING |
                        (s.backdropMode == yuki::DreamyBackdropMode::darkBackdrop
                             ? MF_CHECKED
                             : 0),
                    IDM_TRAY_BACKDROP_DARK,
                    L"深底珠光（轻柔双栖）");
        AppendMenuW(backdropMenu,
                    MF_STRING |
                        (s.backdropMode == yuki::DreamyBackdropMode::lightBackdrop
                             ? MF_CHECKED
                             : 0),
                    IDM_TRAY_BACKDROP_LIGHT,
                    L"浅底冰晶（纯白高对比）");
        AppendMenuW(hMenu,
                    MF_POPUP,
                    reinterpret_cast<UINT_PTR>(backdropMenu),
                    L"底色适配");
    }
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(hMenu,
                MF_STRING | (s.snowInFrontOfWindows ? MF_CHECKED : 0),
                IDM_TRAY_TOGGLE_FRONTSNOW,
                L"窗口前飘雪");
    AppendMenuW(hMenu,
                MF_STRING | (s.pointerInteractionEnabled ? MF_CHECKED : 0),
                IDM_TRAY_TOGGLE_MOUSE,
                L"鼠标推雪 / 扫雪");
    AppendMenuW(hMenu,
                MF_STRING | (s.accumulationEnabled ? MF_CHECKED : 0),
                IDM_TRAY_TOGGLE_ACCUM,
                L"雪丘堆积");
    AppendMenuW(hMenu,
                MF_STRING | (s.bottomMeltEnabled ? MF_CHECKED : 0),
                IDM_TRAY_TOGGLE_MELT,
                L"底部积雪消融");
    AppendMenuW(hMenu,
                MF_STRING | (settings.pauseOnFullscreen ? MF_CHECKED : 0),
                IDM_TRAY_TOGGLE_FSPAUSE,
                L"多屏全屏避让");
    AppendMenuW(hMenu,
                MF_STRING | (autoStartEnabled ? MF_CHECKED : 0),
                IDM_TRAY_TOGGLE_AUTOSTART,
                L"开机自动启动 (.lnk)");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(hMenu, MF_STRING, IDM_TRAY_CLEAR_SNOW, L"清空当前积雪");
    AppendMenuW(
        hMenu, MF_STRING, IDM_TRAY_SETTING, L"露露叶的雪花执勤台...");
    AppendMenuW(hMenu,
                MF_STRING,
                IDM_TRAY_CHECK_UPDATE,
                updateCheckInFlight ? L"正在检查更新..."
                                    : L"检查更新 (Gitee / GitHub)...");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING, IDM_TRAY_EXIT, L"退出 (Exit)");

    SetForegroundWindow(controllerHwnd);
    if (onModalMenuLoop)
        onModalMenuLoop(true);
    TrackPopupMenu(hMenu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, controllerHwnd, nullptr);
    if (onModalMenuLoop)
        onModalMenuLoop(false);
    DestroyMenu(hMenu);
}

bool TrayAndPowerMonitor::handleSessionChange(WPARAM wParam) noexcept
{
    if (wParam == WTS_SESSION_LOCK)
    {
        sessionLocked_ = true;
        return false;
    }
    if (wParam == WTS_SESSION_UNLOCK)
    {
        sessionLocked_ = false;
        return true;
    }
    return false;
}

bool TrayAndPowerMonitor::handlePowerBroadcast(WPARAM wParam,
                                               LPARAM lParam) noexcept
{
    if (wParam == PBT_POWERSETTINGCHANGE && lParam != 0)
    {
        const auto *pbs =
            reinterpret_cast<const POWERBROADCAST_SETTING *>(lParam);
        if (IsEqualGUID(pbs->PowerSetting, GUID_CONSOLE_DISPLAY_STATE) &&
            pbs->DataLength >= sizeof(DWORD))
        {
            const DWORD dispState =
                *reinterpret_cast<const DWORD *>(pbs->Data);
            const bool wasOff  = displayPoweredOff_;
            displayPoweredOff_ = (dispState == 0U);
            return wasOff && !displayPoweredOff_;
        }
    }
    else if (wParam == PBT_APMRESUMEAUTOMATIC ||
             wParam == PBT_APMRESUMESUSPEND)
    {
        displayPoweredOff_ = false;
        return true;
    }
    return false;
}

}  // namespace yuki::windows
