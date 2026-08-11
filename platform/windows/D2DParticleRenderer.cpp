#include "D2DParticleRenderer.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace yuki::windows
{
using Microsoft::WRL::ComPtr;

HRESULT D2DParticleRenderer::EnsureDeviceResources(HWND window)
{
    if (!factory_)
    {
        D2D1_FACTORY_OPTIONS options = {};
#ifdef _DEBUG
        options.debugLevel = D2D1_DEBUG_LEVEL_INFORMATION;
#endif
        const HRESULT result = D2D1CreateFactory(
            D2D1_FACTORY_TYPE_SINGLE_THREADED,
            __uuidof(ID2D1Factory),
            &options,
            reinterpret_cast<void **>(factory_.GetAddressOf()));
        if (FAILED(result))
            return result;
    }

    if (renderTarget_)
        return S_OK;

    RECT clientRect = {};
    if (!GetClientRect(window, &clientRect))
    {
        const DWORD error = GetLastError();
        return HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_GEN_FAILURE
                                                          : error);
    }

    const LONG width  = clientRect.right - clientRect.left;
    const LONG height = clientRect.bottom - clientRect.top;
    if (width <= 0 || height <= 0)
        return E_INVALIDARG;

    const D2D1_PIXEL_FORMAT pixelFormat = D2D1::PixelFormat(
        DXGI_FORMAT_UNKNOWN, D2D1_ALPHA_MODE_PREMULTIPLIED);
    const D2D1_RENDER_TARGET_PROPERTIES properties =
        D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                                     pixelFormat);
    const D2D1_SIZE_U size = D2D1::SizeU(static_cast<UINT32>(width),
                                         static_cast<UINT32>(height));

    const HRESULT result = factory_->CreateHwndRenderTarget(
        properties,
        D2D1::HwndRenderTargetProperties(window, size),
        renderTarget_.GetAddressOf());
    if (FAILED(result))
        return result;

    renderTarget_->SetDpi(96.0f, 96.0f);
    ++renderTargetCreateCount_;
    return S_OK;
}

HRESULT D2DParticleRenderer::EnsureSnowBitmap()
{
    if (snowBitmap_)
        return S_OK;
    if (!renderTarget_)
        return E_UNEXPECTED;

    ComPtr<ID2D1BitmapRenderTarget> compatibleTarget;
    HRESULT result = renderTarget_->CreateCompatibleRenderTarget(
        D2D1::SizeF(32.0f, 32.0f), compatibleTarget.GetAddressOf());
    if (FAILED(result))
        return result;

    D2D1_GRADIENT_STOP gradientStops[] = {
        {0.0f, D2D1::ColorF(D2D1::ColorF::White, 1.0f)},
        {1.0f, D2D1::ColorF(D2D1::ColorF::White, 0.0f)}};

    ComPtr<ID2D1GradientStopCollection> stopCollection;
    result = compatibleTarget->CreateGradientStopCollection(
        gradientStops,
        ARRAYSIZE(gradientStops),
        D2D1_GAMMA_2_2,
        D2D1_EXTEND_MODE_CLAMP,
        stopCollection.GetAddressOf());
    if (FAILED(result))
        return result;

    ComPtr<ID2D1RadialGradientBrush> brush;
    result = compatibleTarget->CreateRadialGradientBrush(
        D2D1::RadialGradientBrushProperties(
            D2D1::Point2F(16.0f, 16.0f),
            D2D1::Point2F(0.0f, 0.0f),
            16.0f,
            16.0f),
        stopCollection.Get(),
        brush.GetAddressOf());
    if (FAILED(result))
        return result;

    compatibleTarget->BeginDraw();
    compatibleTarget->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    compatibleTarget->FillEllipse(
        D2D1::Ellipse(D2D1::Point2F(16.0f, 16.0f), 16.0f, 16.0f),
        brush.Get());
    result = compatibleTarget->EndDraw();
    if (FAILED(result))
        return result;

    ComPtr<ID2D1Bitmap> bitmap;
    result = compatibleTarget->GetBitmap(bitmap.GetAddressOf());
    if (FAILED(result))
        return result;

    snowBitmap_ = std::move(bitmap);
    ++bitmapCreateCount_;
    return S_OK;
}

HRESULT D2DParticleRenderer::Render(HWND window, const RenderFrame &frame)
{
    HRESULT result = EnsureDeviceResources(window);
    if (FAILED(result))
        return result;

    result = EnsureSnowBitmap();
    if (FAILED(result))
    {
        if (result == D2DERR_RECREATE_TARGET)
            DiscardDeviceResources();
        return result;
    }

    renderTarget_->BeginDraw();
    renderTarget_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    renderTarget_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    for (const ParticleInstance &particle : frame.particles)
    {
        if (!std::isfinite(particle.center.x) ||
            !std::isfinite(particle.center.y) ||
            !std::isfinite(particle.radius) ||
            !std::isfinite(particle.opacity) || particle.radius <= 0.1f)
            continue;

        const float opacity = std::clamp(particle.opacity, 0.0f, 1.0f);
        const D2D1_RECT_F destination = D2D1::RectF(
            particle.center.x - particle.radius,
            particle.center.y - particle.radius,
            particle.center.x + particle.radius,
            particle.center.y + particle.radius);
        renderTarget_->DrawBitmap(snowBitmap_.Get(),
                                  destination,
                                  opacity,
                                  D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }

    result = renderTarget_->EndDraw();
    if (result == D2DERR_RECREATE_TARGET)
        DiscardDeviceResources();
    return result;
}

void D2DParticleRenderer::DiscardDeviceResources()
{
    if (snowBitmap_)
    {
        snowBitmap_.Reset();
        ++bitmapReleaseCount_;
    }
    if (renderTarget_)
    {
        renderTarget_.Reset();
        ++renderTargetReleaseCount_;
    }
}

void D2DParticleRenderer::DiscardAllResources()
{
    DiscardDeviceResources();
    factory_.Reset();
}

D2DParticleRendererStats D2DParticleRenderer::GetStats() const
{
    return D2DParticleRendererStats{renderTargetCreateCount_,
                                    renderTargetReleaseCount_,
                                    bitmapCreateCount_,
                                    bitmapReleaseCount_,
                                    static_cast<bool>(renderTarget_),
                                    static_cast<bool>(snowBitmap_)};
}
}  // namespace yuki::windows
