#pragma once

#include "WindowSceneProvider.h"
#include "WindowsStartup.h"
#include "yuki/dreamy/DreamySnowEngine.h"
#include "yuki/ui/ConsolePresenter.h"

#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <windows.h>
#include <wrl/client.h>

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace yuki::windows
{

struct WideUpdateCheckResult;

struct ThemeConsoleCallbacks
{
    AppSettings                  *liveSettings          = nullptr;
    std::function<void()>         onLivePreviewChanged;
    std::function<void(bool)>     onCommitSave;
    std::function<void()>         onCancelRollback;
    std::function<void()>         onClearSnow;
    std::function<void(bool)>     onModalDragState;
    std::function<void()>         onRequestUpdateCheck;
    std::function<yuki::DreamyEngineStats()> queryEngineStats;
    std::function<bool()>                    queryDetectedLightBackdrop;
    std::function<void(HWND, NativeWindowEventKind)> onSceneWindowEvent;
};

class ThemeConsoleWindow
{
  public:
    static constexpr float kWindowWidthDip  = 684.0f;
    static constexpr float kWindowHeightDip = 516.0f;

    [[nodiscard]] HWND hwnd() const noexcept { return hwnd_; }
    [[nodiscard]] bool isOpen() const noexcept;

    bool OpenOrFocus(HINSTANCE                    hInstance,
                     HWND                         ownerHwnd,
                     const ThemeConsoleCallbacks &callbacks);

    void SyncFromExternalState() noexcept;
    void CloseWithoutRollback() noexcept;
    void NotifyUpdateChecking();
    void NotifyUpdateResult(const WideUpdateCheckResult &result,
                            std::string_view speechOverrideUtf8 = {});

  private:
    static constexpr wchar_t  kWindowClassName[] = L"YukiThemeConsoleWndClass";
    static constexpr UINT_PTR kAnimTimerId       = 7701;
    static constexpr UINT_PTR kStatusTimerId     = 7702;

    enum class HitZone : int
    {
        none = 0,
        checkUpdateBtn,
        themeBtn,
        pauseBtn,
        minBtn,
        closeBtn,
        card0,
        card1,
        backdropAuto,
        backdropDark,
        backdropLight,
        slider0,
        slider1,
        slider2,
        slider3,
        slider4,
        toggleFrontSnow,
        toggleMouse,
        toggleAccum,
        toggleMelt,
        toggleFsPause,
        toggleAutoStart,
        btnReset,
        btnClearSnow,
        btnCancel,
        btnSave,
        yukiPeek
    };

    static bool             EnsureWindowClass(HINSTANCE hInstance);
    static LRESULT CALLBACK StaticWndProc(HWND   hWnd,
                                          UINT   msg,
                                          WPARAM wParam,
                                          LPARAM lParam);

    [[nodiscard]] D2D1_POINT_2F ClientPixelsToDip(int px, int py) const noexcept;
    [[nodiscard]] static bool   PointInRect(D2D1_POINT_2F pt,
                                            D2D1_RECT_F   rc) noexcept;

    [[nodiscard]] static D2D1_RECT_F CheckUpdateBtnRect() noexcept;
    [[nodiscard]] static D2D1_RECT_F ThemeBtnRect() noexcept;
    [[nodiscard]] static D2D1_RECT_F PauseBtnRect() noexcept;
    [[nodiscard]] static D2D1_RECT_F MinBtnRect() noexcept;
    [[nodiscard]] static D2D1_RECT_F CloseBtnRect() noexcept;
    [[nodiscard]] static D2D1_RECT_F SwatchCardRect(int index) noexcept;
    [[nodiscard]] static D2D1_RECT_F BackdropPillRect() noexcept;
    [[nodiscard]] static D2D1_RECT_F BackdropSegmentRect(int index) noexcept;
    [[nodiscard]] static float       SliderRowCenterY(int index) noexcept;
    [[nodiscard]] static D2D1_RECT_F SliderPillRect(int index) noexcept;
    [[nodiscard]] static D2D1_RECT_F SliderHitRect(int index) noexcept;
    [[nodiscard]] static float       ToggleRowCenterY(int index) noexcept;
    [[nodiscard]] static D2D1_RECT_F TogglePillRect(int index) noexcept;
    [[nodiscard]] static D2D1_RECT_F ToggleRowHitRect(int index) noexcept;
    [[nodiscard]] static D2D1_RECT_F SpeechBubbleRect() noexcept;
    [[nodiscard]] static D2D1_RECT_F ResetBtnRect() noexcept;
    [[nodiscard]] static D2D1_RECT_F ClearSnowBtnRect() noexcept;
    [[nodiscard]] static D2D1_RECT_F CancelBtnRect() noexcept;
    [[nodiscard]] static D2D1_RECT_F SaveBtnRect() noexcept;
    [[nodiscard]] static D2D1_RECT_F YukiPeekRect() noexcept;

    [[nodiscard]] HitZone HitTestDip(D2D1_POINT_2F pt) const noexcept;
    void                  ShowReaction(const yuki::CharacterReaction &reaction);
    void                  ShowBriefToast(const wchar_t *msg,
                                         ULONGLONG      durationMs = 3400ULL,
                                         bool           withBounce = true);
    [[nodiscard]] float   GetSliderNormalized(int index) const noexcept;
    void                  SetSliderFromDipX(int index, float dipX);
    void                  TriggerZoneAction(HitZone zone);
    LRESULT               HandleMessage(HWND   hWnd,
                                        UINT   msg,
                                        WPARAM wParam,
                                        LPARAM lParam);

    bool EnsureSharedFactories();
    bool EnsureTextFormats();
    Microsoft::WRL::ComPtr<ID2D1Bitmap> LoadBitmapAsset(int            resourceId,
                                                        const wchar_t *externalName);
    bool EnsureDeviceResources(HWND hWnd);
    void DiscardDeviceResources() noexcept;

    static D2D1_COLOR_F Hex(std::uint32_t rgb, float alpha = 1.0f) noexcept;
    void DrawSwatchGradient(D2D1_RECT_F   stripRc,
                            std::uint32_t cLeft,
                            std::uint32_t cRight,
                            DreamyPalette palette);
    void DrawCheckmark(D2D1_POINT_2F center,
                       float         scale,
                       D2D1_COLOR_F  color,
                       float         stroke = 1.6f);
    void DrawSpeechBubbleWithLeftTail(D2D1_RECT_F  rc,
                                      float        radius,
                                      D2D1_COLOR_F fillCol,
                                      D2D1_COLOR_F borderCol);
    void RenderConsole(HWND hWnd);
    void EmitSceneEvent(HWND hWnd, NativeWindowEventKind kind) const;

    HINSTANCE              hInstance_       = nullptr;
    HWND                   hwnd_            = nullptr;
    ThemeConsoleCallbacks  callbacks_       = {};
    yuki::ConsolePresenter presenter_{};
    float                  dpi_             = 96.0f;
    bool                   committed_       = false;
    bool                   wasMinimized_    = false;
    bool                   startupEnabled_  = false;
    bool                   trackingMouse_   = false;
    HitZone                hoverZone_       = HitZone::none;
    HitZone                pressedZone_     = HitZone::none;
    int                    dragSlider_      = -1;
    ULONGLONG              peekBounceTick_  = 0;
    ULONGLONG              toastExpireTick_ = 0;
    std::wstring           toastText_;
    bool                   updateChecking_  = false;
    std::wstring           foundUpdateTag_;

    Microsoft::WRL::ComPtr<ID2D1Factory>          d2dFactory_;
    Microsoft::WRL::ComPtr<IDWriteFactory>        dwriteFactory_;
    Microsoft::WRL::ComPtr<IWICImagingFactory>    wicFactory_;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> renderTarget_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush>  brush_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap>           bmpHairpin_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap>           bmpYukiPeek_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap>           bmpExprSmile_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap>           bmpExprPout_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap>           bmpExprDeadpan_;

    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtTitle_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtSub_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtSpeech_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtSection_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtLabel_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtValueRight_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtBtnCenter_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtBtnBold_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtMicroCenter_;
};

}  // namespace yuki::windows
