#pragma once

#include "yuki/dreamy/DreamySnowEngine.h"

#include <d2d1_3.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_2.h>
#include <windows.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace yuki::windows
{

struct DreamyRendererStats
{
    std::uint64_t deviceCreateCount  = 0;
    std::uint64_t deviceReleaseCount = 0;
    std::uint64_t resizeCount        = 0;
    std::uint64_t renderCount        = 0;
    bool          active             = false;
};

class DreamySnowRenderer
{
  public:
    HRESULT Render(HWND window, const DreamyRenderFrame &frame);

    void DiscardDeviceResources() noexcept;
    void DiscardAllResources() noexcept;

    [[nodiscard]] DreamyRendererStats GetStats() const noexcept;

  private:
    HRESULT EnsureDeviceResources(HWND window,
                                  UINT width,
                                  UINT height,
                                  float dpiX,
                                  float dpiY);
    HRESULT BindBackBuffer(float dpiX, float dpiY);
    HRESULT EnsurePaletteResources(DreamyPalette palette);
    HRESULT UpdateBottomSandBitmap(const DreamySandBand &band,
                                   DreamyPalette         palette);
    HRESULT UpdateWindowMaskGeometry(const Size              &logicalSize,
                                     const std::vector<Rect> &windowMasks);
    HRESULT DrawRoofPile(const DreamyRoofPile &pile, DreamyPalette palette);
    void QueueAxisAlignedSprite(Vec2 center, float radius, float opacity);
    void FlushAxisAlignedBatch(ID2D1Bitmap *bitmap);

    Microsoft::WRL::ComPtr<ID2D1Factory1>             factory_;
    Microsoft::WRL::ComPtr<ID3D11Device>              d3dDevice_;
    Microsoft::WRL::ComPtr<ID2D1Device>               d2dDevice_;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext>        context_;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext3>       context3_;
    Microsoft::WRL::ComPtr<ID2D1SpriteBatch>          spriteBatch_;
    std::vector<D2D1_RECT_F> batchRects_;
    std::vector<D2D1_COLOR_F> batchColors_;
    Microsoft::WRL::ComPtr<IDXGISwapChain1>           swapChain_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1>              backBuffer_;
    Microsoft::WRL::ComPtr<IDCompositionDevice>       compositionDevice_;
    Microsoft::WRL::ComPtr<IDCompositionTarget>       compositionTarget_;
    Microsoft::WRL::ComPtr<IDCompositionVisual>       visual_;

    std::array<Microsoft::WRL::ComPtr<ID2D1Bitmap>, 4> crystalSprites_{};
    std::array<Microsoft::WRL::ComPtr<ID2D1Bitmap>, 2> crystalShimmerSprites_{};
    std::array<Microsoft::WRL::ComPtr<ID2D1Bitmap>, 3> flockSprites_{};
    std::array<Microsoft::WRL::ComPtr<ID2D1Bitmap>, 4> bokehSprites_{};
    std::array<Microsoft::WRL::ComPtr<ID2D1Bitmap>, 2> fluffSprites_{};
    Microsoft::WRL::ComPtr<ID2D1Bitmap>                starGrainSprite_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap>                flockFlashSprite_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap>                lensPuffSprite_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap>                glintSprite_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap>                grainDotSprite_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush>       debugBrush_;

    Microsoft::WRL::ComPtr<ID2D1Bitmap> bottomSandBitmap_;
    std::uint32_t                       bottomSandWidth_    = 0;
    std::uint32_t                       bottomSandHeight_   = 0;
    std::uint64_t                       bottomSandRevision_ = 0;
    std::uint64_t                       bottomLastUploadTick_ = 0;
    DreamyPalette                       bottomSandPalette_ = DreamyPalette::twilightSnowscape;
    bool                                bottomWasEmpty_ = true;

    struct CachedRoofLayer
    {
        Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
        std::uint32_t allocW = 0;
        std::uint32_t allocH = 0;
        std::uint32_t bmpW = 0;
        std::uint32_t bmpH = 0;
        std::uint64_t revision = 0;
        DreamyPalette palette = DreamyPalette::twilightSnowscape;
        std::vector<Range> visibleSpans;
        std::uint64_t lastSeenTick = 0;
        std::uint64_t lastUploadTick = 0;
    };
    std::unordered_map<std::uint64_t, CachedRoofLayer> roofLayers_;
    std::uint64_t renderFrameTick_ = 0;

    Microsoft::WRL::ComPtr<ID2D1PathGeometry> windowMaskGeometry_;
    Microsoft::WRL::ComPtr<ID2D1Layer>        windowMaskLayer_;
    Size                                      cachedMaskLogicalSize_{};
    std::vector<Rect>                         cachedWindowMasks_;

    std::vector<std::uint32_t> pixelScratch_;

    HWND                window_        = nullptr;
    UINT                width_         = 0;
    UINT                height_        = 0;
    float               dpiX_          = 96.0f;
    float               dpiY_          = 96.0f;
    DreamyPalette       cachedPalette_ = DreamyPalette::y2kDreamy;
    bool                spritesReady_  = false;
    DreamyRendererStats stats_{};
};

}  // namespace yuki::windows
