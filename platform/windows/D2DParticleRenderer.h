#pragma once

#include "yuki/render/RenderFrame.h"

#include <d2d1.h>
#include <windows.h>
#include <wrl/client.h>

#include <cstdint>

namespace yuki::windows
{
struct D2DParticleRendererStats
{
    std::uint64_t factoryCreateCount       = 0;
    std::uint64_t factoryReleaseCount      = 0;
    std::uint64_t renderTargetCreateCount  = 0;
    std::uint64_t renderTargetReleaseCount = 0;
    std::uint64_t bitmapCreateCount        = 0;
    std::uint64_t bitmapReleaseCount       = 0;
    bool          factoryActive            = false;
    bool          renderTargetActive       = false;
    bool          bitmapActive             = false;
};

// UI-thread-owned Direct2D renderer. Its only frame input is immutable core
// render data; it deliberately has no reference to simulation internals.
class D2DParticleRenderer
{
  public:
    HRESULT Render(HWND window, const RenderFrame &frame);

    void DiscardDeviceResources();
    void DiscardAllResources();

    [[nodiscard]] D2DParticleRendererStats GetStats() const;

  private:
    HRESULT EnsureDeviceResources(HWND window, const RenderFrame &frame);
    HRESULT EnsureSnowBitmap();

    Microsoft::WRL::ComPtr<ID2D1Factory>          factory_;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> renderTarget_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap>           snowBitmap_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush>  debugBrush_;
    DisplayId                                      displayId_{};
    bool                                           displayBound_ = false;

    std::uint64_t renderTargetCreateCount_  = 0;
    std::uint64_t renderTargetReleaseCount_ = 0;
    std::uint64_t bitmapCreateCount_        = 0;
    std::uint64_t bitmapReleaseCount_       = 0;
    std::uint64_t factoryCreateCount_       = 0;
    std::uint64_t factoryReleaseCount_      = 0;
};
}  // namespace yuki::windows
