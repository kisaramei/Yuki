#include "ThemeConsoleWindow.h"

#include "WinHttpUpdater.h"
#include "resource.h"

#include <dwmapi.h>
#include <windowsx.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cwchar>
#include <filesystem>
#include <vector>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "dwmapi.lib")

namespace yuki::windows
{
namespace
{
[[nodiscard]] yuki::ConsoleSliderKind SliderKindFromIndex(int index) noexcept
{
    switch (index)
    {
    case 0:
        return yuki::ConsoleSliderKind::density;
    case 1:
        return yuki::ConsoleSliderKind::fallSpeed;
    case 2:
        return yuki::ConsoleSliderKind::windStrength;
    case 3:
        return yuki::ConsoleSliderKind::pileHeight;
    case 4:
    default:
        return yuki::ConsoleSliderKind::crystalCount;
    }
}
}  // namespace

bool ThemeConsoleWindow::isOpen() const noexcept
{
    return hwnd_ != nullptr && IsWindow(hwnd_) != FALSE;
}

bool ThemeConsoleWindow::OpenOrFocus(HINSTANCE                    hInstance,
                                     HWND                         ownerHwnd,
                                     const ThemeConsoleCallbacks &callbacks)
{
    if (isOpen())
    {
        const bool wasIconic = IsIconic(hwnd_) != FALSE;
        if (wasIconic)
            ShowWindow(hwnd_, SW_RESTORE);
        else
            ShowWindow(hwnd_, SW_SHOWNORMAL);
        SetForegroundWindow(hwnd_);
        wasMinimized_ = false;
        if (wasIconic)
            EmitSceneEvent(hwnd_, NativeWindowEventKind::restore);
        EmitSceneEvent(hwnd_, NativeWindowEventKind::foreground);
        EmitSceneEvent(hwnd_, NativeWindowEventKind::reorder);
        return true;
    }

    hInstance_       = hInstance;
    callbacks_       = callbacks;
    committed_       = false;
    wasMinimized_    = false;
    hoverZone_       = HitZone::none;
    dragSlider_      = -1;
    pressedZone_     = HitZone::none;
    startupEnabled_  = IsStartupShortcutEnabled();
    toastText_.clear();
    toastExpireTick_ = 0;
    peekBounceTick_  = 0;

    if (!EnsureWindowClass(hInstance))
        return false;

    POINT cursorPt{};
    GetCursorPos(&cursorPt);
    const HMONITOR targetMon =
        MonitorFromPoint(cursorPt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    RECT workRect{0, 0, 1920, 1080};
    if (targetMon != nullptr && GetMonitorInfoW(targetMon, &mi) != FALSE)
        workRect = mi.rcWork;

    UINT initDpi = 96U;
    if (ownerHwnd != nullptr)
    {
        const UINT ownerDpi = GetDpiForWindow(ownerHwnd);
        if (ownerDpi >= 96U)
            initDpi = ownerDpi;
    }

    int physW = MulDiv(
        static_cast<int>(kWindowWidthDip), static_cast<int>(initDpi), 96);
    int physH = MulDiv(
        static_cast<int>(kWindowHeightDip), static_cast<int>(initDpi), 96);
    int posX = workRect.left + ((workRect.right - workRect.left) - physW) / 2;
    int posY = workRect.top + ((workRect.bottom - workRect.top) - physH) / 2;

    HWND created = CreateWindowExW(
        WS_EX_APPWINDOW,
        kWindowClassName,
        L"露露叶的雪花执勤台",
        WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX,
        posX,
        posY,
        physW,
        physH,
        nullptr,
        nullptr,
        hInstance,
        this);
    if (created == nullptr)
        return false;

    const UINT actualDpi = GetDpiForWindow(created);
    dpi_  = actualDpi >= 96U ? static_cast<float>(actualDpi) : 96.0f;
    physW = MulDiv(static_cast<int>(kWindowWidthDip),
                   static_cast<int>(std::lround(dpi_)),
                   96);
    physH = MulDiv(static_cast<int>(kWindowHeightDip),
                   static_cast<int>(std::lround(dpi_)),
                   96);
    posX = workRect.left + ((workRect.right - workRect.left) - physW) / 2;
    posY = workRect.top + ((workRect.bottom - workRect.top) - physH) / 2;
    SetWindowPos(created,
                 HWND_TOP,
                 posX,
                 posY,
                 physW,
                 physH,
                 SWP_NOACTIVATE | SWP_FRAMECHANGED);

    constexpr DWORD kDwmWindowCornerPreference = 33;
    constexpr DWORD kDwmCornerRound            = 2;
    const DWORD     pref                       = kDwmCornerRound;
    (void)DwmSetWindowAttribute(
        created, kDwmWindowCornerPreference, &pref, sizeof(pref));

    if (callbacks_.liveSettings != nullptr)
    {
        SYSTEMTIME localTime{};
        GetLocalTime(&localTime);
        const bool lateNight = localTime.wHour >= 23 || localTime.wHour < 5;
        ShowReaction(presenter_.reactToEvent(
            lateNight ? yuki::CharacterTriggerEvent::openedLateNight
                      : yuki::CharacterTriggerEvent::consoleOpened,
            *callbacks_.liveSettings, startupEnabled_));
    }

    SetTimer(created, kStatusTimerId, 1000, nullptr);
    ShowWindow(created, SW_SHOWNORMAL);
    UpdateWindow(created);
    SetForegroundWindow(created);
    EmitSceneEvent(created, NativeWindowEventKind::create);
    EmitSceneEvent(created, NativeWindowEventKind::show);
    EmitSceneEvent(created, NativeWindowEventKind::foreground);
    return true;
}

void ThemeConsoleWindow::EmitSceneEvent(HWND                  hWnd,
                                        NativeWindowEventKind kind) const
{
    if (hWnd != nullptr && callbacks_.onSceneWindowEvent)
        callbacks_.onSceneWindowEvent(hWnd, kind);
}

void ThemeConsoleWindow::SyncFromExternalState() noexcept
{
    startupEnabled_ = IsStartupShortcutEnabled();
    if (isOpen())
        InvalidateRect(hwnd_, nullptr, FALSE);
}

void ThemeConsoleWindow::CloseWithoutRollback() noexcept
{
    if (isOpen())
    {
        committed_ = true;
        DestroyWindow(hwnd_);
    }
}

void ThemeConsoleWindow::NotifyUpdateChecking()
{
    updateChecking_ = true;
    if (isOpen() && callbacks_.liveSettings != nullptr)
    {
        ShowReaction(presenter_.reactToEvent(
            yuki::CharacterTriggerEvent::updateChecking,
            *callbacks_.liveSettings,
            startupEnabled_));
    }
}

void ThemeConsoleWindow::NotifyUpdateResult(const WideUpdateCheckResult &result,
                                             std::string_view speechOverrideUtf8)
{
    updateChecking_ = false;
    const bool hasUpdate = result.status == yuki::UpdateCheckStatus::updateAvailable;
    foundUpdateTag_ = hasUpdate ? result.latestTag : std::wstring{};
    if (!isOpen() || callbacks_.liveSettings == nullptr)
        return;

    auto event = yuki::CharacterTriggerEvent::updateNetworkError;
    if (hasUpdate)
        event = yuki::CharacterTriggerEvent::updateFound;
    else if (result.status == yuki::UpdateCheckStatus::upToDate)
        event = yuki::CharacterTriggerEvent::updateUpToDate;
    auto reaction = presenter_.reactToEvent(event, *callbacks_.liveSettings,
                                           startupEnabled_, result.latestTagUtf8);
    if (!speechOverrideUtf8.empty())
        reaction.textUtf8 = speechOverrideUtf8;
    ShowReaction(reaction);
}

bool ThemeConsoleWindow::EnsureWindowClass(HINSTANCE hInstance)
{
    static ATOM registeredAtom = 0;
    if (registeredAtom != 0)
        return true;

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = &ThemeConsoleWindow::StaticWndProc;
    wc.hInstance     = hInstance;
    wc.hIcon         = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_SNOW));
    wc.hIconSm       = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_SMALL));
    wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kWindowClassName;
    registeredAtom   = RegisterClassExW(&wc);
    return registeredAtom != 0;
}

LRESULT CALLBACK ThemeConsoleWindow::StaticWndProc(HWND   hWnd,
                                                   UINT   msg,
                                                   WPARAM wParam,
                                                   LPARAM lParam)
{
    ThemeConsoleWindow *self = nullptr;
    if (msg == WM_NCCREATE)
    {
        const auto *cs = reinterpret_cast<const CREATESTRUCTW *>(lParam);
        self           = static_cast<ThemeConsoleWindow *>(cs->lpCreateParams);
        SetWindowLongPtrW(
            hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        if (self != nullptr)
            self->hwnd_ = hWnd;
    }
    else
    {
        self = reinterpret_cast<ThemeConsoleWindow *>(
            GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    }

    if (self != nullptr)
        return self->HandleMessage(hWnd, msg, wParam, lParam);
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

D2D1_POINT_2F ThemeConsoleWindow::ClientPixelsToDip(int px,
                                                    int py) const noexcept
{
    const float scale = dpi_ > 0.0f ? (96.0f / dpi_) : 1.0f;
    return D2D1::Point2F(static_cast<float>(px) * scale,
                         static_cast<float>(py) * scale);
}

bool ThemeConsoleWindow::PointInRect(D2D1_POINT_2F pt, D2D1_RECT_F rc) noexcept
{
    return pt.x >= rc.left && pt.x <= rc.right && pt.y >= rc.top &&
           pt.y <= rc.bottom;
}

D2D1_RECT_F ThemeConsoleWindow::CheckUpdateBtnRect() noexcept
{
    return D2D1::RectF(324.0f, 40.5f, 404.0f, 61.5f);
}
D2D1_RECT_F ThemeConsoleWindow::ThemeBtnRect() noexcept
{
    return D2D1::RectF(440.0f, 24.0f, 506.0f, 52.0f);
}
D2D1_RECT_F ThemeConsoleWindow::PauseBtnRect() noexcept
{
    return D2D1::RectF(512.0f, 24.0f, 592.0f, 52.0f);
}
D2D1_RECT_F ThemeConsoleWindow::MinBtnRect() noexcept
{
    return D2D1::RectF(600.0f, 24.0f, 628.0f, 52.0f);
}
D2D1_RECT_F ThemeConsoleWindow::CloseBtnRect() noexcept
{
    return D2D1::RectF(634.0f, 24.0f, 662.0f, 52.0f);
}
D2D1_RECT_F ThemeConsoleWindow::SwatchCardRect(int index) noexcept
{
    const float left = (index == 0) ? 24.0f : 350.0f;
    return D2D1::RectF(left, 118.0f, left + 310.0f, 198.0f);
}
D2D1_RECT_F ThemeConsoleWindow::BackdropPillRect() noexcept
{
    return D2D1::RectF(494.0f, 87.0f, 660.0f, 111.0f);
}
D2D1_RECT_F ThemeConsoleWindow::BackdropSegmentRect(int index) noexcept
{
    const float left = 496.0f + static_cast<float>(index) * 54.0f;
    return D2D1::RectF(left, 89.0f, left + 54.0f, 109.0f);
}
float ThemeConsoleWindow::SliderRowCenterY(int index) noexcept
{
    constexpr std::array<float, 5> kCenters = {
        262.0f, 300.0f, 338.0f, 386.0f, 424.0f};
    return kCenters[static_cast<std::size_t>(std::clamp(index, 0, 4))];
}
D2D1_RECT_F ThemeConsoleWindow::SliderPillRect(int index) noexcept
{
    const float cy = SliderRowCenterY(index);
    return D2D1::RectF(104.0f, cy - 10.5f, 316.0f, cy + 10.5f);
}
D2D1_RECT_F ThemeConsoleWindow::SliderHitRect(int index) noexcept
{
    const float cy = SliderRowCenterY(index);
    return D2D1::RectF(98.0f, cy - 15.0f, 322.0f, cy + 15.0f);
}
float ThemeConsoleWindow::ToggleRowCenterY(int index) noexcept
{
    constexpr std::array<float, 6> kCenters = {
        256.0f, 288.0f, 320.0f, 352.0f, 384.0f, 424.0f};
    return kCenters[static_cast<std::size_t>(index)];
}
D2D1_RECT_F ThemeConsoleWindow::TogglePillRect(int index) noexcept
{
    const float cy = ToggleRowCenterY(index);
    return D2D1::RectF(618.0f, cy - 10.5f, 658.0f, cy + 10.5f);
}
D2D1_RECT_F ThemeConsoleWindow::ToggleRowHitRect(int index) noexcept
{
    const float cy = ToggleRowCenterY(index);
    return D2D1::RectF(420.0f, cy - 13.5f, 660.0f, cy + 13.5f);
}
D2D1_RECT_F ThemeConsoleWindow::SpeechBubbleRect() noexcept
{
    return D2D1::RectF(89.0f, 456.0f, 314.0f, 510.0f);
}
D2D1_RECT_F ThemeConsoleWindow::ResetBtnRect() noexcept
{
    return D2D1::RectF(320.0f, 466.0f, 396.0f, 500.0f);
}
D2D1_RECT_F ThemeConsoleWindow::ClearSnowBtnRect() noexcept
{
    return D2D1::RectF(400.0f, 466.0f, 476.0f, 500.0f);
}
D2D1_RECT_F ThemeConsoleWindow::CancelBtnRect() noexcept
{
    return D2D1::RectF(484.0f, 464.0f, 548.0f, 502.0f);
}
D2D1_RECT_F ThemeConsoleWindow::SaveBtnRect() noexcept
{
    return D2D1::RectF(556.0f, 464.0f, 660.0f, 502.0f);
}
D2D1_RECT_F ThemeConsoleWindow::YukiPeekRect() noexcept
{
    return D2D1::RectF(16.0f, 450.0f, 80.0f, 516.0f);
}

ThemeConsoleWindow::HitZone ThemeConsoleWindow::HitTestDip(
    D2D1_POINT_2F pt) const noexcept
{
    if (PointInRect(pt, CloseBtnRect()))
        return HitZone::closeBtn;
    if (PointInRect(pt, MinBtnRect()))
        return HitZone::minBtn;
    if (PointInRect(pt, PauseBtnRect()))
        return HitZone::pauseBtn;
    if (PointInRect(pt, ThemeBtnRect()))
        return HitZone::themeBtn;
    if (PointInRect(pt, CheckUpdateBtnRect()))
        return HitZone::checkUpdateBtn;

    for (int i = 0; i < 3; ++i)
    {
        if (PointInRect(pt, BackdropSegmentRect(i)))
        {
            return static_cast<HitZone>(static_cast<int>(HitZone::backdropAuto) +
                                        i);
        }
    }
    for (int i = 0; i < 2; ++i)
    {
        if (PointInRect(pt, SwatchCardRect(i)))
            return static_cast<HitZone>(static_cast<int>(HitZone::card0) + i);
    }
    for (int i = 0; i < 5; ++i)
    {
        if (PointInRect(pt, SliderHitRect(i)))
            return static_cast<HitZone>(static_cast<int>(HitZone::slider0) + i);
    }
    for (int i = 0; i < 6; ++i)
    {
        if (PointInRect(pt, ToggleRowHitRect(i)))
            return static_cast<HitZone>(static_cast<int>(HitZone::toggleFrontSnow) + i);
    }

    if (PointInRect(pt, ResetBtnRect()))
        return HitZone::btnReset;
    if (PointInRect(pt, ClearSnowBtnRect()))
        return HitZone::btnClearSnow;
    if (PointInRect(pt, CancelBtnRect()))
        return HitZone::btnCancel;
    if (PointInRect(pt, SaveBtnRect()))
        return HitZone::btnSave;
    if (PointInRect(pt, YukiPeekRect()) || PointInRect(pt, SpeechBubbleRect()))
        return HitZone::yukiPeek;

    return HitZone::none;
}

void ThemeConsoleWindow::ShowReaction(const yuki::CharacterReaction &reaction)
{
    if (!reaction.hasMessage)
        return;
    const std::wstring wide = Utf8ToWideString(reaction.textUtf8);
    ShowBriefToast(wide.c_str(), reaction.durationMs, reaction.bounce);
}

void ThemeConsoleWindow::ShowBriefToast(const wchar_t *msg,
                                        ULONGLONG      durationMs,
                                        bool           withBounce)
{
    toastText_       = msg != nullptr ? msg : L"";
    toastExpireTick_ = GetTickCount64() + durationMs;
    if (withBounce)
        peekBounceTick_ = GetTickCount64();
    SetTimer(hwnd_, kAnimTimerId, 16, nullptr);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

float ThemeConsoleWindow::GetSliderNormalized(int index) const noexcept
{
    if (callbacks_.liveSettings == nullptr)
        return 0.5f;
    return yuki::ConsolePresenter::sliderToNormalized(
        callbacks_.liveSettings->snow, SliderKindFromIndex(index));
}

void ThemeConsoleWindow::SetSliderFromDipX(int index, float dipX)
{
    if (callbacks_.liveSettings == nullptr)
        return;
    const D2D1_RECT_F pill   = SliderPillRect(index);
    const float       trackL = pill.left + 10.0f;
    const float       trackR = pill.right - 10.0f;
    const float       t =
        std::clamp((dipX - trackL) / (trackR - trackL), 0.0f, 1.0f);

    const yuki::CharacterReaction reaction =
        presenter_.applyNormalizedSlider(
            callbacks_.liveSettings->snow, SliderKindFromIndex(index), t);
    if (reaction.hasMessage)
        ShowReaction(reaction);
    if (callbacks_.onLivePreviewChanged)
        callbacks_.onLivePreviewChanged();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void ThemeConsoleWindow::TriggerZoneAction(HitZone zone)
{
    if (callbacks_.liveSettings == nullptr)
        return;
    AppSettings &cfg = *callbacks_.liveSettings;

    switch (zone)
    {
    case HitZone::checkUpdateBtn:
        if (callbacks_.onRequestUpdateCheck)
            callbacks_.onRequestUpdateCheck();
        break;

    case HitZone::themeBtn:
        cfg.lightTheme = !cfg.lightTheme;
        ShowReaction(presenter_.reactToEvent(
            yuki::CharacterTriggerEvent::themeSwitched, cfg, startupEnabled_));
        break;

    case HitZone::pauseBtn:
        cfg.paused = !cfg.paused;
        if (callbacks_.onLivePreviewChanged)
            callbacks_.onLivePreviewChanged();
        ShowReaction(presenter_.reactToEvent(
            yuki::CharacterTriggerEvent::pauseToggled, cfg, startupEnabled_));
        break;

    case HitZone::minBtn:
        hoverZone_   = HitZone::none;
        pressedZone_ = HitZone::none;
        ShowWindow(hwnd_, SW_MINIMIZE);
        return;

    case HitZone::closeBtn:
    case HitZone::btnCancel:
        committed_ = false;
        DestroyWindow(hwnd_);
        return;

    case HitZone::btnSave:
        committed_ = true;
        if (callbacks_.onCommitSave)
            callbacks_.onCommitSave(startupEnabled_);
        DestroyWindow(hwnd_);
        return;

    case HitZone::card0:
    case HitZone::card1: {
        constexpr std::array<DreamyPalette, 2> kPalettes = {
            DreamyPalette::twilightSnowscape,
            DreamyPalette::sakuraBlossom};
        const int idx =
            static_cast<int>(zone) - static_cast<int>(HitZone::card0);
        cfg.snow.palette = kPalettes[static_cast<std::size_t>(idx)];
        if (callbacks_.onLivePreviewChanged)
            callbacks_.onLivePreviewChanged();
        ShowReaction(presenter_.reactToEvent(
            yuki::CharacterTriggerEvent::paletteChanged, cfg, startupEnabled_));
        break;
    }

    case HitZone::backdropAuto:
    case HitZone::backdropDark:
    case HitZone::backdropLight: {
        constexpr std::array<DreamyBackdropMode, 3> kModes = {
            DreamyBackdropMode::autoDetect,
            DreamyBackdropMode::darkBackdrop,
            DreamyBackdropMode::lightBackdrop};
        const int idx =
            static_cast<int>(zone) - static_cast<int>(HitZone::backdropAuto);
        cfg.snow.backdropMode = kModes[static_cast<std::size_t>(idx)];
        if (callbacks_.onLivePreviewChanged)
            callbacks_.onLivePreviewChanged();
        ShowReaction(presenter_.reactToEvent(
            yuki::CharacterTriggerEvent::backdropModeChanged,
            cfg,
            startupEnabled_));
        break;
    }

    case HitZone::toggleFrontSnow:
        cfg.snow.snowInFrontOfWindows = !cfg.snow.snowInFrontOfWindows;
        if (callbacks_.onLivePreviewChanged)
            callbacks_.onLivePreviewChanged();
        ShowReaction(presenter_.reactToEvent(
            yuki::CharacterTriggerEvent::frontSnowToggled, cfg, startupEnabled_));
        break;

    case HitZone::toggleMouse:
        cfg.snow.pointerInteractionEnabled = !cfg.snow.pointerInteractionEnabled;
        if (callbacks_.onLivePreviewChanged)
            callbacks_.onLivePreviewChanged();
        ShowReaction(presenter_.reactToEvent(
            yuki::CharacterTriggerEvent::pointerInteractionToggled, cfg, startupEnabled_));
        break;

    case HitZone::toggleAccum:
        cfg.snow.accumulationEnabled = !cfg.snow.accumulationEnabled;
        if (callbacks_.onLivePreviewChanged)
            callbacks_.onLivePreviewChanged();
        ShowReaction(presenter_.reactToEvent(
            yuki::CharacterTriggerEvent::accumulationToggled, cfg, startupEnabled_));
        break;

    case HitZone::toggleMelt:
        cfg.snow.bottomMeltEnabled = !cfg.snow.bottomMeltEnabled;
        if (callbacks_.onLivePreviewChanged)
            callbacks_.onLivePreviewChanged();
        ShowReaction(presenter_.reactToEvent(
            yuki::CharacterTriggerEvent::bottomMeltToggled, cfg, startupEnabled_));
        break;

    case HitZone::toggleFsPause:
        cfg.pauseOnFullscreen = !cfg.pauseOnFullscreen;
        if (callbacks_.onLivePreviewChanged)
            callbacks_.onLivePreviewChanged();
        ShowReaction(presenter_.reactToEvent(
            yuki::CharacterTriggerEvent::fullscreenAvoidanceToggled,
            cfg,
            startupEnabled_));
        break;

    case HitZone::toggleAutoStart:
        startupEnabled_ = !startupEnabled_;
        ShowReaction(presenter_.reactToEvent(
            yuki::CharacterTriggerEvent::autoStartToggled,
            cfg,
            startupEnabled_));
        break;

    case HitZone::btnReset:
        cfg.snow              = DreamySnowConfig{};
        cfg.pauseOnFullscreen = true;
        if (callbacks_.onLivePreviewChanged)
            callbacks_.onLivePreviewChanged();
        ShowReaction(presenter_.reactToEvent(
            yuki::CharacterTriggerEvent::defaultsRestored,
            cfg,
            startupEnabled_));
        break;

    case HitZone::btnClearSnow:
        if (callbacks_.onClearSnow)
            callbacks_.onClearSnow();
        ShowReaction(presenter_.reactToEvent(
            yuki::CharacterTriggerEvent::snowCleared, cfg, startupEnabled_));
        break;

    case HitZone::yukiPeek:
        ShowReaction(presenter_.reactToEvent(
            yuki::CharacterTriggerEvent::peekTapped, cfg, startupEnabled_));
        break;

    default:
        break;
    }
}

LRESULT ThemeConsoleWindow::HandleMessage(HWND   hWnd,
                                          UINT   msg,
                                          WPARAM wParam,
                                          LPARAM lParam)
{
    switch (msg)
    {
    case WM_NCCALCSIZE:
        if (wParam == TRUE)
            return 0;
        return DefWindowProcW(hWnd, msg, wParam, lParam);

    case WM_NCACTIVATE:
        return TRUE;

    case WM_ERASEBKGND:
        return 1;

    case WM_DPICHANGED: {
        const UINT newDpi = HIWORD(wParam);
        dpi_              = newDpi >= 96U ? static_cast<float>(newDpi) : 96.0f;
        const auto *suggested = reinterpret_cast<const RECT *>(lParam);
        if (suggested != nullptr)
        {
            SetWindowPos(hWnd,
                         nullptr,
                         suggested->left,
                         suggested->top,
                         suggested->right - suggested->left,
                         suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (renderTarget_)
        {
            RECT rc{};
            GetClientRect(hWnd, &rc);
            renderTarget_->SetDpi(dpi_, dpi_);
            (void)renderTarget_->Resize(D2D1::SizeU(
                static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left)),
                static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top))));
        }
        InvalidateRect(hWnd, nullptr, FALSE);
        return 0;
    }

    case WM_SHOWWINDOW:
        if (wParam == FALSE)
            EmitSceneEvent(hWnd, NativeWindowEventKind::hide);
        break;

    case WM_ACTIVATE:
        EmitSceneEvent(hWnd,
                       LOWORD(wParam) != WA_INACTIVE
                           ? NativeWindowEventKind::foreground
                           : NativeWindowEventKind::reorder);
        break;

    case WM_WINDOWPOSCHANGED: {
        const auto *pos = reinterpret_cast<const WINDOWPOS *>(lParam);
        if (pos != nullptr)
        {
            if ((pos->flags & SWP_HIDEWINDOW) != 0)
                EmitSceneEvent(hWnd, NativeWindowEventKind::hide);
            if ((pos->flags & (SWP_NOMOVE | SWP_NOSIZE)) !=
                (SWP_NOMOVE | SWP_NOSIZE))
            {
                EmitSceneEvent(hWnd, NativeWindowEventKind::location);
            }
            if ((pos->flags & SWP_NOZORDER) == 0)
                EmitSceneEvent(hWnd, NativeWindowEventKind::reorder);
        }
        return DefWindowProcW(hWnd, msg, wParam, lParam);
    }

    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED)
        {
            if (!wasMinimized_)
            {
                wasMinimized_ = true;
                EmitSceneEvent(hWnd, NativeWindowEventKind::minimize);
            }
        }
        else
        {
            if (wasMinimized_)
            {
                wasMinimized_ = false;
                EmitSceneEvent(hWnd, NativeWindowEventKind::restore);
            }
            if (renderTarget_)
            {
                const UINT w = std::max<UINT>(1U, LOWORD(lParam));
                const UINT h = std::max<UINT>(1U, HIWORD(lParam));
                (void)renderTarget_->Resize(D2D1::SizeU(w, h));
                InvalidateRect(hWnd, nullptr, FALSE);
            }
        }
        return 0;

    case WM_NCHITTEST: {
        POINT screenPt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        POINT clientPt = screenPt;
        ScreenToClient(hWnd, &clientPt);
        const D2D1_POINT_2F dipPt = ClientPixelsToDip(clientPt.x, clientPt.y);
        if (dipPt.y >= 0.0f && dipPt.y <= 76.0f &&
            HitTestDip(dipPt) == HitZone::none)
        {
            return HTCAPTION;
        }
        return HTCLIENT;
    }

    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT)
        {
            SetCursor(LoadCursorW(
                nullptr, hoverZone_ != HitZone::none ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;

    case WM_ENTERSIZEMOVE:
        EmitSceneEvent(hWnd, NativeWindowEventKind::moveSizeStart);
        if (callbacks_.onModalDragState)
            callbacks_.onModalDragState(true);
        return 0;

    case WM_EXITSIZEMOVE:
        EmitSceneEvent(hWnd, NativeWindowEventKind::moveSizeEnd);
        if (callbacks_.onModalDragState)
            callbacks_.onModalDragState(false);
        return 0;

    case WM_MOUSEMOVE: {
        if (!trackingMouse_)
        {
            TRACKMOUSEEVENT tme{};
            tme.cbSize    = sizeof(tme);
            tme.dwFlags   = TME_LEAVE;
            tme.hwndTrack = hWnd;
            if (TrackMouseEvent(&tme) != FALSE)
                trackingMouse_ = true;
        }
        const D2D1_POINT_2F pt =
            ClientPixelsToDip(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        if (dragSlider_ >= 0)
        {
            SetSliderFromDipX(dragSlider_, pt.x);
            return 0;
        }
        const HitZone nextHover = HitTestDip(pt);
        if (nextHover != hoverZone_)
        {
            hoverZone_ = nextHover;
            InvalidateRect(hWnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        trackingMouse_ = false;
        if (hoverZone_ != HitZone::none && dragSlider_ < 0)
        {
            hoverZone_ = HitZone::none;
            InvalidateRect(hWnd, nullptr, FALSE);
        }
        return 0;

    case WM_LBUTTONDOWN: {
        SetFocus(hWnd);
        const D2D1_POINT_2F pt =
            ClientPixelsToDip(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        const HitZone hit = HitTestDip(pt);
        if (hit >= HitZone::slider0 && hit <= HitZone::slider4)
        {
            dragSlider_ =
                static_cast<int>(hit) - static_cast<int>(HitZone::slider0);
            SetCapture(hWnd);
            SetSliderFromDipX(dragSlider_, pt.x);
            return 0;
        }
        pressedZone_ = hit;
        if (pressedZone_ != HitZone::none)
            InvalidateRect(hWnd, nullptr, FALSE);
        return 0;
    }

    case WM_LBUTTONUP: {
        if (dragSlider_ >= 0)
        {
            dragSlider_ = -1;
            ReleaseCapture();
            InvalidateRect(hWnd, nullptr, FALSE);
            return 0;
        }
        const D2D1_POINT_2F pt =
            ClientPixelsToDip(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        const HitZone released   = HitTestDip(pt);
        const HitZone wasPressed = pressedZone_;
        pressedZone_             = HitZone::none;
        if (wasPressed != HitZone::none && released == wasPressed)
            TriggerZoneAction(released);
        else if (isOpen())
            InvalidateRect(hWnd, nullptr, FALSE);
        return 0;
    }

    case WM_MOUSEWHEEL: {
        POINT screenPt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(hWnd, &screenPt);
        const D2D1_POINT_2F pt  = ClientPixelsToDip(screenPt.x, screenPt.y);
        const HitZone       hit = HitTestDip(pt);
        if (hit >= HitZone::slider0 && hit <= HitZone::slider4)
        {
            const int idx =
                static_cast<int>(hit) - static_cast<int>(HitZone::slider0);
            const short       wheelDelta = GET_WHEEL_DELTA_WPARAM(wParam);
            const D2D1_RECT_F pill       = SliderPillRect(idx);
            const float       trackL     = pill.left + 10.0f;
            const float       trackR     = pill.right - 10.0f;
            const float       curT       = GetSliderNormalized(idx);
            const float       stepT      = wheelDelta > 0 ? 0.025f : -0.025f;
            SetSliderFromDipX(idx,
                              trackL + std::clamp(curT + stepT, 0.0f, 1.0f) *
                                           (trackR - trackL));
            return 0;
        }
        break;
    }

    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE)
        {
            TriggerZoneAction(HitZone::btnCancel);
            return 0;
        }
        if (wParam == VK_RETURN)
        {
            TriggerZoneAction(HitZone::btnSave);
            return 0;
        }
        break;

    case WM_TIMER:
        if (wParam == kStatusTimerId)
        {
            if (!IsIconic(hWnd))
                InvalidateRect(hWnd, nullptr, FALSE);
            return 0;
        }
        if (wParam == kAnimTimerId)
        {
            const ULONGLONG now = GetTickCount64();
            const bool      bounceActive =
                peekBounceTick_ != 0 && (now - peekBounceTick_ < 340ULL);
            const bool toastActive =
                toastExpireTick_ != 0 && now < toastExpireTick_;
            if (!toastActive && !toastText_.empty())
            {
                toastText_.clear();
                toastExpireTick_ = 0;
                const bool isPaused = callbacks_.liveSettings != nullptr &&
                                      callbacks_.liveSettings->paused;
                presenter_.setExpression(
                    isPaused ? yuki::CharacterExpression::sleepy
                             : yuki::CharacterExpression::calm);
            }
            if (!bounceActive && peekBounceTick_ != 0)
                peekBounceTick_ = 0;
            if (!bounceActive && !toastActive)
                KillTimer(hWnd, kAnimTimerId);
            InvalidateRect(hWnd, nullptr, FALSE);
            return 0;
        }
        break;

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hWnd, &ps);
        if (!IsIconic(hWnd))
            RenderConsole(hWnd);
        EndPaint(hWnd, &ps);
        return 0;
    }

    case WM_CLOSE:
        committed_ = false;
        DestroyWindow(hWnd);
        return 0;

    case WM_DESTROY:
        hwnd_ = nullptr;
        KillTimer(hWnd, kStatusTimerId);
        KillTimer(hWnd, kAnimTimerId);
        EmitSceneEvent(hWnd, NativeWindowEventKind::hide);
        EmitSceneEvent(hWnd, NativeWindowEventKind::destroy);
        if (callbacks_.onModalDragState)
            callbacks_.onModalDragState(false);
        if (!committed_ && callbacks_.onCancelRollback)
            callbacks_.onCancelRollback();
        DiscardDeviceResources();
        return 0;

    case WM_NCDESTROY:
        SetWindowLongPtrW(hWnd, GWLP_USERDATA, 0);
        hwnd_ = nullptr;
        return DefWindowProcW(hWnd, msg, wParam, lParam);

    default:
        break;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

bool ThemeConsoleWindow::EnsureSharedFactories()
{
    if (!d2dFactory_)
    {
        if (FAILED(D2D1CreateFactory(
                D2D1_FACTORY_TYPE_SINGLE_THREADED,
                __uuidof(ID2D1Factory),
                nullptr,
                reinterpret_cast<void **>(d2dFactory_.GetAddressOf()))))
        {
            return false;
        }
    }
    if (!dwriteFactory_)
    {
        if (FAILED(DWriteCreateFactory(
                DWRITE_FACTORY_TYPE_SHARED,
                __uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown **>(dwriteFactory_.GetAddressOf()))))
        {
            return false;
        }
    }
    if (!wicFactory_)
    {
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory,
                                    nullptr,
                                    CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&wicFactory_))))
        {
            return false;
        }
    }
    return EnsureTextFormats();
}

bool ThemeConsoleWindow::EnsureTextFormats()
{
    if (fmtTitle_)
        return true;

    const wchar_t *uiFont = L"Microsoft YaHei UI";
    auto makeFmt = [&](float                                      size,
                       DWRITE_FONT_WEIGHT                         weight,
                       DWRITE_TEXT_ALIGNMENT                      hAlign,
                       Microsoft::WRL::ComPtr<IDWriteTextFormat> &out) {
        if (FAILED(dwriteFactory_->CreateTextFormat(uiFont,
                                                    nullptr,
                                                    weight,
                                                    DWRITE_FONT_STYLE_NORMAL,
                                                    DWRITE_FONT_STRETCH_NORMAL,
                                                    size,
                                                    L"zh-CN",
                                                    &out)))
        {
            return false;
        }
        (void)out->SetTextAlignment(hAlign);
        (void)out->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        (void)out->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        return true;
    };

    const bool ok =
        makeFmt(17.5f,
                DWRITE_FONT_WEIGHT_BOLD,
                DWRITE_TEXT_ALIGNMENT_LEADING,
                fmtTitle_) &&
        makeFmt(12.0f,
                DWRITE_FONT_WEIGHT_NORMAL,
                DWRITE_TEXT_ALIGNMENT_LEADING,
                fmtSub_) &&
        makeFmt(11.5f,
                DWRITE_FONT_WEIGHT_NORMAL,
                DWRITE_TEXT_ALIGNMENT_LEADING,
                fmtSpeech_) &&
        makeFmt(14.0f,
                DWRITE_FONT_WEIGHT_SEMI_BOLD,
                DWRITE_TEXT_ALIGNMENT_LEADING,
                fmtSection_) &&
        makeFmt(12.5f,
                DWRITE_FONT_WEIGHT_NORMAL,
                DWRITE_TEXT_ALIGNMENT_LEADING,
                fmtLabel_) &&
        makeFmt(12.5f,
                DWRITE_FONT_WEIGHT_MEDIUM,
                DWRITE_TEXT_ALIGNMENT_TRAILING,
                fmtValueRight_) &&
        makeFmt(12.5f,
                DWRITE_FONT_WEIGHT_MEDIUM,
                DWRITE_TEXT_ALIGNMENT_CENTER,
                fmtBtnCenter_) &&
        makeFmt(13.0f,
                DWRITE_FONT_WEIGHT_BOLD,
                DWRITE_TEXT_ALIGNMENT_CENTER,
                fmtBtnBold_) &&
        makeFmt(11.0f,
                DWRITE_FONT_WEIGHT_MEDIUM,
                DWRITE_TEXT_ALIGNMENT_CENTER,
                fmtMicroCenter_);
    if (ok)
    {
        (void)fmtSpeech_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
        if (SUCCEEDED(dwriteFactory_->CreateEllipsisTrimmingSign(fmtSub_.Get(),
                                                                 &ellipsis)))
        {
            DWRITE_TRIMMING trim{};
            trim.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
            (void)fmtSub_->SetTrimming(&trim, ellipsis.Get());
        }
    }
    return ok;
}

Microsoft::WRL::ComPtr<ID2D1Bitmap> ThemeConsoleWindow::LoadBitmapAsset(
    int            resourceId,
    const wchar_t *externalName)
{
    Microsoft::WRL::ComPtr<ID2D1Bitmap> result;
    if (!wicFactory_ || !renderTarget_)
        return result;

    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    const std::filesystem::path exeDir = CurrentExecutablePath().parent_path();
    if (!exeDir.empty() && externalName != nullptr)
    {
        const std::filesystem::path extFile = exeDir / L"assets" / externalName;
        std::error_code             ec;
        if (std::filesystem::exists(extFile, ec) && !ec)
        {
            (void)wicFactory_->CreateDecoderFromFilename(
                extFile.c_str(),
                nullptr,
                GENERIC_READ,
                WICDecodeMetadataCacheOnLoad,
                &decoder);
        }
    }

    std::vector<BYTE>                  resCopy;
    Microsoft::WRL::ComPtr<IWICStream> memStream;
    if (!decoder && hInstance_ != nullptr)
    {
        const HRSRC hRes = FindResourceW(
            hInstance_, MAKEINTRESOURCEW(resourceId), RT_RCDATA);
        if (hRes != nullptr)
        {
            const DWORD   resSize = SizeofResource(hInstance_, hRes);
            const HGLOBAL hGlob   = LoadResource(hInstance_, hRes);
            const void   *rawPtr =
                hGlob != nullptr ? LockResource(hGlob) : nullptr;
            if (rawPtr != nullptr && resSize > 0)
            {
                resCopy.assign(static_cast<const BYTE *>(rawPtr),
                               static_cast<const BYTE *>(rawPtr) + resSize);
                if (SUCCEEDED(wicFactory_->CreateStream(&memStream)) &&
                    SUCCEEDED(memStream->InitializeFromMemory(
                        resCopy.data(), static_cast<DWORD>(resCopy.size()))))
                {
                    (void)wicFactory_->CreateDecoderFromStream(
                        memStream.Get(),
                        nullptr,
                        WICDecodeMetadataCacheOnLoad,
                        &decoder);
                }
            }
        }
    }
    if (!decoder)
        return result;

    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)))
        return result;

    Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
    if (FAILED(wicFactory_->CreateFormatConverter(&converter)))
        return result;

    if (FAILED(converter->Initialize(frame.Get(),
                                     GUID_WICPixelFormat32bppPBGRA,
                                     WICBitmapDitherTypeNone,
                                     nullptr,
                                     0.0,
                                     WICBitmapPaletteTypeMedianCut)))
    {
        return result;
    }

    (void)renderTarget_->CreateBitmapFromWicBitmap(
        converter.Get(), nullptr, &result);
    return result;
}

bool ThemeConsoleWindow::EnsureDeviceResources(HWND hWnd)
{
    if (!EnsureSharedFactories())
        return false;
    if (renderTarget_)
        return true;

    RECT rc{};
    GetClientRect(hWnd, &rc);
    const UINT w = static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left));
    const UINT h = static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top));

    D2D1_RENDER_TARGET_PROPERTIES rtProps = D2D1::RenderTargetProperties();
    rtProps.dpiX                          = dpi_;
    rtProps.dpiY                          = dpi_;
    rtProps.pixelFormat = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                                            D2D1_ALPHA_MODE_IGNORE);

    if (FAILED(d2dFactory_->CreateHwndRenderTarget(
            rtProps,
            D2D1::HwndRenderTargetProperties(hWnd, D2D1::SizeU(w, h)),
            &renderTarget_)))
    {
        return false;
    }

    renderTarget_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    if (FAILED(renderTarget_->CreateSolidColorBrush(
            D2D1::ColorF(1.0f, 1.0f, 1.0f), &brush_)))
    {
        DiscardDeviceResources();
        return false;
    }

    bmpHairpin_  = LoadBitmapAsset(IDR_PNG_HAIRPIN, L"hairpin_badge.png");
    bmpYukiPeek_ = LoadBitmapAsset(IDR_PNG_YUKI_PEEK, L"yuki_peek_left.png");
    bmpExprSmile_ = LoadBitmapAsset(IDR_PNG_YUKI_SMILE, L"yuki_expr_smile.png");
    bmpExprPout_ = LoadBitmapAsset(IDR_PNG_YUKI_POUT, L"yuki_expr_pout.png");
    bmpExprDeadpan_ = LoadBitmapAsset(IDR_PNG_YUKI_DEADPAN, L"yuki_expr_deadpan.png");
    return true;
}

void ThemeConsoleWindow::DiscardDeviceResources() noexcept
{
    bmpHairpin_.Reset();
    bmpYukiPeek_.Reset();
    bmpExprSmile_.Reset();
    bmpExprPout_.Reset();
    bmpExprDeadpan_.Reset();
    brush_.Reset();
    renderTarget_.Reset();
}

D2D1_COLOR_F ThemeConsoleWindow::Hex(std::uint32_t rgb, float alpha) noexcept
{
    return D2D1::ColorF(static_cast<float>((rgb >> 16) & 0xFFU) / 255.0f,
                        static_cast<float>((rgb >> 8) & 0xFFU) / 255.0f,
                        static_cast<float>(rgb & 0xFFU) / 255.0f,
                        alpha);
}

void ThemeConsoleWindow::DrawSwatchGradient(D2D1_RECT_F   stripRc,
                                            std::uint32_t cLeft,
                                            std::uint32_t cRight,
                                            DreamyPalette palette)
{
    D2D1_GRADIENT_STOP stops[2]{};
    stops[0].position = 0.0f;
    stops[0].color    = Hex(cLeft);
    stops[1].position = 1.0f;
    stops[1].color    = Hex(cRight);

    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> stopCol;
    if (FAILED(renderTarget_->CreateGradientStopCollection(
            stops, 2, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &stopCol)))
    {
        return;
    }
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> grad;
    if (FAILED(renderTarget_->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(
                D2D1::Point2F(stripRc.left, stripRc.top),
                D2D1::Point2F(stripRc.right, stripRc.bottom)),
            stopCol.Get(),
            &grad)))
    {
        return;
    }
    renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(stripRc, 6.5f, 6.5f),
                                        grad.Get());

    const float sw = stripRc.right - stripRc.left;
    const float sh = stripRc.bottom - stripRc.top;

    if (palette == DreamyPalette::sakuraBlossom)
    {
        // Panoramic sakura banner: 5 tilted two-tone sakura petals + subtle blush blossom-blanket strip
        struct PetalSpot
        {
            float rx;
            float ry;
            float deg;
            float scale;
            bool  bright;
        };
        constexpr std::array<PetalSpot, 5> kBannerPetals = {
            {{0.14f, 0.38f, -28.0f, 1.05f, true},
             {0.31f, 0.62f, 22.0f, 0.88f, false},
             {0.51f, 0.32f, -15.0f, 1.15f, true},
             {0.71f, 0.54f, 34.0f, 0.96f, false},
             {0.87f, 0.35f, -38.0f, 0.82f, true}}};
        for (const PetalSpot &p : kBannerPetals)
        {
            const float px = stripRc.left + sw * p.rx;
            const float py = stripRc.top + sh * p.ry;
            renderTarget_->SetTransform(
                D2D1::Matrix3x2F::Rotation(p.deg, D2D1::Point2F(px, py)));
            brush_->SetColor(Hex(p.bright ? 0xFFE6F0 : 0xFFAEC8, 0.94f));
            renderTarget_->FillEllipse(
                D2D1::Ellipse(D2D1::Point2F(px, py),
                              3.6f * p.scale,
                              6.0f * p.scale),
                brush_.Get());
        }
        renderTarget_->SetTransform(D2D1::Matrix3x2F::Identity());
        brush_->SetColor(Hex(0xFFD6E5, 0.52f));
        renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(
                D2D1::RectF(stripRc.left + 8.0f, stripRc.bottom - 5.5f,
                            stripRc.right - 8.0f, stripRc.bottom - 1.5f),
                2.0f,
                2.0f),
            brush_.Get());
        return;
    }

    // Panoramic twilight snow banner: multi-depth snow dots + miniature 6-arm white feather crystal + bottom drift
    struct Dot
    {
        float rx;
        float ry;
        float r;
        float a;
    };
    constexpr std::array<Dot, 6> kDots = {{{0.11f, 0.34f, 1.9f, 0.90f},
                                           {0.26f, 0.68f, 1.2f, 0.62f},
                                           {0.42f, 0.28f, 1.4f, 0.78f},
                                           {0.58f, 0.62f, 2.2f, 0.94f},
                                           {0.72f, 0.32f, 1.3f, 0.72f},
                                           {0.91f, 0.56f, 1.6f, 0.80f}}};
    for (const Dot &d : kDots)
    {
        brush_->SetColor(Hex(0xFFFFFF, d.a));
        renderTarget_->FillEllipse(
            D2D1::Ellipse(
                D2D1::Point2F(stripRc.left + sw * d.rx, stripRc.top + sh * d.ry),
                d.r,
                d.r),
            brush_.Get());
    }
    const D2D1_POINT_2F cr =
        D2D1::Point2F(stripRc.left + sw * 0.82f, stripRc.top + sh * 0.44f);
    brush_->SetColor(Hex(0xEEF6FF, 0.92f));
    for (int i = 0; i < 3; ++i)
    {
        const float a  = static_cast<float>(i) * 1.04719755f;
        const float dx = std::cos(a) * 6.5f;
        const float dy = std::sin(a) * 6.5f;
        renderTarget_->DrawLine(D2D1::Point2F(cr.x - dx, cr.y - dy),
                                D2D1::Point2F(cr.x + dx, cr.y + dy),
                                brush_.Get(),
                                1.2f);
    }
    brush_->SetColor(Hex(0xE8F2FC, 0.48f));
    renderTarget_->FillRoundedRectangle(
        D2D1::RoundedRect(
            D2D1::RectF(stripRc.left + 8.0f, stripRc.bottom - 5.5f,
                        stripRc.right - 8.0f, stripRc.bottom - 1.5f),
            2.0f,
            2.0f),
        brush_.Get());
}

void ThemeConsoleWindow::DrawCheckmark(D2D1_POINT_2F center,
                                       float         scale,
                                       D2D1_COLOR_F  color,
                                       float         stroke)
{
    brush_->SetColor(color);
    const D2D1_POINT_2F p0 =
        D2D1::Point2F(center.x - 4.5f * scale, center.y + 0.3f * scale);
    const D2D1_POINT_2F p1 =
        D2D1::Point2F(center.x - 1.3f * scale, center.y + 3.5f * scale);
    const D2D1_POINT_2F p2 =
        D2D1::Point2F(center.x + 4.8f * scale, center.y - 3.2f * scale);
    renderTarget_->DrawLine(p0, p1, brush_.Get(), stroke);
    renderTarget_->DrawLine(p1, p2, brush_.Get(), stroke);
}

void ThemeConsoleWindow::DrawSpeechBubbleWithLeftTail(D2D1_RECT_F  rc,
                                                      float        radius,
                                                      D2D1_COLOR_F fillCol,
                                                      D2D1_COLOR_F borderCol)
{
    if (!d2dFactory_ || !renderTarget_)
        return;

    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
    if (FAILED(d2dFactory_->CreatePathGeometry(&geo)))
        return;

    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(&sink)))
        return;

    const float r        = std::min(radius, (rc.bottom - rc.top) * 0.45f);
    const float tailTipY = rc.bottom - 14.5f;
    const float tailTopY = tailTipY - 4.8f;
    const float tailBotY = tailTipY + 4.8f;
    const float tailTipX = rc.left - 7.5f;

    sink->BeginFigure(D2D1::Point2F(rc.left + r, rc.top),
                      D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLine(D2D1::Point2F(rc.right - r, rc.top));
    sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(rc.right, rc.top + r),
                                  D2D1::SizeF(r, r),
                                  0.0f,
                                  D2D1_SWEEP_DIRECTION_CLOCKWISE,
                                  D2D1_ARC_SIZE_SMALL));
    sink->AddLine(D2D1::Point2F(rc.right, rc.bottom - r));
    sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(rc.right - r, rc.bottom),
                                  D2D1::SizeF(r, r),
                                  0.0f,
                                  D2D1_SWEEP_DIRECTION_CLOCKWISE,
                                  D2D1_ARC_SIZE_SMALL));
    sink->AddLine(D2D1::Point2F(rc.left + r, rc.bottom));
    sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(rc.left, rc.bottom - r),
                                  D2D1::SizeF(r, r),
                                  0.0f,
                                  D2D1_SWEEP_DIRECTION_CLOCKWISE,
                                  D2D1_ARC_SIZE_SMALL));
    sink->AddLine(D2D1::Point2F(rc.left, tailBotY));
    sink->AddLine(D2D1::Point2F(tailTipX, tailTipY));
    sink->AddLine(D2D1::Point2F(rc.left, tailTopY));
    sink->AddLine(D2D1::Point2F(rc.left, rc.top + r));
    sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(rc.left + r, rc.top),
                                  D2D1::SizeF(r, r),
                                  0.0f,
                                  D2D1_SWEEP_DIRECTION_CLOCKWISE,
                                  D2D1_ARC_SIZE_SMALL));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (FAILED(sink->Close()))
        return;

    brush_->SetColor(fillCol);
    renderTarget_->FillGeometry(geo.Get(), brush_.Get());
    brush_->SetColor(borderCol);
    renderTarget_->DrawGeometry(geo.Get(), brush_.Get(), 1.15f);
}

void ThemeConsoleWindow::RenderConsole(HWND hWnd)
{
    if (!EnsureDeviceResources(hWnd) || callbacks_.liveSettings == nullptr)
        return;

    const AppSettings             &cfg   = *callbacks_.liveSettings;
    const bool                     light = cfg.lightTheme;
    const yuki::ConsoleThemeTokens tok =
        yuki::ConsolePresenter::themeTokens(light);

    const D2D1_COLOR_F bgWin       = Hex(tok.windowBackground);
    const D2D1_COLOR_F borderOuter = Hex(tok.outerBorder);
    const D2D1_COLOR_F dividerCol  = Hex(tok.divider);
    const D2D1_COLOR_F txtPrimary  = Hex(tok.textPrimary);
    const D2D1_COLOR_F txtLabel    = Hex(tok.textLabel);
    const D2D1_COLOR_F txtMuted    = Hex(tok.textMuted);
    const D2D1_COLOR_F mintAccent  = Hex(tok.accentPrimary);
    const D2D1_COLOR_F sliderPill  = Hex(tok.sliderPill);
    const D2D1_COLOR_F sliderTrack = Hex(tok.sliderTrack);

    renderTarget_->BeginDraw();
    renderTarget_->Clear(bgWin);

    // Header watermark.
    brush_->SetColor(Hex(tok.accentPrimary, 0.07f));
    const auto center = D2D1::Point2F(420.0f, 38.0f);
    for (int arm = 0; arm < 6; ++arm)
    {
        const float angle = static_cast<float>(arm) * 1.04719755f - 1.57079633f;
        const float dx = std::cos(angle);
        const float dy = std::sin(angle);
        renderTarget_->DrawLine(center,
            D2D1::Point2F(center.x + dx * 16.0f, center.y + dy * 16.0f),
            brush_.Get(), 1.5f);
        const auto branch = D2D1::Point2F(center.x + dx * 11.0f,
                                           center.y + dy * 11.0f);
        renderTarget_->DrawLine(branch,
            D2D1::Point2F(branch.x - dx * 3.0f - dy * 4.5f,
                         branch.y - dy * 3.0f + dx * 4.5f), brush_.Get(), 1.5f);
        renderTarget_->DrawLine(branch,
            D2D1::Point2F(branch.x - dx * 3.0f + dy * 4.5f,
                         branch.y - dy * 3.0f - dx * 4.5f), brush_.Get(), 1.5f);
    }

    const D2D1_RECT_F badgeRc = D2D1::RectF(24.0f, 18.0f, 64.0f, 58.0f);
    brush_->SetColor(light ? Hex(0x243835) : Hex(0x1D322F));
    renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(badgeRc, 10.0f, 10.0f),
                                        brush_.Get());
    brush_->SetColor(Hex(0x8FD4BE, 0.28f));
    renderTarget_->DrawRoundedRectangle(
        D2D1::RoundedRect(badgeRc, 10.0f, 10.0f), brush_.Get(), 1.0f);
    if (bmpHairpin_)
    {
        const D2D1_RECT_F icoRc = D2D1::RectF(30.0f, 24.0f, 58.0f, 52.0f);
        renderTarget_->DrawBitmap(bmpHairpin_.Get(),
                                  icoRc,
                                  1.0f,
                                  D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }

    brush_->SetColor(txtPrimary);
    const wchar_t    *titleStr = L"露露叶的雪花执勤台";
    const D2D1_RECT_F titleRc  = D2D1::RectF(76.0f, 15.0f, 460.0f, 40.0f);
    renderTarget_->DrawTextW(titleStr,
                             static_cast<UINT32>(std::wcslen(titleStr)),
                             fmtTitle_.Get(),
                             titleRc,
                             brush_.Get());

    std::wstring subtitle = L"v2.4 · ";
    if (cfg.paused)
    {
        subtitle += L"茶歇待机中（飘雪已暂停）";
    }
    else
    {
        if (callbacks_.queryEngineStats)
        {
            const auto stats = callbacks_.queryEngineStats();
            if (stats.displayCount == 1)
                subtitle += L"单屏 · ";
            else if (stats.displayCount == 2)
                subtitle += L"双屏 · ";
            else
                subtitle += std::to_wstring(stats.displayCount) + L" 屏 · ";
            subtitle += std::to_wstring(stats.airborneFlakeCount) + L" 片 · ";
        }
        subtitle += cfg.snow.snowInFrontOfWindows ? L"窗口前柔化" : L"仅壁纸背景";
    }
    brush_->SetColor(txtMuted);
    const D2D1_RECT_F subRc = D2D1::RectF(76.0f, 41.0f, 318.0f, 61.0f);
    renderTarget_->DrawTextW(subtitle.c_str(),
                             static_cast<UINT32>(subtitle.size()),
                             fmtSub_.Get(),
                             subRc,
                             brush_.Get());

    const D2D1_RECT_F  updRc      = CheckUpdateBtnRect();
    const bool         hasNewVer  = !foundUpdateTag_.empty();
    const bool         updHovered = (hoverZone_ == HitZone::checkUpdateBtn);
    const D2D1_COLOR_F updBg =
        hasNewVer ? (light ? Hex(0xEFE8DD) : Hex(0x272521))
                  : (updHovered ? (light ? Hex(0xE8E0D4) : Hex(0x1F2937))
                                : (light ? Hex(0xEFE8DD, 0.72f)
                                         : Hex(0x18202C, 0.85f)));
    const D2D1_COLOR_F updBd =
        hasNewVer ? Hex(0xCBA65F, 0.78f)
                  : (updHovered ? (light ? Hex(0xBDB09E) : Hex(0x3B4A5E))
                                : (light ? Hex(0xD6C9B8) : Hex(0x283343)));
    const D2D1_COLOR_F updTxt =
        hasNewVer ? (light ? Hex(0x795A26) : Hex(0xCBA65F))
                  : (updHovered ? txtPrimary : txtLabel);
    brush_->SetColor(updBg);
    renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(updRc, 6.0f, 6.0f),
                                        brush_.Get());
    brush_->SetColor(updBd);
    renderTarget_->DrawRoundedRectangle(
        D2D1::RoundedRect(updRc, 6.0f, 6.0f), brush_.Get(), 1.0f);
    brush_->SetColor(updTxt);
    const wchar_t *updLabel =
        updateChecking_ ? L"⟳ 检测中…"
                        : (hasNewVer ? L"✦ 发现新版" : L"↻ 检查更新");
    renderTarget_->DrawTextW(updLabel,
                             static_cast<UINT32>(std::wcslen(updLabel)),
                             fmtMicroCenter_.Get(),
                             updRc,
                             brush_.Get());

    const D2D1_RECT_F themeRc = ThemeBtnRect();
    if (hoverZone_ == HitZone::themeBtn)
    {
        brush_->SetColor(light ? Hex(0xE8E0D4) : Hex(0x1E2633));
        renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(themeRc, 7.0f, 7.0f), brush_.Get());
    }
    brush_->SetColor(txtLabel);
    const wchar_t *themeLabel = light ? L"☀ 奶咖" : L"☾ 冬夜";
    renderTarget_->DrawTextW(themeLabel,
                             static_cast<UINT32>(std::wcslen(themeLabel)),
                             fmtBtnCenter_.Get(),
                             themeRc,
                             brush_.Get());

    const D2D1_RECT_F pauseRc = PauseBtnRect();
    const D2D1_COLOR_F pillBg =
        cfg.paused ? (light ? Hex(0xEFE3CE) : Hex(0x362E20))
                   : (light ? Hex(0xDDF0E9) : Hex(0x1D3731));
    const D2D1_COLOR_F pillBd =
        cfg.paused ? Hex(0xC9A563, 0.65f) : Hex(0x6BC4A8, 0.55f);
    const D2D1_COLOR_F pillTxt =
        cfg.paused ? (light ? Hex(0x8C621E) : Hex(0xF0CE8B))
                   : (light ? Hex(0x1F6B58) : Hex(0xA6EBD5));
    brush_->SetColor(pillBg);
    renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(pauseRc, 8.0f, 8.0f),
                                        brush_.Get());
    brush_->SetColor(pillBd);
    renderTarget_->DrawRoundedRectangle(
        D2D1::RoundedRect(pauseRc, 8.0f, 8.0f),
        brush_.Get(),
        hoverZone_ == HitZone::pauseBtn ? 1.5f : 1.0f);
    brush_->SetColor(pillTxt);
    const wchar_t *pauseStr = cfg.paused ? L"⏸ 已暂停" : L"• 飘雪中";
    renderTarget_->DrawTextW(pauseStr,
                             static_cast<UINT32>(std::wcslen(pauseStr)),
                             fmtBtnCenter_.Get(),
                             pauseRc,
                             brush_.Get());

    const D2D1_RECT_F minRc = MinBtnRect();
    if (hoverZone_ == HitZone::minBtn)
    {
        brush_->SetColor(light ? Hex(0xE6DDD0) : Hex(0x222B3A));
        renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(minRc, 7.0f, 7.0f), brush_.Get());
    }
    brush_->SetColor(hoverZone_ == HitZone::minBtn ? txtPrimary : txtMuted);
    const float minCx = (minRc.left + minRc.right) * 0.5f;
    const float minCy = (minRc.top + minRc.bottom) * 0.5f;
    renderTarget_->DrawLine(D2D1::Point2F(minCx - 5.0f, minCy),
                            D2D1::Point2F(minCx + 5.0f, minCy),
                            brush_.Get(),
                            1.55f);

    const D2D1_RECT_F closeRc = CloseBtnRect();
    if (hoverZone_ == HitZone::closeBtn)
    {
        brush_->SetColor(Hex(0xE05252, 0.22f));
        renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(closeRc, 7.0f, 7.0f), brush_.Get());
    }
    brush_->SetColor(hoverZone_ == HitZone::closeBtn ? Hex(0xF87171) : txtMuted);
    const float closeCx = (closeRc.left + closeRc.right) * 0.5f;
    const float closeCy = (closeRc.top + closeRc.bottom) * 0.5f;
    renderTarget_->DrawLine(D2D1::Point2F(closeCx - 4.8f, closeCy - 4.8f),
                            D2D1::Point2F(closeCx + 4.8f, closeCy + 4.8f),
                            brush_.Get(),
                            1.5f);
    renderTarget_->DrawLine(D2D1::Point2F(closeCx + 4.8f, closeCy - 4.8f),
                            D2D1::Point2F(closeCx - 4.8f, closeCy + 4.8f),
                            brush_.Get(),
                            1.5f);

    brush_->SetColor(dividerCol);
    renderTarget_->DrawLine(D2D1::Point2F(0.0f, 76.5f),
                            D2D1::Point2F(kWindowWidthDip, 76.5f),
                            brush_.Get(),
                            1.0f);

    // 2. Style Swatch Cards (2 Wide Flagship Themes)
    brush_->SetColor(txtPrimary);
    const wchar_t *secStyle = L"飘落风格";
    renderTarget_->DrawTextW(secStyle,
                             static_cast<UINT32>(std::wcslen(secStyle)),
                             fmtSection_.Get(),
                             D2D1::RectF(24.0f, 89.0f, 200.0f, 111.0f),
                             brush_.Get());

    const bool detectedLight =
        callbacks_.queryDetectedLightBackdrop &&
        callbacks_.queryDetectedLightBackdrop();
    const wchar_t *backdropStatus = L"底色 · 自动(深)";
    switch (cfg.snow.backdropMode)
    {
    case DreamyBackdropMode::lightBackdrop:
        backdropStatus = L"底色 · 浅底冰晶";
        break;
    case DreamyBackdropMode::darkBackdrop:
        backdropStatus = L"底色 · 深底珠光";
        break;
    case DreamyBackdropMode::autoDetect:
    default:
        backdropStatus = detectedLight ? L"底色 · 自动(浅)" : L"底色 · 自动(深)";
        break;
    }
    brush_->SetColor(txtMuted);
    renderTarget_->DrawTextW(backdropStatus,
                             static_cast<UINT32>(std::wcslen(backdropStatus)),
                             fmtValueRight_.Get(),
                             D2D1::RectF(330.0f, 89.0f, 486.0f, 111.0f),
                             brush_.Get());

    const D2D1_RECT_F backdropPill = BackdropPillRect();
    brush_->SetColor(sliderPill);
    renderTarget_->FillRoundedRectangle(
        D2D1::RoundedRect(backdropPill, 12.0f, 12.0f), brush_.Get());
    brush_->SetColor(borderOuter);
    renderTarget_->DrawRoundedRectangle(
        D2D1::RoundedRect(backdropPill, 12.0f, 12.0f), brush_.Get(), 1.0f);

    constexpr std::array<const wchar_t *, 3> kBackdropLabels = {
        L"自动", L"深底", L"浅底"};
    constexpr std::array<DreamyBackdropMode, 3> kBackdropModes = {
        DreamyBackdropMode::autoDetect,
        DreamyBackdropMode::darkBackdrop,
        DreamyBackdropMode::lightBackdrop};
    for (int i = 0; i < 3; ++i)
    {
        const D2D1_RECT_F segRc = BackdropSegmentRect(i);
        const bool        active =
            cfg.snow.backdropMode == kBackdropModes[static_cast<std::size_t>(i)];
        const HitZone segZone =
            static_cast<HitZone>(static_cast<int>(HitZone::backdropAuto) + i);
        const bool hovered = hoverZone_ == segZone;
        if (active)
        {
            brush_->SetColor(mintAccent);
            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(segRc, 10.0f, 10.0f), brush_.Get());
        }
        else if (hovered)
        {
            brush_->SetColor(light ? Hex(0xE3DBD0) : Hex(0x232D3B));
            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(segRc, 10.0f, 10.0f), brush_.Get());
        }
        brush_->SetColor(
            active ? (light ? Hex(0xFFFFFF) : Hex(0x10201C)) : txtMuted);
        const wchar_t *segText = kBackdropLabels[static_cast<std::size_t>(i)];
        renderTarget_->DrawTextW(segText,
                                 static_cast<UINT32>(std::wcslen(segText)),
                                 fmtMicroCenter_.Get(),
                                 segRc,
                                 brush_.Get());
    }

    struct SwatchSpec
    {
        DreamyPalette  pal;
        const wchar_t *name;
        const wchar_t *tag;
        std::uint32_t  c0;
        std::uint32_t  c1;
    };
    constexpr std::array<SwatchSpec, 2> kSwatches = {
        {{DreamyPalette::twilightSnowscape,
          L"暮色漫雪",
          L"四层冬雪 · 珠光羽晶",
          0x263B40,
          0x5E8285},
         {DreamyPalette::sakuraBlossom,
          L"春樱吹雪",
          L"三层花雨 · 染井落樱",
          0x3E2B3D,
          0xC888A6}}};

    for (int i = 0; i < 2; ++i)
    {
        const D2D1_RECT_F cardRc = SwatchCardRect(i);
        const auto       &swSpec = kSwatches[static_cast<std::size_t>(i)];
        const bool        active = cfg.snow.palette == swSpec.pal;
        const HitZone     cardZone =
            static_cast<HitZone>(static_cast<int>(HitZone::card0) + i);
        const bool hovered = hoverZone_ == cardZone;

        if (active)
            brush_->SetColor(light ? Hex(0xE1F1EB) : Hex(0x203531));
        else if (hovered)
            brush_->SetColor(light ? Hex(0xECE5DA) : Hex(0x1B222D));
        else
            brush_->SetColor(light ? Hex(0xEFEAE1) : Hex(0x171D26));

        renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(cardRc, 9.0f, 9.0f), brush_.Get());

        const D2D1_RECT_F stripRc = D2D1::RectF(cardRc.left + 5.0f,
                                                cardRc.top + 5.0f,
                                                cardRc.right - 5.0f,
                                                cardRc.top + 46.0f);
        DrawSwatchGradient(stripRc, swSpec.c0, swSpec.c1, swSpec.pal);

        brush_->SetColor(
            active ? mintAccent : (hovered ? Hex(0x6D7B8E) : borderOuter));
        renderTarget_->DrawRoundedRectangle(
            D2D1::RoundedRect(cardRc, 9.0f, 9.0f),
            brush_.Get(),
            active ? 1.5f : 1.0f);

        brush_->SetColor(active ? txtPrimary : txtLabel);
        renderTarget_->DrawTextW(
            swSpec.name,
            static_cast<UINT32>(std::wcslen(swSpec.name)),
            fmtLabel_.Get(),
            D2D1::RectF(cardRc.left + 12.0f,
                        cardRc.top + 50.0f,
                        cardRc.left + 96.0f,
                        cardRc.bottom - 4.0f),
            brush_.Get());

        brush_->SetColor(txtMuted);
        renderTarget_->DrawTextW(
            swSpec.tag,
            static_cast<UINT32>(std::wcslen(swSpec.tag)),
            fmtValueRight_.Get(),
            D2D1::RectF(cardRc.left + 96.0f,
                        cardRc.top + 50.0f,
                        cardRc.right - 30.0f,
                        cardRc.bottom - 4.0f),
            brush_.Get());

        if (active)
        {
            DrawCheckmark(
                D2D1::Point2F(cardRc.right - 16.0f, cardRc.top + 63.0f),
                1.0f,
                mintAccent,
                1.6f);
        }
    }

    // 3. Left Column: Sliders
    brush_->SetColor(txtMuted);
    for (int row = 0; row < 3; ++row)
    {
        const float ly = 224.0f + static_cast<float>(row) * 5.0f;
        renderTarget_->DrawLine(
            D2D1::Point2F(24.0f, ly), D2D1::Point2F(36.0f, ly), brush_.Get(), 1.2f);
        const float kx = row == 1 ? 32.5f : (row == 0 ? 27.5f : 29.5f);
        renderTarget_->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(kx, ly), 1.8f, 1.8f), brush_.Get());
    }
    brush_->SetColor(txtPrimary);
    const wchar_t *secParam = L"飘雪参数";
    renderTarget_->DrawTextW(secParam,
                             static_cast<UINT32>(std::wcslen(secParam)),
                             fmtSection_.Get(),
                             D2D1::RectF(44.0f, 217.0f, 240.0f, 241.0f),
                             brush_.Get());

    const bool isSakura = (cfg.snow.palette == DreamyPalette::sakuraBlossom);
    const std::array<const wchar_t *, 5> kSliderLabels = {
        isSakura ? L"落樱密度" : L"雪花密度",
        L"飘落速度",
        L"风向风力",
        isSakura ? L"花毯厚度" : L"积雪厚度",
        isSakura ? L"特写大瓣" : L"羽晶数量"};

    for (int i = 0; i < 5; ++i)
    {
        const float cy = SliderRowCenterY(i);
        brush_->SetColor(txtLabel);
        renderTarget_->DrawTextW(
            kSliderLabels[static_cast<std::size_t>(i)],
            static_cast<UINT32>(
                std::wcslen(kSliderLabels[static_cast<std::size_t>(i)])),
            fmtLabel_.Get(),
            D2D1::RectF(24.0f, cy - 12.0f, 100.0f, cy + 12.0f),
            brush_.Get());

        const D2D1_RECT_F pill = SliderPillRect(i);
        brush_->SetColor(sliderPill);
        renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(pill, 10.5f, 10.5f), brush_.Get());

        const float trackL = pill.left + 10.0f;
        const float trackR = pill.right - 10.0f;
        const float norm   = GetSliderNormalized(i);
        const float knobX  = trackL + norm * (trackR - trackL);
        const bool  isWindSlider =
            SliderKindFromIndex(i) == yuki::ConsoleSliderKind::windStrength;

        brush_->SetColor(sliderTrack);
        renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(
                D2D1::RectF(trackL, cy - 2.0f, trackR, cy + 2.0f), 2.0f, 2.0f),
            brush_.Get());

        if (isWindSlider)
        {
            const float midX = (trackL + trackR) * 0.5f;
            brush_->SetColor(Hex(tok.textMuted, 0.72f));
            renderTarget_->DrawLine(D2D1::Point2F(midX, cy - 5.5f),
                                    D2D1::Point2F(midX, cy + 5.5f),
                                    brush_.Get(),
                                    1.25f);
            if (std::fabs(cfg.snow.windStrength) >= 0.05f)
            {
                const float fillL = std::min(midX, knobX);
                const float fillR = std::max(midX, knobX);
                if (fillR - fillL > 0.5f)
                {
                    brush_->SetColor(mintAccent);
                    renderTarget_->FillRoundedRectangle(
                        D2D1::RoundedRect(
                            D2D1::RectF(fillL, cy - 2.2f, fillR, cy + 2.2f),
                            2.2f,
                            2.2f),
                        brush_.Get());
                }
            }
        }
        else if (knobX > trackL + 0.5f)
        {
            brush_->SetColor(mintAccent);
            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(
                    D2D1::RectF(trackL, cy - 2.2f, knobX, cy + 2.2f),
                    2.2f,
                    2.2f),
                brush_.Get());
        }

        const HitZone sZone =
            static_cast<HitZone>(static_cast<int>(HitZone::slider0) + i);
        const bool  activeThumb = (dragSlider_ == i) || (hoverZone_ == sZone);
        const float thumbR      = activeThumb ? 6.8f : 5.8f;
        if (activeThumb)
        {
            brush_->SetColor(Hex(0x9CDCC6, 0.25f));
            renderTarget_->FillEllipse(
                D2D1::Ellipse(D2D1::Point2F(knobX, cy), 10.0f, 10.0f),
                brush_.Get());
        }
        brush_->SetColor(light ? Hex(0xFFFFFF) : Hex(0x1E3531));
        renderTarget_->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(knobX, cy), thumbR, thumbR),
            brush_.Get());
        brush_->SetColor(mintAccent);
        renderTarget_->DrawEllipse(
            D2D1::Ellipse(D2D1::Point2F(knobX, cy), thumbR, thumbR),
            brush_.Get(),
            2.2f);

        const std::wstring valWide =
            Utf8ToWideString(yuki::ConsolePresenter::formatSliderValueUtf8(
                cfg.snow, SliderKindFromIndex(i)));
        brush_->SetColor(txtPrimary);
        renderTarget_->DrawTextW(
            valWide.c_str(),
            static_cast<UINT32>(valWide.size()),
            fmtValueRight_.Get(),
            D2D1::RectF(318.0f, cy - 12.0f, 380.0f, cy + 12.0f),
            brush_.Get());
    }

    brush_->SetColor(dividerCol);
    renderTarget_->DrawLine(D2D1::Point2F(24.0f, 362.5f),
                            D2D1::Point2F(376.0f, 362.5f),
                            brush_.Get(),
                            1.0f);
    renderTarget_->DrawLine(D2D1::Point2F(398.5f, 222.0f),
                            D2D1::Point2F(398.5f, 436.0f),
                            brush_.Get(),
                            1.0f);

    // 4. Right Column: Capsule Toggles
    brush_->SetColor(txtMuted);
    renderTarget_->DrawLine(D2D1::Point2F(421.0f, 223.0f),
                            D2D1::Point2F(432.0f, 227.0f),
                            brush_.Get(),
                            1.3f);
    renderTarget_->DrawLine(D2D1::Point2F(421.0f, 223.0f),
                            D2D1::Point2F(425.0f, 234.0f),
                            brush_.Get(),
                            1.3f);
    renderTarget_->DrawLine(D2D1::Point2F(425.0f, 234.0f),
                            D2D1::Point2F(432.0f, 227.0f),
                            brush_.Get(),
                            1.3f);

    brush_->SetColor(txtPrimary);
    const wchar_t *secBehav = L"互动与行为";
    renderTarget_->DrawTextW(secBehav,
                             static_cast<UINT32>(std::wcslen(secBehav)),
                             fmtSection_.Get(),
                             D2D1::RectF(440.0f, 217.0f, 650.0f, 241.0f),
                             brush_.Get());

    struct ToggleRowSpec
    {
        const wchar_t *label;
        bool           checked;
        HitZone        zone;
    };
    const std::array<ToggleRowSpec, 6> kToggles = {
        {{L"窗口前飘雪", cfg.snow.snowInFrontOfWindows, HitZone::toggleFrontSnow},
         {L"鼠标推雪 / 扫雪",
          cfg.snow.pointerInteractionEnabled,
          HitZone::toggleMouse},
         {L"雪丘堆积", cfg.snow.accumulationEnabled, HitZone::toggleAccum},
         {L"底部积雪消融", cfg.snow.bottomMeltEnabled, HitZone::toggleMelt},
         {L"多屏全屏避让", cfg.pauseOnFullscreen, HitZone::toggleFsPause},
         {L"⏻  开机自动启动", startupEnabled_, HitZone::toggleAutoStart}}};

    for (int i = 0; i < static_cast<int>(kToggles.size()); ++i)
    {
        const float          cy   = ToggleRowCenterY(i);
        const ToggleRowSpec &spec = kToggles[static_cast<std::size_t>(i)];
        const bool           hov  = hoverZone_ == spec.zone;

        brush_->SetColor(hov ? txtPrimary : txtLabel);
        renderTarget_->DrawTextW(
            spec.label,
            static_cast<UINT32>(std::wcslen(spec.label)),
            fmtLabel_.Get(),
            D2D1::RectF(420.0f, cy - 12.0f, 610.0f, cy + 12.0f),
            brush_.Get());

        const D2D1_RECT_F swRc = TogglePillRect(i);
        if (spec.checked)
            brush_->SetColor(mintAccent);
        else
            brush_->SetColor(light ? Hex(0xD2C7B8) : Hex(0x2B3442));
        renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(swRc, 10.5f, 10.5f), brush_.Get());

        const float knobX =
            spec.checked ? (swRc.right - 10.5f) : (swRc.left + 10.5f);
        brush_->SetColor(spec.checked
                             ? (light ? Hex(0xFFFFFF) : Hex(0x163029))
                             : (light ? Hex(0x786A5C) : Hex(0x8B96A6)));
        renderTarget_->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(knobX, cy), 6.8f, 6.8f), brush_.Get());
    }

    brush_->SetColor(dividerCol);
    renderTarget_->DrawLine(D2D1::Point2F(420.0f, 404.5f),
                            D2D1::Point2F(658.0f, 404.5f),
                            brush_.Get(),
                            1.0f);

    // 5. Footer Bar
    renderTarget_->DrawLine(D2D1::Point2F(0.0f, 448.5f),
                            D2D1::Point2F(kWindowWidthDip, 448.5f),
                            brush_.Get(),
                            1.0f);

    ID2D1Bitmap *portrait = nullptr;
    switch (presenter_.currentExpression())
    {
    case yuki::CharacterExpression::happy:
    case yuki::CharacterExpression::calm:
        portrait = bmpExprSmile_.Get();
        break;
    case yuki::CharacterExpression::smug:
        portrait = bmpExprPout_.Get();
        break;
    case yuki::CharacterExpression::focused:
    case yuki::CharacterExpression::sleepy:
        portrait = bmpExprDeadpan_.Get();
        break;
    case yuki::CharacterExpression::surprised:
        portrait = bmpYukiPeek_.Get();
        break;
    }
    if (portrait == nullptr)
        portrait = bmpYukiPeek_.Get();

    if (portrait != nullptr)
    {
        float bounceDy = 0.0f;
        if (peekBounceTick_ != 0)
        {
            const float elapsed =
                static_cast<float>(GetTickCount64() - peekBounceTick_) / 340.0f;
            if (elapsed >= 0.0f && elapsed < 1.0f)
                bounceDy = -4.5f * std::sin(elapsed * 3.14159265f);
        }
        else if (hoverZone_ == HitZone::yukiPeek)
        {
            bounceDy = -2.0f;
        }
        const D2D1_RECT_F peekRc =
            D2D1::RectF(16.0f, 451.0f + bounceDy, 79.0f, 517.0f + bounceDy);
        renderTarget_->DrawBitmap(portrait,
                                  peekRc,
                                  1.0f,
                                  D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }

    const bool         hasActiveToast = !toastText_.empty();
    const D2D1_RECT_F  bubRc          = SpeechBubbleRect();
    const D2D1_COLOR_F bubFill        = light ? Hex(0xEBE3D6) : Hex(0x1A2330);
    const D2D1_COLOR_F bubBorder =
        hasActiveToast
            ? (light ? Hex(0x49A38C, 0.70f) : Hex(0x9CDCC6, 0.55f))
            : (hoverZone_ == HitZone::yukiPeek
                   ? (light ? Hex(0xB8A792) : Hex(0x3D4E65))
                   : (light ? Hex(0xD1C2AE) : Hex(0x2C394B)));
    DrawSpeechBubbleWithLeftTail(bubRc, 9.5f, bubFill, bubBorder);

    const wchar_t *bubbleLine =
        hasActiveToast ? toastText_.c_str() : L"本女仆执勤中，点我可没糖吃哦。";
    brush_->SetColor(
        hasActiveToast ? (light ? Hex(0x246655) : Hex(0xBCEFE0)) : txtLabel);
    renderTarget_->DrawTextW(
        bubbleLine,
        static_cast<UINT32>(std::wcslen(bubbleLine)),
        fmtSpeech_.Get(),
        D2D1::RectF(
            bubRc.left + 11.0f, bubRc.top, bubRc.right - 9.0f, bubRc.bottom),
        brush_.Get());

    const D2D1_RECT_F resetRc = ResetBtnRect();
    if (hoverZone_ == HitZone::btnReset)
    {
        brush_->SetColor(light ? Hex(0xEAE2D6) : Hex(0x1C232F));
        renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(resetRc, 7.0f, 7.0f), brush_.Get());
    }
    brush_->SetColor(hoverZone_ == HitZone::btnReset ? txtPrimary : txtLabel);
    const wchar_t *resetStr = L"↺ 默认";
    renderTarget_->DrawTextW(resetStr,
                             static_cast<UINT32>(std::wcslen(resetStr)),
                             fmtBtnCenter_.Get(),
                             resetRc,
                             brush_.Get());

    const D2D1_RECT_F clearRc = ClearSnowBtnRect();
    if (hoverZone_ == HitZone::btnClearSnow)
    {
        brush_->SetColor(light ? Hex(0xEAE2D6) : Hex(0x1C232F));
        renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(clearRc, 7.0f, 7.0f), brush_.Get());
    }
    brush_->SetColor(hoverZone_ == HitZone::btnClearSnow ? txtPrimary
                                                         : txtLabel);
    const wchar_t *clearStr = L"◇ 清雪";
    renderTarget_->DrawTextW(clearStr,
                             static_cast<UINT32>(std::wcslen(clearStr)),
                             fmtBtnCenter_.Get(),
                             clearRc,
                             brush_.Get());

    const D2D1_RECT_F cancelRc = CancelBtnRect();
    brush_->SetColor(hoverZone_ == HitZone::btnCancel
                         ? (light ? Hex(0xE3DACB) : Hex(0x27303E))
                         : (light ? Hex(0xEDE6DA) : Hex(0x1E2531)));
    renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(cancelRc, 8.5f, 8.5f),
                                        brush_.Get());
    brush_->SetColor(borderOuter);
    renderTarget_->DrawRoundedRectangle(
        D2D1::RoundedRect(cancelRc, 8.5f, 8.5f), brush_.Get(), 1.0f);
    brush_->SetColor(txtLabel);
    const wchar_t *cancelStr = L"取消";
    renderTarget_->DrawTextW(cancelStr,
                             static_cast<UINT32>(std::wcslen(cancelStr)),
                             fmtBtnCenter_.Get(),
                             cancelRc,
                             brush_.Get());

    const D2D1_RECT_F saveRc = SaveBtnRect();
    brush_->SetColor(hoverZone_ == HitZone::btnSave
                         ? (light ? Hex(0x3D967F) : Hex(0xB1EAD6))
                         : mintAccent);
    renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(saveRc, 8.5f, 8.5f),
                                        brush_.Get());
    const D2D1_COLOR_F saveTxtCol = light ? Hex(0xFFFFFF) : Hex(0x0E241E);
    DrawCheckmark(
        D2D1::Point2F(saveRc.left + 21.0f, (saveRc.top + saveRc.bottom) * 0.5f),
        0.95f,
        saveTxtCol,
        1.7f);
    brush_->SetColor(saveTxtCol);
    const wchar_t *saveStr = L"保存设置";
    renderTarget_->DrawTextW(
        saveStr,
        static_cast<UINT32>(std::wcslen(saveStr)),
        fmtBtnBold_.Get(),
        D2D1::RectF(saveRc.left + 24.0f, saveRc.top, saveRc.right, saveRc.bottom),
        brush_.Get());

    brush_->SetColor(borderOuter);
    renderTarget_->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(0.5f,
                                      0.5f,
                                      kWindowWidthDip - 0.5f,
                                      kWindowHeightDip - 0.5f),
                          8.0f,
                          8.0f),
        brush_.Get(),
        1.0f);

    const HRESULT hr = renderTarget_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET)
        DiscardDeviceResources();
}

}  // namespace yuki::windows
