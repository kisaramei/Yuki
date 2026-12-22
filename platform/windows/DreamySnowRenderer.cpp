#include "DreamySnowRenderer.h"
#include "yuki/dreamy/DreamyPaletteSpec.h"
#include "yuki/dreamy/DreamySandRasterizer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace yuki::windows
{
namespace
{
using Microsoft::WRL::ComPtr;

[[nodiscard]] bool IsDeviceLost(HRESULT hr) noexcept
{
    return hr == D2DERR_RECREATE_TARGET || hr == DXGI_ERROR_DEVICE_REMOVED ||
           hr == DXGI_ERROR_DEVICE_RESET;
}

HRESULT CreateRadialSprite(ID2D1DeviceContext              *ctx,
                           float                            sideDip,
                           const D2D1_GRADIENT_STOP        *stops,
                           UINT32                           stopCount,
                           ComPtr<ID2D1Bitmap>             &outBitmap)
{
    ComPtr<ID2D1BitmapRenderTarget> rt;
    HRESULT hr = ctx->CreateCompatibleRenderTarget(
        D2D1::SizeF(sideDip, sideDip),
        D2D1::SizeU(static_cast<UINT32>(sideDip), static_cast<UINT32>(sideDip)),
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                          D2D1_ALPHA_MODE_PREMULTIPLIED),
        D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE,
        rt.GetAddressOf());
    if (FAILED(hr))
        return hr;

    rt->SetDpi(96.0f, 96.0f);
    ComPtr<ID2D1GradientStopCollection> collection;
    hr = rt->CreateGradientStopCollection(
        stops,
        stopCount,
        D2D1_GAMMA_2_2,
        D2D1_EXTEND_MODE_CLAMP,
        collection.GetAddressOf());
    if (FAILED(hr))
        return hr;

    const float half = sideDip * 0.5f;
    ComPtr<ID2D1RadialGradientBrush> brush;
    hr = rt->CreateRadialGradientBrush(
        D2D1::RadialGradientBrushProperties(
            D2D1::Point2F(half, half), D2D1::Point2F(0.0f, 0.0f), half, half),
        collection.Get(),
        brush.GetAddressOf());
    if (FAILED(hr))
        return hr;

    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    rt->FillEllipse(
        D2D1::Ellipse(D2D1::Point2F(half, half), half, half), brush.Get());
    hr = rt->EndDraw();
    if (FAILED(hr))
        return hr;

    return rt->GetBitmap(outBitmap.GetAddressOf());
}

HRESULT CreateShadowedRadialSprite(ID2D1DeviceContext       *ctx,
                                   float                     sideDip,
                                   const D2D1_GRADIENT_STOP *shadowStops,
                                   UINT32                    shadowStopCount,
                                   float                     shadowOffsetY,
                                   float                     shadowRadius,
                                   const D2D1_GRADIENT_STOP *stops,
                                   UINT32                    stopCount,
                                   ComPtr<ID2D1Bitmap>      &outBitmap)
{
    ComPtr<ID2D1BitmapRenderTarget> rt;
    HRESULT hr = ctx->CreateCompatibleRenderTarget(
        D2D1::SizeF(sideDip, sideDip),
        D2D1::SizeU(static_cast<UINT32>(sideDip), static_cast<UINT32>(sideDip)),
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                          D2D1_ALPHA_MODE_PREMULTIPLIED),
        D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE,
        rt.GetAddressOf());
    if (FAILED(hr))
        return hr;

    rt->SetDpi(96.0f, 96.0f);
    const float half = sideDip * 0.5f;

    ComPtr<ID2D1GradientStopCollection> shCol;
    ComPtr<ID2D1RadialGradientBrush>    shBrush;
    if (shadowStops != nullptr && shadowStopCount > 0U)
    {
        hr = rt->CreateGradientStopCollection(shadowStops,
                                              shadowStopCount,
                                              D2D1_GAMMA_2_2,
                                              D2D1_EXTEND_MODE_CLAMP,
                                              shCol.GetAddressOf());
        if (FAILED(hr))
            return hr;
        hr = rt->CreateRadialGradientBrush(
            D2D1::RadialGradientBrushProperties(
                D2D1::Point2F(half, half + shadowOffsetY),
                D2D1::Point2F(0.0f, 0.0f),
                shadowRadius,
                shadowRadius),
            shCol.Get(),
            shBrush.GetAddressOf());
        if (FAILED(hr))
            return hr;
    }

    ComPtr<ID2D1GradientStopCollection> collection;
    hr = rt->CreateGradientStopCollection(stops,
                                          stopCount,
                                          D2D1_GAMMA_2_2,
                                          D2D1_EXTEND_MODE_CLAMP,
                                          collection.GetAddressOf());
    if (FAILED(hr))
        return hr;
    ComPtr<ID2D1RadialGradientBrush> brush;
    hr = rt->CreateRadialGradientBrush(
        D2D1::RadialGradientBrushProperties(
            D2D1::Point2F(half, half), D2D1::Point2F(0.0f, 0.0f), half, half),
        collection.Get(),
        brush.GetAddressOf());
    if (FAILED(hr))
        return hr;

    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    if (shBrush)
    {
        rt->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(half, half + shadowOffsetY),
                          shadowRadius,
                          shadowRadius),
            shBrush.Get());
    }
    rt->FillEllipse(
        D2D1::Ellipse(D2D1::Point2F(half, half), half, half), brush.Get());
    hr = rt->EndDraw();
    if (FAILED(hr))
        return hr;

    return rt->GetBitmap(outBitmap.GetAddressOf());
}

void DrawCrystalArmSkeleton(ID2D1RenderTarget *rt,
                            ID2D1Brush        *brush,
                            ID2D1StrokeStyle  *roundStroke,
                            float              kHalf,
                            float              kArmR,
                            const float       *branchStops,
                            int                stopCount,
                            float              mainWidth,
                            float              subWidth,
                            float              offsetY) noexcept
{
    for (int i = 0; i < 6; ++i)
    {
        const float angleDeg = static_cast<float>(i) * 60.0f;
        rt->SetTransform(
            D2D1::Matrix3x2F::Rotation(angleDeg, D2D1::Point2F(kHalf, kHalf)));
        const float cy = kHalf + offsetY;
        rt->DrawLine(D2D1::Point2F(kHalf, cy),
                     D2D1::Point2F(kHalf, cy - kArmR),
                     brush,
                     mainWidth,
                     roundStroke);
        for (int si = 0; si < stopCount; ++si)
        {
            const float t   = branchStops[si];
            const float len = kArmR * 0.30f * (1.08f - t * 0.40f);
            const float y   = cy - kArmR * t;
            rt->DrawLine(D2D1::Point2F(kHalf, y),
                         D2D1::Point2F(kHalf - len * 0.80f, y - len * 0.56f),
                         brush,
                         subWidth,
                         roundStroke);
            rt->DrawLine(D2D1::Point2F(kHalf, y),
                         D2D1::Point2F(kHalf + len * 0.80f, y - len * 0.56f),
                         brush,
                         subWidth,
                         roundStroke);
        }
    }
    rt->SetTransform(D2D1::Matrix3x2F::Identity());
}

// Mode-A Soft-Core Feathered Blossom Crystal + True Iridescent Branch Shimmer!
HRESULT CreateTwilightBlossomCrystalSprite(ID2D1Factory1       *factory,
                                           ID2D1DeviceContext  *ctx,
                                           std::uint32_t        variant,
                                           bool                 iridescentOverlay,
                                           bool                 lightBackdrop,
                                           ComPtr<ID2D1Bitmap> &outBitmap)
{
    constexpr float kSide = 128.0f;
    constexpr float kHalf = 64.0f;
    constexpr float kArmR = 42.0f;

    ComPtr<ID2D1BitmapRenderTarget> rt;
    HRESULT hr = ctx->CreateCompatibleRenderTarget(
        D2D1::SizeF(kSide, kSide),
        D2D1::SizeU(128U, 128U),
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                          D2D1_ALPHA_MODE_PREMULTIPLIED),
        D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE,
        rt.GetAddressOf());
    if (FAILED(hr))
        return hr;
    rt->SetDpi(96.0f, 96.0f);
    rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    ComPtr<ID2D1StrokeStyle> roundStroke;
    hr = factory->CreateStrokeStyle(
        D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND,
                                    D2D1_CAP_STYLE_ROUND,
                                    D2D1_CAP_STYLE_ROUND,
                                    D2D1_LINE_JOIN_ROUND),
        nullptr,
        0,
        roundStroke.GetAddressOf());
    if (FAILED(hr))
        return hr;

    const float stops2[2] = {0.44f, 0.72f};
    const float stops3[3] = {0.36f, 0.64f, 0.84f};
    const float *branchStops = (variant == 0U) ? stops2 : stops3;
    const int    stopCount   = (variant == 0U) ? 2 : 3;

    const D2D1_COLOR_F shadowColor =
        lightBackdrop ? D2D1::ColorF(0.188f, 0.298f, 0.478f, 0.44f)
                      : D2D1::ColorF(0.259f, 0.369f, 0.541f, 0.28f);
    const float shadowOffY = lightBackdrop ? 3.0f : 2.4f;

    const D2D1_GRADIENT_STOP shCoreStops[3] = {
        {0.00f, D2D1::ColorF(shadowColor.r, shadowColor.g, shadowColor.b,
                             shadowColor.a * 0.52f)},
        {0.55f, D2D1::ColorF(shadowColor.r, shadowColor.g, shadowColor.b,
                             shadowColor.a * 0.16f)},
        {1.00f, D2D1::ColorF(shadowColor.r, shadowColor.g, shadowColor.b, 0.0f)},
    };
    ComPtr<ID2D1GradientStopCollection> shCoreCol;
    hr = rt->CreateGradientStopCollection(
        shCoreStops, 3U, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP,
        shCoreCol.GetAddressOf());
    if (FAILED(hr))
        return hr;
    ComPtr<ID2D1RadialGradientBrush> shCoreBrush;
    hr = rt->CreateRadialGradientBrush(
        D2D1::RadialGradientBrushProperties(
            D2D1::Point2F(kHalf, kHalf + shadowOffY),
            D2D1::Point2F(0.0f, 0.0f),
            kArmR * 1.15f,
            kArmR * 1.15f),
        shCoreCol.Get(),
        shCoreBrush.GetAddressOf());
    if (FAILED(hr))
        return hr;
    ComPtr<ID2D1SolidColorBrush> shArmBrush;
    hr = rt->CreateSolidColorBrush(shadowColor, shArmBrush.GetAddressOf());
    if (FAILED(hr))
        return hr;

    if (iridescentOverlay)
    {
        const D2D1_GRADIENT_STOP bloomStops[4] = {
            {0.00f, lightBackdrop ? D2D1::ColorF(0.329f, 0.761f, 0.949f, 0.42f)
                                  : D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.90f)},
            {0.34f, lightBackdrop ? D2D1::ColorF(0.612f, 0.525f, 0.918f, 0.24f)
                                  : D2D1::ColorF(0.62f, 0.89f, 1.00f, 0.44f)},
            {0.68f, lightBackdrop ? D2D1::ColorF(0.612f, 0.525f, 0.918f, 0.12f)
                                  : D2D1::ColorF(0.85f, 0.72f, 1.00f, 0.24f)},
            {1.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f)},
        };
        ComPtr<ID2D1GradientStopCollection> bloomCol;
        hr = rt->CreateGradientStopCollection(bloomStops,
                                              4U,
                                              D2D1_GAMMA_2_2,
                                              D2D1_EXTEND_MODE_CLAMP,
                                              bloomCol.GetAddressOf());
        if (FAILED(hr))
            return hr;
        ComPtr<ID2D1RadialGradientBrush> bloomBrush;
        hr = rt->CreateRadialGradientBrush(
            D2D1::RadialGradientBrushProperties(D2D1::Point2F(kHalf, kHalf),
                                                D2D1::Point2F(0.0f, 0.0f),
                                                kArmR * 1.22f,
                                                kArmR * 1.22f),
            bloomCol.Get(),
            bloomBrush.GetAddressOf());
        if (FAILED(hr))
            return hr;

        const D2D1_GRADIENT_STOP irStops[3] = {
            {0.00f, lightBackdrop ? D2D1::ColorF(0.267f, 0.635f, 0.878f, 0.98f)
                                  : D2D1::ColorF(0.48f, 0.91f, 1.00f, 0.96f)},
            {0.48f, lightBackdrop ? D2D1::ColorF(0.949f, 0.976f, 1.000f, 1.00f)
                                  : D2D1::ColorF(1.00f, 1.00f, 1.00f, 1.00f)},
            {1.00f, lightBackdrop ? D2D1::ColorF(0.557f, 0.455f, 0.855f, 0.96f)
                                  : D2D1::ColorF(0.88f, 0.71f, 1.00f, 0.96f)},
        };
        ComPtr<ID2D1GradientStopCollection> irCol;
        hr = rt->CreateGradientStopCollection(irStops,
                                              3U,
                                              D2D1_GAMMA_2_2,
                                              D2D1_EXTEND_MODE_CLAMP,
                                              irCol.GetAddressOf());
        if (FAILED(hr))
            return hr;
        ComPtr<ID2D1LinearGradientBrush> irBrush;
        hr = rt->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(
                D2D1::Point2F(kHalf - kArmR, kHalf - kArmR),
                D2D1::Point2F(kHalf + kArmR, kHalf + kArmR)),
            irCol.Get(),
            irBrush.GetAddressOf());
        if (FAILED(hr))
            return hr;

        rt->BeginDraw();
        rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
        rt->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(kHalf, kHalf + shadowOffY),
                          kArmR * 1.15f,
                          kArmR * 1.15f),
            shCoreBrush.Get());
        DrawCrystalArmSkeleton(rt.Get(),
                               shArmBrush.Get(),
                               roundStroke.Get(),
                               kHalf,
                               kArmR,
                               branchStops,
                               stopCount,
                               5.2f,
                               3.5f,
                               shadowOffY);
        rt->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(kHalf, kHalf), kArmR * 1.22f, kArmR * 1.22f),
            bloomBrush.Get());

        for (int i = 0; i < 6; ++i)
        {
            const float angleDeg = static_cast<float>(i) * 60.0f;
            rt->SetTransform(
                D2D1::Matrix3x2F::Rotation(angleDeg, D2D1::Point2F(kHalf, kHalf)));
            irBrush->SetTransform(
                D2D1::Matrix3x2F::Rotation(-angleDeg, D2D1::Point2F(kHalf, kHalf)));

            rt->DrawLine(D2D1::Point2F(kHalf, kHalf),
                         D2D1::Point2F(kHalf, kHalf - kArmR),
                         irBrush.Get(),
                         2.9f,
                         roundStroke.Get());

            for (int si = 0; si < stopCount; ++si)
            {
                const float t   = branchStops[si];
                const float len = kArmR * 0.29f * (1.08f - t * 0.40f);
                const float y   = kHalf - kArmR * t;
                rt->DrawLine(D2D1::Point2F(kHalf, y),
                             D2D1::Point2F(kHalf - len * 0.80f, y - len * 0.56f),
                             irBrush.Get(),
                             2.0f,
                             roundStroke.Get());
                rt->DrawLine(D2D1::Point2F(kHalf, y),
                             D2D1::Point2F(kHalf + len * 0.80f, y - len * 0.56f),
                             irBrush.Get(),
                             2.0f,
                             roundStroke.Get());
            }
        }
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        hr = rt->EndDraw();
        if (FAILED(hr))
            return hr;
        return rt->GetBitmap(outBitmap.GetAddressOf());
    }

    // Dual-contrast crystal body: soft ambient ice shadow + glacier-blue facet + bright specular arms
    const D2D1_GRADIENT_STOP coreStops[3] = {
        {0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, lightBackdrop ? 0.92f : 0.84f)},
        {0.38f, lightBackdrop ? D2D1::ColorF(0.761f, 0.867f, 0.973f, 0.56f)
                              : D2D1::ColorF(0.769f, 0.863f, 0.973f, 0.36f)},
        {1.00f, lightBackdrop ? D2D1::ColorF(0.412f, 0.596f, 0.812f, 0.0f)
                              : D2D1::ColorF(0.541f, 0.682f, 0.871f, 0.0f)},
    };
    ComPtr<ID2D1GradientStopCollection> coreCol;
    hr = rt->CreateGradientStopCollection(
        coreStops, 3U, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, coreCol.GetAddressOf());
    if (FAILED(hr))
        return hr;
    ComPtr<ID2D1RadialGradientBrush> coreBrush;
    hr = rt->CreateRadialGradientBrush(
        D2D1::RadialGradientBrushProperties(D2D1::Point2F(kHalf, kHalf),
                                            D2D1::Point2F(0.0f, 0.0f),
                                            kArmR * 0.96f,
                                            kArmR * 0.96f),
        coreCol.Get(),
        coreBrush.GetAddressOf());
    if (FAILED(hr))
        return hr;

    const D2D1_GRADIENT_STOP armStops[3] = {
        {0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.00f)},
        {lightBackdrop ? 0.48f : 0.62f,
         lightBackdrop ? D2D1::ColorF(0.761f, 0.867f, 0.973f, 0.96f)
                       : D2D1::ColorF(0.831f, 0.906f, 0.988f, 0.92f)},
        {1.00f, lightBackdrop ? D2D1::ColorF(0.412f, 0.596f, 0.812f, 0.82f)
                              : D2D1::ColorF(0.659f, 0.780f, 0.925f, 0.42f)},
    };
    ComPtr<ID2D1GradientStopCollection> armCol;
    hr = rt->CreateGradientStopCollection(
        armStops, 3U, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, armCol.GetAddressOf());
    if (FAILED(hr))
        return hr;
    ComPtr<ID2D1LinearGradientBrush> armBrush;
    hr = rt->CreateLinearGradientBrush(
        D2D1::LinearGradientBrushProperties(D2D1::Point2F(kHalf, kHalf),
                                            D2D1::Point2F(kHalf, kHalf - kArmR)),
        armCol.Get(),
        armBrush.GetAddressOf());
    if (FAILED(hr))
        return hr;

    ComPtr<ID2D1SolidColorBrush> facetBrush;
    hr = rt->CreateSolidColorBrush(
        lightBackdrop ? D2D1::ColorF(0.282f, 0.463f, 0.698f, 0.58f)
                      : D2D1::ColorF(0.510f, 0.659f, 0.855f, 0.32f),
        facetBrush.GetAddressOf());
    if (FAILED(hr))
        return hr;

    ComPtr<ID2D1SolidColorBrush> featherPetalBrush;
    hr = rt->CreateSolidColorBrush(
        lightBackdrop ? D2D1::ColorF(0.643f, 0.792f, 0.949f, 0.48f)
                      : D2D1::ColorF(0.800f, 0.878f, 0.973f, 0.36f),
        featherPetalBrush.GetAddressOf());
    if (FAILED(hr))
        return hr;

    const D2D1_GRADIENT_STOP pinStops[2] = {
        {0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.95f)},
        {1.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f)},
    };
    ComPtr<ID2D1GradientStopCollection> pinCol;
    ComPtr<ID2D1RadialGradientBrush>    pinBrush;
    if (lightBackdrop)
    {
        hr = rt->CreateGradientStopCollection(
            pinStops, 2U, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP,
            pinCol.GetAddressOf());
        if (FAILED(hr))
            return hr;
        hr = rt->CreateRadialGradientBrush(
            D2D1::RadialGradientBrushProperties(
                D2D1::Point2F(kHalf, kHalf), D2D1::Point2F(0.0f, 0.0f), 8.0f, 8.0f),
            pinCol.Get(),
            pinBrush.GetAddressOf());
        if (FAILED(hr))
            return hr;
    }

    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    rt->FillEllipse(
        D2D1::Ellipse(D2D1::Point2F(kHalf, kHalf + shadowOffY),
                      kArmR * 1.15f,
                      kArmR * 1.15f),
        shCoreBrush.Get());
    DrawCrystalArmSkeleton(rt.Get(),
                           shArmBrush.Get(),
                           roundStroke.Get(),
                           kHalf,
                           kArmR,
                           branchStops,
                           stopCount,
                           4.8f,
                           3.2f,
                           shadowOffY);

    rt->FillEllipse(
        D2D1::Ellipse(D2D1::Point2F(kHalf, kHalf), kArmR * 0.96f, kArmR * 0.96f),
        coreBrush.Get());

    for (int i = 0; i < 6; ++i)
    {
        const float angleDeg = static_cast<float>(i) * 60.0f;
        rt->SetTransform(
            D2D1::Matrix3x2F::Rotation(angleDeg, D2D1::Point2F(kHalf, kHalf)));
        rt->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(kHalf, kHalf - kArmR * 0.52f),
                          4.4f,
                          kArmR * 0.44f),
            featherPetalBrush.Get());
    }
    rt->SetTransform(D2D1::Matrix3x2F::Identity());

    DrawCrystalArmSkeleton(rt.Get(),
                           facetBrush.Get(),
                           roundStroke.Get(),
                           kHalf,
                           kArmR,
                           branchStops,
                           stopCount,
                           lightBackdrop ? 3.35f : 3.1f,
                           lightBackdrop ? 2.4f : 2.2f,
                           0.75f);

    for (int i = 0; i < 6; ++i)
    {
        const float angleDeg = static_cast<float>(i) * 60.0f;
        rt->SetTransform(
            D2D1::Matrix3x2F::Rotation(angleDeg, D2D1::Point2F(kHalf, kHalf)));

        rt->DrawLine(D2D1::Point2F(kHalf, kHalf),
                     D2D1::Point2F(kHalf, kHalf - kArmR),
                     armBrush.Get(),
                     2.2f,
                     roundStroke.Get());

        for (int si = 0; si < stopCount; ++si)
        {
            const float t   = branchStops[si];
            const float len = kArmR * 0.30f * (1.08f - t * 0.40f);
            const float y   = kHalf - kArmR * t;
            rt->DrawLine(D2D1::Point2F(kHalf, y),
                         D2D1::Point2F(kHalf - len * 0.80f, y - len * 0.56f),
                         armBrush.Get(),
                         1.65f,
                         roundStroke.Get());
            rt->DrawLine(D2D1::Point2F(kHalf, y),
                         D2D1::Point2F(kHalf + len * 0.80f, y - len * 0.56f),
                         armBrush.Get(),
                         1.65f,
                         roundStroke.Get());
        }
    }
    rt->SetTransform(D2D1::Matrix3x2F::Identity());
    if (pinBrush)
    {
        rt->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(kHalf, kHalf), 8.0f, 8.0f),
            pinBrush.Get());
    }
    hr = rt->EndDraw();
    if (FAILED(hr))
        return hr;

    return rt->GetBitmap(outBitmap.GetAddressOf());
}

// Irregular Multi-Lobe Organic Snow Flock Sprite (matches photographic snow tufts!)
HRESULT CreateOrganicSnowFlockSprite(ID2D1DeviceContext  *ctx,
                                     std::uint32_t        variant,
                                     bool                 lightBackdrop,
                                     ComPtr<ID2D1Bitmap> &outBitmap)
{
    constexpr float kSide = 64.0f;
    constexpr float kHalf = 32.0f;

    ComPtr<ID2D1BitmapRenderTarget> rt;
    HRESULT hr = ctx->CreateCompatibleRenderTarget(
        D2D1::SizeF(kSide, kSide),
        D2D1::SizeU(64U, 64U),
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                          D2D1_ALPHA_MODE_PREMULTIPLIED),
        D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE,
        rt.GetAddressOf());
    if (FAILED(hr))
        return hr;
    rt->SetDpi(96.0f, 96.0f);

    const D2D1_COLOR_F shRgb =
        lightBackdrop ? D2D1::ColorF(0.188f, 0.298f, 0.478f, 0.36f)
                      : D2D1::ColorF(0.259f, 0.369f, 0.541f, 0.24f);
    const float shOffY = lightBackdrop ? 2.3f : 2.1f;

    const D2D1_GRADIENT_STOP shStops[3] = {
        {0.00f, D2D1::ColorF(shRgb.r, shRgb.g, shRgb.b, shRgb.a * 0.88f)},
        {0.55f, D2D1::ColorF(shRgb.r, shRgb.g, shRgb.b, shRgb.a * 0.34f)},
        {1.00f, D2D1::ColorF(shRgb.r, shRgb.g, shRgb.b, 0.0f)},
    };
    ComPtr<ID2D1GradientStopCollection> shCol;
    hr = rt->CreateGradientStopCollection(
        shStops, 3U, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, shCol.GetAddressOf());
    if (FAILED(hr))
        return hr;

    const D2D1_GRADIENT_STOP mistStops[3] = {
        {0.00f, lightBackdrop ? D2D1::ColorF(0.463f, 0.620f, 0.831f, 0.28f)
                              : D2D1::ColorF(0.580f, 0.702f, 0.871f, 0.24f)},
        {0.55f, lightBackdrop ? D2D1::ColorF(0.267f, 0.408f, 0.627f, 0.12f)
                              : D2D1::ColorF(0.384f, 0.510f, 0.698f, 0.09f)},
        {1.00f, D2D1::ColorF(0.384f, 0.510f, 0.698f, 0.0f)},
    };
    ComPtr<ID2D1GradientStopCollection> mistCol;
    hr = rt->CreateGradientStopCollection(
        mistStops, 3U, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, mistCol.GetAddressOf());
    if (FAILED(hr))
        return hr;
    ComPtr<ID2D1RadialGradientBrush> mistBrush;
    hr = rt->CreateRadialGradientBrush(
        D2D1::RadialGradientBrushProperties(
            D2D1::Point2F(kHalf, kHalf), D2D1::Point2F(0.0f, 0.0f), 26.0f, 26.0f),
        mistCol.Get(),
        mistBrush.GetAddressOf());
    if (FAILED(hr))
        return hr;

    const D2D1_GRADIENT_STOP lobeStops[4] = {
        {0.00f, D2D1::ColorF(1.00f, 1.00f, 1.00f, lightBackdrop ? 0.99f : 0.98f)},
        {lightBackdrop ? 0.36f : 0.40f,
         lightBackdrop ? D2D1::ColorF(0.831f, 0.906f, 0.980f, 0.88f)
                       : D2D1::ColorF(0.910f, 0.949f, 1.000f, 0.80f)},
        {lightBackdrop ? 0.72f : 0.74f,
         lightBackdrop ? D2D1::ColorF(0.463f, 0.635f, 0.839f, 0.36f)
                       : D2D1::ColorF(0.604f, 0.722f, 0.886f, 0.28f)},
        {1.00f, lightBackdrop ? D2D1::ColorF(0.306f, 0.463f, 0.682f, 0.0f)
                              : D2D1::ColorF(0.510f, 0.635f, 0.824f, 0.0f)},
    };
    ComPtr<ID2D1GradientStopCollection> lobeCol;
    hr = rt->CreateGradientStopCollection(
        lobeStops, 4U, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, lobeCol.GetAddressOf());
    if (FAILED(hr))
        return hr;

    struct LobeSpec
    {
        float ox;
        float oy;
        float r;
    };
    const LobeSpec v0[3] = {{-3.5f, -1.0f, 11.5f},
                            {3.8f, 0.8f, 10.0f},
                            {0.0f, -2.5f, 9.0f}};
    const LobeSpec v1[4] = {{0.0f, 0.0f, 12.5f},
                            {-5.0f, 1.5f, 8.5f},
                            {4.8f, -2.0f, 8.0f},
                            {1.5f, 3.8f, 7.5f}};
    const LobeSpec v2[3] = {{-4.5f, -0.5f, 9.5f},
                            {0.0f, 0.0f, 11.5f},
                            {5.0f, 0.5f, 9.0f}};
    const LobeSpec *lobes     = (variant == 0U) ? v0 : (variant == 1U ? v1 : v2);
    const int       lobeCount = (variant == 1U) ? 4 : 3;

    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    for (int i = 0; i < lobeCount; ++i)
    {
        const float sx = kHalf + lobes[i].ox;
        const float sy = kHalf + lobes[i].oy + shOffY;
        const float sr = lobes[i].r * 1.18f;
        ComPtr<ID2D1RadialGradientBrush> sb;
        if (SUCCEEDED(rt->CreateRadialGradientBrush(
                D2D1::RadialGradientBrushProperties(
                    D2D1::Point2F(sx, sy), D2D1::Point2F(0.0f, 0.0f), sr, sr),
                shCol.Get(),
                sb.GetAddressOf())) &&
            sb)
        {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(sx, sy), sr, sr), sb.Get());
        }
    }
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kHalf, kHalf), 26.0f, 26.0f),
                    mistBrush.Get());

    for (int i = 0; i < lobeCount; ++i)
    {
        const float cx = kHalf + lobes[i].ox;
        const float cy = kHalf + lobes[i].oy;
        const float lr = lobes[i].r;
        ComPtr<ID2D1RadialGradientBrush> lb;
        if (SUCCEEDED(rt->CreateRadialGradientBrush(
                D2D1::RadialGradientBrushProperties(
                    D2D1::Point2F(cx, cy), D2D1::Point2F(0.0f, 0.0f), lr, lr),
                lobeCol.Get(),
                lb.GetAddressOf())) &&
            lb)
        {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), lr, lr), lb.Get());
        }
    }

    hr = rt->EndDraw();
    if (FAILED(hr))
        return hr;

    return rt->GetBitmap(outBitmap.GetAddressOf());
}

HRESULT CreateSomeiSakuraPetalSprite(ID2D1Factory1       *factory,
                                     ID2D1DeviceContext  *ctx,
                                     std::uint32_t        pose,
                                     ComPtr<ID2D1Bitmap> &outBitmap)
{
    constexpr float kSide  = 96.0f;
    constexpr float kHalf  = 48.0f;
    constexpr float kScale = 1.72f;
    const float     ox     = kHalf;
    const float     oy     = kHalf + 1.5f;

    ComPtr<ID2D1BitmapRenderTarget> rt;
    HRESULT hr = ctx->CreateCompatibleRenderTarget(
        D2D1::SizeF(kSide, kSide),
        D2D1::SizeU(96U, 96U),
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                          D2D1_ALPHA_MODE_PREMULTIPLIED),
        D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE,
        rt.GetAddressOf());
    if (FAILED(hr))
        return hr;
    rt->SetDpi(96.0f, 96.0f);
    rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    ComPtr<ID2D1PathGeometry> bodyGeo;
    hr = factory->CreatePathGeometry(bodyGeo.GetAddressOf());
    if (FAILED(hr))
        return hr;
    ComPtr<ID2D1GeometrySink> sink;
    hr = bodyGeo->Open(sink.GetAddressOf());
    if (FAILED(hr))
        return hr;

    auto pt = [ox, oy, kScale](float dx, float dy) noexcept {
        return D2D1::Point2F(ox + dx * kScale, oy + dy * kScale);
    };

    if (pose == 1U)
    {
        sink->BeginFigure(pt(0.0f, 22.0f), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddBezier(
            D2D1::BezierSegment(pt(-13.0f, 12.0f), pt(-16.0f, -9.0f), pt(-5.5f, -24.0f)));
        sink->AddQuadraticBezier(
            D2D1::QuadraticBezierSegment(pt(-1.2f, -19.5f), pt(0.8f, -19.0f)));
        sink->AddQuadraticBezier(
            D2D1::QuadraticBezierSegment(pt(4.0f, -21.0f), pt(6.8f, -23.5f)));
        sink->AddBezier(
            D2D1::BezierSegment(pt(13.5f, -10.0f), pt(9.5f, 11.0f), pt(0.0f, 22.0f)));
    }
    else if (pose == 2U)
    {
        sink->BeginFigure(pt(0.0f, 22.0f), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddBezier(
            D2D1::BezierSegment(pt(-12.0f, 10.0f), pt(-17.0f, -7.0f), pt(-5.8f, -23.5f)));
        sink->AddLine(pt(-0.5f, -19.2f));
        sink->AddLine(pt(5.8f, -24.0f));
        sink->AddBezier(
            D2D1::BezierSegment(pt(18.0f, -8.0f), pt(12.0f, 11.0f), pt(0.0f, 22.0f)));
    }
    else
    {
        sink->BeginFigure(pt(0.0f, 22.0f), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddBezier(
            D2D1::BezierSegment(pt(-15.0f, 13.0f), pt(-17.5f, -10.0f), pt(-5.8f, -23.5f)));
        sink->AddQuadraticBezier(
            D2D1::QuadraticBezierSegment(pt(-1.8f, -20.2f), pt(0.0f, -19.4f)));
        sink->AddQuadraticBezier(
            D2D1::QuadraticBezierSegment(pt(2.0f, -20.2f), pt(6.2f, -23.2f)));
        sink->AddBezier(
            D2D1::BezierSegment(pt(17.5f, -10.0f), pt(14.5f, 13.0f), pt(0.0f, 22.0f)));
    }
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    hr = sink->Close();
    if (FAILED(hr))
        return hr;

    const float baseAlpha = (pose == 3U) ? 0.84f : 1.0f;
    const D2D1_GRADIENT_STOP petalStops[4] = {
        {0.00f, D2D1::ColorF(1.000f, 0.922f, 0.949f, baseAlpha)},
        {0.42f, D2D1::ColorF(1.000f, 0.776f, 0.855f, baseAlpha)},
        {0.76f, D2D1::ColorF(1.000f, 0.620f, 0.753f, baseAlpha)},
        {1.00f, D2D1::ColorF(0.941f, 0.459f, 0.635f, baseAlpha)},
    };
    ComPtr<ID2D1GradientStopCollection> petalCol;
    hr = rt->CreateGradientStopCollection(
        petalStops, 4U, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, petalCol.GetAddressOf());
    if (FAILED(hr))
        return hr;
    ComPtr<ID2D1LinearGradientBrush> petalBrush;
    hr = rt->CreateLinearGradientBrush(
        D2D1::LinearGradientBrushProperties(
            pt(pose == 1U ? -10.0f : 0.0f, -24.0f),
            pt(pose == 1U ? 8.0f : 0.0f, 22.0f)),
        petalCol.Get(),
        petalBrush.GetAddressOf());
    if (FAILED(hr))
        return hr;

    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    // Soft warm-rose cushion glow behind foreground poses so petals stay crisp on white pages too
    if (pose != 3U)
    {
        const D2D1_GRADIENT_STOP cushStops[3] = {
            {0.00f, D2D1::ColorF(0.941f, 0.490f, 0.659f, 0.20f)},
            {0.58f, D2D1::ColorF(0.941f, 0.490f, 0.659f, 0.08f)},
            {1.00f, D2D1::ColorF(0.941f, 0.490f, 0.659f, 0.00f)},
        };
        ComPtr<ID2D1GradientStopCollection> cCol;
        ComPtr<ID2D1RadialGradientBrush>    cBrush;
        if (SUCCEEDED(rt->CreateGradientStopCollection(
                cushStops, 3U, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, cCol.GetAddressOf())) &&
            SUCCEEDED(rt->CreateRadialGradientBrush(
                D2D1::RadialGradientBrushProperties(
                    D2D1::Point2F(ox, oy), D2D1::Point2F(0.0f, 0.0f), 32.0f, 40.0f),
                cCol.Get(), cBrush.GetAddressOf())))
        {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ox, oy), 32.0f, 40.0f),
                            cBrush.Get());
        }
    }

    rt->FillGeometry(bodyGeo.Get(), petalBrush.Get());

    if (pose == 1U)
    {
        ComPtr<ID2D1PathGeometry> foldGeo;
        if (SUCCEEDED(factory->CreatePathGeometry(foldGeo.GetAddressOf())))
        {
            ComPtr<ID2D1GeometrySink> fSink;
            if (SUCCEEDED(foldGeo->Open(fSink.GetAddressOf())))
            {
                fSink->BeginFigure(pt(0.0f, 22.0f), D2D1_FIGURE_BEGIN_FILLED);
                fSink->AddBezier(D2D1::BezierSegment(
                    pt(-13.0f, 12.0f), pt(-16.0f, -9.0f), pt(-5.5f, -24.0f)));
                fSink->AddBezier(D2D1::BezierSegment(
                    pt(-6.2f, -7.0f), pt(-4.5f, 9.0f), pt(0.0f, 22.0f)));
                fSink->EndFigure(D2D1_FIGURE_END_CLOSED);
                if (SUCCEEDED(fSink->Close()))
                {
                    const D2D1_GRADIENT_STOP fStops[3] = {
                        {0.00f, D2D1::ColorF(1.000f, 0.976f, 0.988f, 0.95f)},
                        {0.70f, D2D1::ColorF(1.000f, 0.878f, 0.922f, 0.82f)},
                        {1.00f, D2D1::ColorF(0.980f, 0.722f, 0.827f, 0.44f)},
                    };
                    ComPtr<ID2D1GradientStopCollection> fCol;
                    ComPtr<ID2D1LinearGradientBrush>    fBrush;
                    if (SUCCEEDED(rt->CreateGradientStopCollection(
                            fStops, 3U, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP,
                            fCol.GetAddressOf())) &&
                        SUCCEEDED(rt->CreateLinearGradientBrush(
                            D2D1::LinearGradientBrushProperties(
                                pt(-14.0f, -20.0f), pt(-2.0f, 18.0f)),
                            fCol.Get(), fBrush.GetAddressOf())))
                    {
                        rt->FillGeometry(foldGeo.Get(), fBrush.Get());
                    }
                }
            }
        }
    }
    else
    {
        ComPtr<ID2D1Layer> clipLayer;
        if (SUCCEEDED(rt->CreateLayer(clipLayer.GetAddressOf())))
        {
            rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), bodyGeo.Get()),
                          clipLayer.Get());

            const D2D1_GRADIENT_STOP hlStops[2] = {
                {0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.56f * baseAlpha)},
                {1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.00f)},
            };
            ComPtr<ID2D1GradientStopCollection> hlCol;
            ComPtr<ID2D1RadialGradientBrush>    hlBrush;
            if (SUCCEEDED(rt->CreateGradientStopCollection(
                    hlStops, 2U, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP,
                    hlCol.GetAddressOf())) &&
                SUCCEEDED(rt->CreateRadialGradientBrush(
                    D2D1::RadialGradientBrushProperties(
                        pt(-3.0f, -7.0f), D2D1::Point2F(0.0f, 0.0f), 17.0f * kScale,
                        17.0f * kScale),
                    hlCol.Get(), hlBrush.GetAddressOf())))
            {
                rt->FillEllipse(
                    D2D1::Ellipse(pt(-3.0f, -7.0f), 17.0f * kScale, 17.0f * kScale),
                    hlBrush.Get());
            }

            if (pose == 0U)
            {
                ComPtr<ID2D1SolidColorBrush> veinBrush;
                if (SUCCEEDED(rt->CreateSolidColorBrush(
                        D2D1::ColorF(0.922f, 0.431f, 0.616f, 0.28f),
                        veinBrush.GetAddressOf())))
                {
                    constexpr float kBends[3] = {-5.5f, 0.0f, 5.5f};
                    for (float bend : kBends)
                    {
                        ComPtr<ID2D1PathGeometry> vGeo;
                        ComPtr<ID2D1GeometrySink> vSink;
                        if (SUCCEEDED(factory->CreatePathGeometry(vGeo.GetAddressOf())) &&
                            SUCCEEDED(vGeo->Open(vSink.GetAddressOf())))
                        {
                            vSink->BeginFigure(pt(0.0f, 20.0f),
                                               D2D1_FIGURE_BEGIN_HOLLOW);
                            vSink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
                                pt(bend * 0.65f, 2.0f), pt(bend, -17.0f)));
                            vSink->EndFigure(D2D1_FIGURE_END_OPEN);
                            if (SUCCEEDED(vSink->Close()))
                                rt->DrawGeometry(vGeo.Get(), veinBrush.Get(), 1.25f);
                        }
                    }
                }
            }
            rt->PopLayer();
        }
    }

    hr = rt->EndDraw();
    if (FAILED(hr))
        return hr;
    return rt->GetBitmap(outBitmap.GetAddressOf());
}

void AddQuadraticSplineChain(ID2D1GeometrySink         *sink,
                             const std::vector<Vec2>   &pts) noexcept
{
    const std::size_t n = pts.size();
    if (n < 2U)
        return;
    if (n == 2U)
    {
        sink->AddLine(D2D1::Point2F(pts[1].x, pts[1].y));
        return;
    }
    if (n == 3U)
    {
        sink->AddQuadraticBezier(
            D2D1::QuadraticBezierSegment(D2D1::Point2F(pts[1].x, pts[1].y),
                                         D2D1::Point2F(pts[2].x, pts[2].y)));
        return;
    }
    const D2D1_POINT_2F firstMid = D2D1::Point2F(
        0.5f * (pts[0].x + pts[1].x), 0.5f * (pts[0].y + pts[1].y));
    sink->AddLine(firstMid);
    for (std::size_t i = 1U; i + 2U < n; ++i)
    {
        const D2D1_POINT_2F ctrl = D2D1::Point2F(pts[i].x, pts[i].y);
        const D2D1_POINT_2F mid = D2D1::Point2F(
            0.5f * (pts[i].x + pts[i + 1U].x),
            0.5f * (pts[i].y + pts[i + 1U].y));
        sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(ctrl, mid));
    }
    sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
        D2D1::Point2F(pts[n - 2U].x, pts[n - 2U].y),
        D2D1::Point2F(pts[n - 1U].x, pts[n - 1U].y)));
}

HRESULT BuildSnowVectorMesh(ID2D1Factory1                          *factory,
                            const std::vector<SnowDriftContourSpan> &spans,
                            SnowVectorMesh                         &outMesh)
{
    outMesh = {};
    if (factory == nullptr || spans.empty())
        return S_OK;

    ComPtr<ID2D1PathGeometry> fillPath;
    HRESULT hr = factory->CreatePathGeometry(fillPath.GetAddressOf());
    if (FAILED(hr))
        return hr;

    ComPtr<ID2D1PathGeometry> crestPath;
    hr = factory->CreatePathGeometry(crestPath.GetAddressOf());
    if (FAILED(hr))
        return hr;

    ComPtr<ID2D1GeometrySink> fillSink;
    hr = fillPath->Open(fillSink.GetAddressOf());
    if (FAILED(hr))
        return hr;

    ComPtr<ID2D1GeometrySink> crestSink;
    hr = crestPath->Open(crestSink.GetAddressOf());
    if (FAILED(hr))
        return hr;

    float minY     = 1.0e9f;
    float maxY     = -1.0e9f;
    bool  hasAny   = false;

    for (const SnowDriftContourSpan &span : spans)
    {
        if (span.upperCurve.size() < 3U || span.lowerBase.empty())
            continue;
        hasAny = true;
        for (const Vec2 &pt : span.upperCurve)
        {
            minY = std::min(minY, pt.y);
            maxY = std::max(maxY, pt.y);
        }
        for (const Vec2 &pt : span.lowerBase)
        {
            minY = std::min(minY, pt.y);
            maxY = std::max(maxY, pt.y);
        }

        const D2D1_POINT_2F startPt =
            D2D1::Point2F(span.upperCurve[0].x, span.upperCurve[0].y);

        fillSink->BeginFigure(startPt, D2D1_FIGURE_BEGIN_FILLED);
        AddQuadraticSplineChain(fillSink.Get(), span.upperCurve);
        for (const Vec2 &basePt : span.lowerBase)
            fillSink->AddLine(D2D1::Point2F(basePt.x, basePt.y));
        fillSink->EndFigure(D2D1_FIGURE_END_CLOSED);

        crestSink->BeginFigure(startPt, D2D1_FIGURE_BEGIN_HOLLOW);
        AddQuadraticSplineChain(crestSink.Get(), span.upperCurve);
        crestSink->EndFigure(D2D1_FIGURE_END_OPEN);
    }

    const HRESULT closeFillHr  = fillSink->Close();
    const HRESULT closeCrestHr = crestSink->Close();
    if (FAILED(closeFillHr))
        return closeFillHr;
    if (FAILED(closeCrestHr))
        return closeCrestHr;

    if (!hasAny)
        return S_OK;

    outMesh.fillGeometry  = std::move(fillPath);
    outMesh.crestGeometry = std::move(crestPath);
    outMesh.minY          = minY;
    outMesh.maxY          = maxY;
    return S_OK;
}

}  // namespace

HRESULT DreamySnowRenderer::BindBackBuffer(float dpiX, float dpiY)
{
    ComPtr<IDXGISurface> surface;
    HRESULT hr = swapChain_->GetBuffer(0, IID_PPV_ARGS(surface.GetAddressOf()));
    if (FAILED(hr))
        return hr;

    const auto props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                          D2D1_ALPHA_MODE_PREMULTIPLIED),
        dpiX,
        dpiY);
    hr = context_->CreateBitmapFromDxgiSurface(
        surface.Get(), props, backBuffer_.GetAddressOf());
    if (FAILED(hr))
        return hr;

    context_->SetTarget(backBuffer_.Get());
    context_->SetDpi(dpiX, dpiY);
    dpiX_ = dpiX;
    dpiY_ = dpiY;
    return S_OK;
}

HRESULT DreamySnowRenderer::EnsureDeviceResources(HWND  window,
                                                  UINT  width,
                                                  UINT  height,
                                                  float dpiX,
                                                  float dpiY)
{
    if (window_ != nullptr && window_ != window)
        DiscardDeviceResources();

    if (swapChain_)
    {
        if (width_ != width || height_ != height)
        {
            context_->SetTarget(nullptr);
            backBuffer_.Reset();
            HRESULT hr = context_->Flush();
            if (FAILED(hr))
                return hr;
            hr = swapChain_->ResizeBuffers(
                0, width, height, DXGI_FORMAT_UNKNOWN, 0);
            if (FAILED(hr))
                return hr;
            hr = BindBackBuffer(dpiX, dpiY);
            if (FAILED(hr))
                return hr;
            width_  = width;
            height_ = height;
            ++stats_.resizeCount;
        }
        else if (dpiX_ != dpiX || dpiY_ != dpiY)
        {
            context_->SetDpi(dpiX, dpiY);
            dpiX_ = dpiX;
            dpiY_ = dpiY;
        }
        return S_OK;
    }

    HRESULT hr = S_OK;
    if (!factory_)
    {
        hr = D2D1CreateFactory(
            D2D1_FACTORY_TYPE_SINGLE_THREADED, factory_.GetAddressOf());
        if (FAILED(hr))
            return hr;
    }

    hr = D3D11CreateDevice(nullptr,
                           D3D_DRIVER_TYPE_HARDWARE,
                           nullptr,
                           D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                           nullptr,
                           0,
                           D3D11_SDK_VERSION,
                           d3dDevice_.GetAddressOf(),
                           nullptr,
                           nullptr);
    if (FAILED(hr))
    {
        hr = D3D11CreateDevice(nullptr,
                               D3D_DRIVER_TYPE_WARP,
                               nullptr,
                               D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                               nullptr,
                               0,
                               D3D11_SDK_VERSION,
                               d3dDevice_.GetAddressOf(),
                               nullptr,
                               nullptr);
    }
    if (FAILED(hr))
        return hr;

    ComPtr<IDXGIDevice1> dxgiDevice;
    hr = d3dDevice_.As(&dxgiDevice);
    if (FAILED(hr))
        return hr;
    hr = dxgiDevice->SetMaximumFrameLatency(1);
    if (FAILED(hr))
        return hr;

    hr = factory_->CreateDevice(dxgiDevice.Get(), d2dDevice_.GetAddressOf());
    if (FAILED(hr))
        return hr;
    hr = d2dDevice_->CreateDeviceContext(
        D2D1_DEVICE_CONTEXT_OPTIONS_NONE, context_.GetAddressOf());
    if (FAILED(hr))
        return hr;

    if (SUCCEEDED(context_.As(&context3_)) && context3_)
        (void)context3_->CreateSpriteBatch(spriteBatch_.ReleaseAndGetAddressOf());

    ComPtr<IDXGIAdapter> adapter;
    hr = dxgiDevice->GetAdapter(adapter.GetAddressOf());
    if (FAILED(hr))
        return hr;
    ComPtr<IDXGIFactory2> dxgiFactory;
    hr = adapter->GetParent(IID_PPV_ARGS(dxgiFactory.GetAddressOf()));
    if (FAILED(hr))
        return hr;

    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width              = width;
    desc.Height             = height;
    desc.Format             = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count   = 1;
    desc.BufferUsage        = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount        = 2;
    desc.Scaling            = DXGI_SCALING_STRETCH;
    desc.SwapEffect         = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode          = DXGI_ALPHA_MODE_PREMULTIPLIED;

    hr = dxgiFactory->CreateSwapChainForComposition(
        d3dDevice_.Get(), &desc, nullptr, swapChain_.GetAddressOf());
    if (FAILED(hr))
        return hr;

    hr = BindBackBuffer(dpiX, dpiY);
    if (FAILED(hr))
        return hr;

    hr = DCompositionCreateDevice(
        dxgiDevice.Get(), IID_PPV_ARGS(compositionDevice_.GetAddressOf()));
    if (FAILED(hr))
        return hr;
    hr = compositionDevice_->CreateTargetForHwnd(
        window, TRUE, compositionTarget_.GetAddressOf());
    if (FAILED(hr))
        return hr;
    hr = compositionDevice_->CreateVisual(visual_.GetAddressOf());
    if (FAILED(hr))
        return hr;
    hr = visual_->SetContent(swapChain_.Get());
    if (FAILED(hr))
        return hr;
    hr = compositionTarget_->SetRoot(visual_.Get());
    if (FAILED(hr))
        return hr;
    hr = compositionDevice_->Commit();
    if (FAILED(hr))
        return hr;

    window_       = window;
    width_        = width;
    height_       = height;
    spritesReady_ = false;
    ++stats_.deviceCreateCount;
    stats_.active = true;
    return S_OK;
}

HRESULT DreamySnowRenderer::EnsurePaletteResources(DreamyPalette palette,
                                                   bool          lightBackdrop)
{
    if (spritesReady_ && cachedPalette_ == palette &&
        cachedLightBackdrop_ == lightBackdrop)
    {
        return S_OK;
    }

    const DreamyPaletteSpec spec     = getDreamyPaletteSpec(palette);
    const bool              twilight = (palette == DreamyPalette::twilightSnowscape);

    if (twilight)
    {
        // Mode-A Soft-Core Feathered Blossom Crystals + Iridescent Branch Shimmer
        for (std::uint32_t i = 0; i < 2U; ++i)
        {
            crystalSprites_[i].Reset();
            crystalShimmerSprites_[i].Reset();
            HRESULT hr = CreateTwilightBlossomCrystalSprite(
                factory_.Get(),
                context_.Get(),
                i,
                false,
                lightBackdrop,
                crystalSprites_[i]);
            if (FAILED(hr))
                return hr;
            hr = CreateTwilightBlossomCrystalSprite(factory_.Get(),
                                                    context_.Get(),
                                                    i,
                                                    true,
                                                    lightBackdrop,
                                                    crystalShimmerSprites_[i]);
            if (FAILED(hr))
                return hr;
        }
        crystalSprites_[2] = crystalSprites_[0];
        crystalSprites_[3] = crystalSprites_[1];

        // Starry snow grain (crisp white pinpoint + cool shadow cushion for light backdrops)
        starGrainSprite_.Reset();
        const D2D1_GRADIENT_STOP starShStops[3] = {
            {0.00f, lightBackdrop ? D2D1::ColorF(0.188f, 0.298f, 0.478f, 0.38f)
                                  : D2D1::ColorF(0.259f, 0.369f, 0.541f, 0.26f)},
            {0.45f, lightBackdrop ? D2D1::ColorF(0.188f, 0.298f, 0.478f, 0.17f)
                                  : D2D1::ColorF(0.259f, 0.369f, 0.541f, 0.12f)},
            {1.00f, D2D1::ColorF(0.188f, 0.298f, 0.478f, 0.0f)},
        };
        const D2D1_GRADIENT_STOP starStops[5] = {
            {0.00f, lightBackdrop ? D2D1::ColorF(0.973f, 0.988f, 1.000f, 1.00f)
                                  : D2D1::ColorF(1.00f, 1.00f, 1.00f, 1.00f)},
            {0.20f, lightBackdrop ? D2D1::ColorF(0.761f, 0.867f, 0.973f, 0.95f)
                                  : D2D1::ColorF(0.910f, 0.949f, 1.000f, 0.92f)},
            {0.48f, lightBackdrop ? D2D1::ColorF(0.412f, 0.596f, 0.812f, 0.44f)
                                  : D2D1::ColorF(0.569f, 0.698f, 0.878f, 0.36f)},
            {0.78f, lightBackdrop ? D2D1::ColorF(0.251f, 0.400f, 0.620f, 0.16f)
                                  : D2D1::ColorF(0.376f, 0.502f, 0.698f, 0.12f)},
            {1.00f, D2D1::ColorF(0.251f, 0.400f, 0.620f, 0.00f)},
        };
        HRESULT hr = CreateShadowedRadialSprite(context_.Get(),
                                                32.0f,
                                                starShStops,
                                                3U,
                                                lightBackdrop ? 1.7f : 1.5f,
                                                13.5f,
                                                starStops,
                                                5U,
                                                starGrainSprite_);
        if (FAILED(hr))
            return hr;

        // 3 Irregular organic snow flock shapes
        for (std::uint32_t i = 0; i < 3U; ++i)
        {
            flockSprites_[i].Reset();
            hr = CreateOrganicSnowFlockSprite(
                context_.Get(), i, lightBackdrop, flockSprites_[i]);
            if (FAILED(hr))
                return hr;
        }

        // Soft pearlescent flash for mid snow flocks
        flockFlashSprite_.Reset();
        const D2D1_GRADIENT_STOP flashStops[5] = {
            {0.00f, D2D1::ColorF(1.00f, 1.00f, 1.00f, 1.00f)},
            {0.24f, lightBackdrop ? D2D1::ColorF(0.600f, 0.812f, 0.960f, 0.84f)
                                  : D2D1::ColorF(0.84f, 0.95f, 1.00f, 0.80f)},
            {0.55f, lightBackdrop ? D2D1::ColorF(0.412f, 0.640f, 0.890f, 0.36f)
                                  : D2D1::ColorF(0.67f, 0.84f, 1.00f, 0.30f)},
            {0.82f, lightBackdrop ? D2D1::ColorF(0.560f, 0.510f, 0.870f, 0.18f)
                                  : D2D1::ColorF(0.85f, 0.74f, 1.00f, 0.14f)},
            {1.00f, D2D1::ColorF(0.85f, 0.74f, 1.00f, 0.00f)},
        };
        hr = CreateRadialSprite(
            context_.Get(), 64.0f, flashStops, 5U, flockFlashSprite_);
        if (FAILED(hr))
            return hr;

        // Near-lens solid milky Gaussian snow puff (zero soap-bubble rim!)
        lensPuffSprite_.Reset();
        const D2D1_GRADIENT_STOP puffShStops[3] = {
            {0.00f, lightBackdrop ? D2D1::ColorF(0.220f, 0.345f, 0.541f, 0.22f)
                                  : D2D1::ColorF(0.282f, 0.400f, 0.580f, 0.14f)},
            {0.55f, lightBackdrop ? D2D1::ColorF(0.220f, 0.345f, 0.541f, 0.08f)
                                  : D2D1::ColorF(0.282f, 0.400f, 0.580f, 0.05f)},
            {1.00f, D2D1::ColorF(0.220f, 0.345f, 0.541f, 0.00f)},
        };
        const D2D1_GRADIENT_STOP puffStops[5] = {
            {0.00f, D2D1::ColorF(1.00f, 1.00f, 1.00f, lightBackdrop ? 0.66f : 0.62f)},
            {0.26f, lightBackdrop ? D2D1::ColorF(0.816f, 0.894f, 0.980f, 0.46f)
                                  : D2D1::ColorF(0.886f, 0.933f, 0.988f, 0.42f)},
            {0.56f, lightBackdrop ? D2D1::ColorF(0.533f, 0.682f, 0.863f, 0.24f)
                                  : D2D1::ColorF(0.643f, 0.753f, 0.902f, 0.19f)},
            {0.84f, lightBackdrop ? D2D1::ColorF(0.322f, 0.471f, 0.690f, 0.09f)
                                  : D2D1::ColorF(0.463f, 0.588f, 0.776f, 0.06f)},
            {1.00f, D2D1::ColorF(0.322f, 0.471f, 0.690f, 0.00f)},
        };
        hr = CreateShadowedRadialSprite(context_.Get(),
                                        96.0f,
                                        puffShStops,
                                        3U,
                                        2.5f,
                                        42.0f,
                                        puffStops,
                                        5U,
                                        lensPuffSprite_);
        if (FAILED(hr))
            return hr;
    }
    else
    {
        // Sakura Blossom: 3 full-scale sculpted Somei-Yoshino poses + soft-feathered Pose 3 for far/sweep petals
        for (std::uint32_t i = 0; i < 3U; ++i)
        {
            crystalSprites_[i].Reset();
            const HRESULT hr = CreateSomeiSakuraPetalSprite(
                factory_.Get(), context_.Get(), i, crystalSprites_[i]);
            if (FAILED(hr))
                return hr;
        }
        crystalSprites_[3] = crystalSprites_[0];

        flockSprites_[0].Reset();
        const HRESULT hr = CreateSomeiSakuraPetalSprite(
            factory_.Get(), context_.Get(), 3U, flockSprites_[0]);
        if (FAILED(hr))
            return hr;
    }

    grainDotSprite_.Reset();
    const D2D1_COLOR_F grainOuter =
        (twilight && lightBackdrop)
            ? D2D1::ColorF(0.360f, 0.520f, 0.760f, 0.0f)
            : D2D1::ColorF(spec.sandHalo.r, spec.sandHalo.g, spec.sandHalo.b, 0.0f);
    const D2D1_COLOR_F grainMid =
        (twilight && lightBackdrop)
            ? D2D1::ColorF(0.604f, 0.729f, 0.878f, 0.90f)
            : D2D1::ColorF(spec.sandBase.r, spec.sandBase.g, spec.sandBase.b, 0.85f);
    const D2D1_GRADIENT_STOP grainStops[3] = {
        {0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f)},
        {0.65f, grainMid},
        {1.00f, grainOuter},
    };
    const HRESULT hr = CreateRadialSprite(
        context_.Get(), 16.0f, grainStops, 3U, grainDotSprite_);
    if (FAILED(hr))
        return hr;

    cachedPalette_       = palette;
    cachedLightBackdrop_ = lightBackdrop;
    spritesReady_        = true;
    return S_OK;
}

HRESULT DreamySnowRenderer::EnsureSnowDriftBrushes(DreamyPalette palette,
                                                   bool          lightBackdrop)
{
    if (!snowCrestStroke_ && factory_)
    {
        const D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND,
            D2D1_CAP_STYLE_ROUND,
            D2D1_CAP_STYLE_ROUND,
            D2D1_LINE_JOIN_ROUND);
        const HRESULT hr = factory_->CreateStrokeStyle(
            props, nullptr, 0U, snowCrestStroke_.GetAddressOf());
        if (FAILED(hr))
            return hr;
    }

    if (snowBrushesReady_ && snowBrushPalette_ == palette &&
        snowBrushLightBackdrop_ == lightBackdrop && snowFillBrush_ &&
        snowCrestBrush_ && snowShadowOuterBrush_ && snowShadowInnerBrush_)
    {
        return S_OK;
    }

    const DreamySnowDriftStyle drift =
        getDreamySnowDriftStyle(palette, lightBackdrop);
    const D2D1_COLOR_F topCol = D2D1::ColorF(
        drift.top.r, drift.top.g, drift.top.b, drift.top.a);
    const D2D1_COLOR_F botCol = D2D1::ColorF(
        drift.bottom.r, drift.bottom.g, drift.bottom.b, drift.bottom.a);

    const D2D1_GRADIENT_STOP stops[2] = {
        {0.0f, topCol},
        {1.0f, botCol},
    };
    ComPtr<ID2D1GradientStopCollection> collection;
    HRESULT hr = context_->CreateGradientStopCollection(
        stops, 2U, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP,
        collection.GetAddressOf());
    if (FAILED(hr))
        return hr;

    snowFillBrush_.Reset();
    hr = context_->CreateLinearGradientBrush(
        D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.0f, 0.0f),
                                            D2D1::Point2F(0.0f, 10.0f)),
        collection.Get(),
        snowFillBrush_.GetAddressOf());
    if (FAILED(hr))
        return hr;

    snowCrestBrush_.Reset();
    hr = context_->CreateSolidColorBrush(
        D2D1::ColorF(drift.crest.r, drift.crest.g, drift.crest.b, drift.crest.a),
        snowCrestBrush_.GetAddressOf());
    if (FAILED(hr))
        return hr;

    snowShadowOuterBrush_.Reset();
    hr = context_->CreateSolidColorBrush(
        D2D1::ColorF(drift.shadow.r,
                     drift.shadow.g,
                     drift.shadow.b,
                     drift.shadow.a * 0.32f),
        snowShadowOuterBrush_.GetAddressOf());
    if (FAILED(hr))
        return hr;

    snowShadowInnerBrush_.Reset();
    hr = context_->CreateSolidColorBrush(
        D2D1::ColorF(drift.shadow.r,
                     drift.shadow.g,
                     drift.shadow.b,
                     drift.shadow.a * 0.65f),
        snowShadowInnerBrush_.GetAddressOf());
    if (FAILED(hr))
        return hr;

    snowBrushPalette_       = palette;
    snowBrushLightBackdrop_ = lightBackdrop;
    snowBrushesReady_       = true;
    return S_OK;
}

void DreamySnowRenderer::DrawSnowVectorMesh(
    const SnowVectorMesh &mesh) noexcept
{
    if (!mesh.fillGeometry || !snowFillBrush_)
        return;

    context_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    if (mesh.crestGeometry && snowShadowOuterBrush_ && snowShadowInnerBrush_)
    {
        const float outerWidth = snowBrushLightBackdrop_ ? 7.0f : 5.5f;
        const float innerWidth = snowBrushLightBackdrop_ ? 3.4f : 2.6f;
        context_->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, -0.8f));
        context_->DrawGeometry(mesh.crestGeometry.Get(),
                               snowShadowOuterBrush_.Get(),
                               outerWidth,
                               snowCrestStroke_.Get());
        context_->DrawGeometry(mesh.crestGeometry.Get(),
                               snowShadowInnerBrush_.Get(),
                               innerWidth,
                               snowCrestStroke_.Get());
    }

    context_->SetTransform(D2D1::Matrix3x2F::Identity());
    snowFillBrush_->SetStartPoint(D2D1::Point2F(0.0f, mesh.minY));
    snowFillBrush_->SetEndPoint(
        D2D1::Point2F(0.0f, std::max(mesh.minY + 2.0f, mesh.maxY)));
    context_->FillGeometry(mesh.fillGeometry.Get(), snowFillBrush_.Get());
    if (mesh.crestGeometry && snowCrestBrush_)
    {
        context_->DrawGeometry(mesh.crestGeometry.Get(),
                               snowCrestBrush_.Get(),
                               1.25f,
                               snowCrestStroke_.Get());
    }
}

HRESULT DreamySnowRenderer::UpdateBottomSnowMesh(const DreamySandBand &band)
{
    if (band.gridWidth == 0U || band.gridHeight == 0U ||
        band.cells.size() <
            static_cast<std::size_t>(band.gridWidth) * band.gridHeight)
    {
        bottomSnowMesh_ = {};
        return S_OK;
    }

    if (band.isEmpty)
    {
        if (!bottomWasEmpty_)
        {
            bottomSnowMesh_       = {};
            bottomSandRevision_   = band.revision;
            bottomLastUploadTick_ = renderFrameTick_;
            bottomWasEmpty_       = true;
        }
        return S_OK;
    }

    const bool refreshImmediately =
        bottomLastUploadTick_ == 0U || bottomWasEmpty_;
    if (!refreshImmediately &&
        (bottomSandRevision_ == band.revision ||
         renderFrameTick_ - bottomLastUploadTick_ < 3U))
    {
        return S_OK;
    }

    buildBottomSnowContours(band, contourScratch_);
    SnowVectorMesh builtMesh{};
    const HRESULT hr =
        BuildSnowVectorMesh(factory_.Get(), contourScratch_, builtMesh);
    if (FAILED(hr))
        return hr;

    bottomSnowMesh_       = std::move(builtMesh);
    bottomSandRevision_   = band.revision;
    bottomLastUploadTick_ = renderFrameTick_;
    bottomWasEmpty_       = band.isEmpty;
    return S_OK;
}

HRESULT DreamySnowRenderer::DrawRoofPile(const DreamyRoofPile &pile)
{
    if (pile.gridWidth == 0U || pile.gridHeight == 0U ||
        pile.visibleSpans.empty() ||
        pile.cells.size() <
            static_cast<std::size_t>(pile.gridWidth) * pile.gridHeight)
    {
        return S_OK;
    }

    CachedRoofLayer &entry = roofLayers_[pile.windowId.value];
    entry.lastSeenTick     = renderFrameTick_;

    const bool refreshImmediately =
        entry.lastUploadTick == 0U ||
        entry.visibleSpans != pile.visibleSpans ||
        entry.visibleSpanHeights != pile.visibleSpanHeights;
    if (refreshImmediately ||
        (entry.revision != pile.revision &&
         renderFrameTick_ - entry.lastUploadTick >= 3U))
    {
        buildRoofSnowContours(pile, contourScratch_);
        SnowVectorMesh builtMesh{};
        const HRESULT hr =
            BuildSnowVectorMesh(factory_.Get(), contourScratch_, builtMesh);
        if (FAILED(hr))
            return hr;

        entry.mesh               = std::move(builtMesh);
        entry.revision           = pile.revision;
        entry.lastUploadTick     = renderFrameTick_;
        entry.visibleSpans       = pile.visibleSpans;
        entry.visibleSpanHeights = pile.visibleSpanHeights;
    }

    DrawSnowVectorMesh(entry.mesh);
    return S_OK;
}

HRESULT DreamySnowRenderer::UpdateWindowMaskGeometry(
    const Size              &logicalSize,
    const std::vector<Rect> &windowMasks)
{
    if (windowMasks.empty())
    {
        windowMaskGeometry_.Reset();
        cachedWindowMasks_.clear();
        cachedMaskLogicalSize_ = logicalSize;
        return S_OK;
    }

    if (windowMaskGeometry_ && windowMaskLayer_ &&
        cachedMaskLogicalSize_ == logicalSize &&
        cachedWindowMasks_ == windowMasks)
    {
        return S_OK;
    }

    if (!windowMaskLayer_)
    {
        const HRESULT layerHr =
            context_->CreateLayer(nullptr, windowMaskLayer_.GetAddressOf());
        if (FAILED(layerHr))
            return layerHr;
    }

    std::vector<ComPtr<ID2D1RoundedRectangleGeometry>> roundedOwners;
    std::vector<ID2D1Geometry *>                       rawGeometries;
    roundedOwners.reserve(windowMasks.size());
    rawGeometries.reserve(windowMasks.size());

    for (const Rect &r : windowMasks)
    {
        if (!isFinite(r) || r.right - r.left < 2.0f || r.bottom - r.top < 2.0f)
            continue;
        ComPtr<ID2D1RoundedRectangleGeometry> rr;
        const D2D1_ROUNDED_RECT rounded = D2D1::RoundedRect(
            D2D1::RectF(r.left, r.top + 0.5f, r.right, r.bottom), 8.5f, 8.5f);
        if (SUCCEEDED(factory_->CreateRoundedRectangleGeometry(
                rounded, rr.GetAddressOf())) &&
            rr)
        {
            rawGeometries.push_back(rr.Get());
            roundedOwners.push_back(std::move(rr));
        }
    }

    if (rawGeometries.empty())
    {
        windowMaskGeometry_.Reset();
        cachedWindowMasks_     = windowMasks;
        cachedMaskLogicalSize_ = logicalSize;
        return S_OK;
    }

    ComPtr<ID2D1GeometryGroup> windowsUnion;
    HRESULT hr = factory_->CreateGeometryGroup(
        D2D1_FILL_MODE_WINDING,
        rawGeometries.data(),
        static_cast<UINT32>(rawGeometries.size()),
        windowsUnion.GetAddressOf());
    if (FAILED(hr))
        return hr;

    ComPtr<ID2D1RectangleGeometry> outerScreen;
    hr = factory_->CreateRectangleGeometry(
        D2D1::RectF(-96.0f,
                    -96.0f,
                    logicalSize.width + 96.0f,
                    logicalSize.height + 96.0f),
        outerScreen.GetAddressOf());
    if (FAILED(hr))
        return hr;

    ComPtr<ID2D1PathGeometry> combinedPath;
    hr = factory_->CreatePathGeometry(combinedPath.GetAddressOf());
    if (FAILED(hr))
        return hr;

    ComPtr<ID2D1GeometrySink> sink;
    hr = combinedPath->Open(sink.GetAddressOf());
    if (FAILED(hr))
        return hr;

    hr = outerScreen->CombineWithGeometry(
        windowsUnion.Get(), D2D1_COMBINE_MODE_EXCLUDE, nullptr, sink.Get());
    const HRESULT closeHr = sink->Close();
    if (FAILED(hr))
        return hr;
    if (FAILED(closeHr))
        return closeHr;

    windowMaskGeometry_    = std::move(combinedPath);
    cachedMaskLogicalSize_ = logicalSize;
    cachedWindowMasks_     = windowMasks;
    return S_OK;
}

void DreamySnowRenderer::QueueAxisAlignedSprite(Vec2 center, float radius,
                                                 float opacity)
{
    batchRects_.push_back(D2D1::RectF(center.x - radius, center.y - radius,
                                     center.x + radius, center.y + radius));
    const float alpha = std::clamp(opacity, 0.0f, 1.0f);
    batchColors_.push_back(D2D1::ColorF(alpha, alpha, alpha, alpha));
}

void DreamySnowRenderer::FlushAxisAlignedBatch(ID2D1Bitmap *bitmap)
{
    if (batchRects_.empty())
        return;

    if (bitmap != nullptr)
    {
        context_->SetTransform(D2D1::Matrix3x2F::Identity());
        const auto count = static_cast<UINT32>(batchRects_.size());
        bool drawn = false;
        if (context3_ && spriteBatch_)
        {
            spriteBatch_->Clear();
            if (SUCCEEDED(spriteBatch_->AddSprites(
                    count, batchRects_.data(), nullptr, batchColors_.data(),
                    nullptr, sizeof(D2D1_RECT_F), 0U, sizeof(D2D1_COLOR_F), 0U)))
            {
                context3_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
                context3_->DrawSpriteBatch(spriteBatch_.Get(), 0U, count, bitmap,
                                           D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,
                                           D2D1_SPRITE_OPTIONS_NONE);
                context3_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                drawn = true;
            }
        }
        if (!drawn)
        {
            for (std::size_t i = 0; i < batchRects_.size(); ++i)
            {
                context_->DrawBitmap(bitmap, batchRects_[i], batchColors_[i].a,
                                     D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            }
        }
    }
    batchRects_.clear();
    batchColors_.clear();
}

HRESULT DreamySnowRenderer::Render(HWND                     window,
                                   const DreamyRenderFrame &frame)
{
    ++renderFrameTick_;
    if (window == nullptr ||
        !(frame.devicePixelsPerLogicalUnit.x > 0.0f) ||
        !(frame.devicePixelsPerLogicalUnit.y > 0.0f))
    {
        return E_INVALIDARG;
    }

    RECT client{};
    if (!GetClientRect(window, &client))
        return HRESULT_FROM_WIN32(GetLastError());
    if (client.right <= client.left || client.bottom <= client.top)
        return S_FALSE;

    const auto  width  = static_cast<UINT>(client.right - client.left);
    const auto  height = static_cast<UINT>(client.bottom - client.top);
    const float dpiX   = frame.devicePixelsPerLogicalUnit.x * 96.0f;
    const float dpiY   = frame.devicePixelsPerLogicalUnit.y * 96.0f;

    HRESULT hr = EnsureDeviceResources(window, width, height, dpiX, dpiY);
    if (FAILED(hr))
    {
        DiscardDeviceResources();
        return hr;
    }

    hr = EnsurePaletteResources(frame.palette, frame.useLightBackdropContrast);
    if (FAILED(hr))
    {
        if (IsDeviceLost(hr))
            DiscardDeviceResources();
        return hr;
    }

    hr = EnsureSnowDriftBrushes(frame.palette, frame.useLightBackdropContrast);
    if (FAILED(hr))
    {
        if (IsDeviceLost(hr))
            DiscardDeviceResources();
        return hr;
    }

    hr = UpdateBottomSnowMesh(frame.bottomSand);
    if (FAILED(hr))
    {
        if (IsDeviceLost(hr))
            DiscardDeviceResources();
        return hr;
    }

    hr = UpdateWindowMaskGeometry(frame.logicalSize, frame.windowMasks);
    if (FAILED(hr))
    {
        if (IsDeviceLost(hr))
            DiscardDeviceResources();
        return hr;
    }

    context_->BeginDraw();
    context_->SetTransform(D2D1::Matrix3x2F::Identity());
    context_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    const bool hasWindowMask =
        windowMaskGeometry_ != nullptr && windowMaskLayer_ != nullptr;
    if (hasWindowMask)
    {
        context_->PushLayer(
            D2D1::LayerParameters1(D2D1::InfiniteRect(),
                                   windowMaskGeometry_.Get(),
                                   D2D1_ANTIALIAS_MODE_PER_PRIMITIVE),
            windowMaskLayer_.Get());
    }

    const bool twilight = (frame.palette == DreamyPalette::twilightSnowscape);

    if (twilight)
    {
        for (const DreamyFluffInstance &f : frame.fluffs)
        {
            if (f.isStarDust && f.center.y + f.radius * 2.1f > 0.0f)
                QueueAxisAlignedSprite(f.center, f.radius * 2.1f, f.opacity);
        }
        FlushAxisAlignedBatch(starGrainSprite_.Get());

        for (const DreamyFluffInstance &f : frame.fluffs)
        {
            if (f.isStarDust)
                continue;
            const float rad = f.radius * 1.95f;
            if (f.center.y + rad * 1.5f <= 0.0f)
                continue;
            ID2D1Bitmap        *sp       = flockSprites_[f.variant % 3U].Get();
            const float         angleDeg = f.angleRadians * 57.2957795f;
            const D2D1_POINT_2F pt       = D2D1::Point2F(f.center.x, f.center.y);
            context_->SetTransform(
                D2D1::Matrix3x2F::Scale(f.stretchX, f.squashY, pt) *
                D2D1::Matrix3x2F::Rotation(angleDeg, pt));
            const D2D1_RECT_F rc = D2D1::RectF(f.center.x - rad,
                                               f.center.y - rad,
                                               f.center.x + rad,
                                               f.center.y + rad);
            context_->DrawBitmap(
                sp, rc, f.opacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);

            if (f.glintStrength > 0.05f)
            {
                QueueAxisAlignedSprite(f.center, f.radius * 2.4f,
                                       f.glintStrength * 0.90f);
            }
        }
        context_->SetTransform(D2D1::Matrix3x2F::Identity());
        FlushAxisAlignedBatch(flockFlashSprite_.Get());

        for (const DreamyCrystalInstance &c : frame.crystals)
        {
            const float drawRad = c.radius * (64.0f / 42.0f);
            if (c.center.y + drawRad * 1.12f <= 0.0f)
                continue;
            ID2D1Bitmap        *sp       = crystalSprites_[c.variant % 2U].Get();
            const float         angleDeg = c.angleRadians * 57.2957795f;
            const D2D1_POINT_2F pt       = D2D1::Point2F(c.center.x, c.center.y);
            context_->SetTransform(
                D2D1::Matrix3x2F::Scale(c.tiltScale, c.tiltScaleY, pt) *
                D2D1::Matrix3x2F::Rotation(angleDeg, pt));
            const D2D1_RECT_F rc = D2D1::RectF(c.center.x - drawRad,
                                               c.center.y - drawRad,
                                               c.center.x + drawRad,
                                               c.center.y + drawRad);
            context_->DrawBitmap(
                sp, rc, c.opacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);

            if (c.shimmerStrength > 0.04f)
            {
                ID2D1Bitmap      *shimmerSp = crystalShimmerSprites_[c.variant % 2U].Get();
                const float       sRad      = drawRad * 1.08f;
                const D2D1_RECT_F sRc       = D2D1::RectF(c.center.x - sRad,
                                                          c.center.y - sRad,
                                                          c.center.x + sRad,
                                                          c.center.y + sRad);
                context_->DrawBitmap(shimmerSp,
                                     sRc,
                                     std::min(1.0f, c.shimmerStrength * 0.98f),
                                     D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            }
        }

        if (lensPuffSprite_)
        {
            for (const DreamyBokehInstance &b : frame.bokeh)
            {
                if (b.center.y + b.radius * 1.3f <= 0.0f)
                    continue;
                const float         angleDeg = b.angleRadians * 57.2957795f;
                const D2D1_POINT_2F pt       = D2D1::Point2F(b.center.x, b.center.y);
                context_->SetTransform(
                    D2D1::Matrix3x2F::Scale(1.22f, 0.88f, pt) *
                    D2D1::Matrix3x2F::Rotation(angleDeg, pt));
                const D2D1_RECT_F rc = D2D1::RectF(b.center.x - b.radius,
                                                   b.center.y - b.radius,
                                                   b.center.x + b.radius,
                                                   b.center.y + b.radius);
                context_->DrawBitmap(lensPuffSprite_.Get(),
                                     rc,
                                     b.opacity,
                                     D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            }
        }
        context_->SetTransform(D2D1::Matrix3x2F::Identity());
    }
    else
    {
        // Sakura Blossom: 100% pure 3-layer cherry blossom petals + near-lens petal sweeps (zero dots!)
        for (const DreamyFluffInstance &f : frame.fluffs)
        {
            const float rad = f.radius;
            if (f.center.y + rad * 1.1f <= 0.0f)
                continue;
            ID2D1Bitmap *sp = f.isStarDust
                                  ? flockSprites_[0].Get()
                                  : crystalSprites_[f.variant % 3U].Get();
            const float         angleDeg = f.angleRadians * 57.2957795f;
            const D2D1_POINT_2F pt       = D2D1::Point2F(f.center.x, f.center.y);
            context_->SetTransform(
                D2D1::Matrix3x2F::Scale(f.stretchX, f.squashY, pt) *
                D2D1::Matrix3x2F::Rotation(angleDeg, pt));
            const D2D1_RECT_F rc = D2D1::RectF(f.center.x - rad,
                                               f.center.y - rad,
                                               f.center.x + rad,
                                               f.center.y + rad);
            context_->DrawBitmap(
                sp, rc, f.opacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }

        for (const DreamyCrystalInstance &c : frame.crystals)
        {
            const float drawRad = c.radius;
            if (c.center.y + drawRad * 1.1f <= 0.0f)
                continue;
            ID2D1Bitmap        *sp       = crystalSprites_[c.variant % 3U].Get();
            const float         angleDeg = c.angleRadians * 57.2957795f;
            const D2D1_POINT_2F pt       = D2D1::Point2F(c.center.x, c.center.y);
            context_->SetTransform(
                D2D1::Matrix3x2F::Scale(c.tiltScale, c.tiltScaleY, pt) *
                D2D1::Matrix3x2F::Rotation(angleDeg, pt));
            const D2D1_RECT_F rc = D2D1::RectF(c.center.x - drawRad,
                                               c.center.y - drawRad,
                                               c.center.x + drawRad,
                                               c.center.y + drawRad);
            context_->DrawBitmap(
                sp, rc, c.opacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }

        for (const DreamyBokehInstance &b : frame.bokeh)
        {
            if (b.center.y + b.radius * 1.25f <= 0.0f)
                continue;
            const float         angleDeg = b.angleRadians * 57.2957795f;
            const D2D1_POINT_2F pt       = D2D1::Point2F(b.center.x, b.center.y);
            context_->SetTransform(
                D2D1::Matrix3x2F::Scale(b.aspectX, b.aspectY, pt) *
                D2D1::Matrix3x2F::Rotation(angleDeg, pt));
            const D2D1_RECT_F rc = D2D1::RectF(b.center.x - b.radius,
                                               b.center.y - b.radius,
                                               b.center.x + b.radius,
                                               b.center.y + b.radius);
            context_->DrawBitmap(flockSprites_[0].Get(),
                                 rc,
                                 b.opacity,
                                 D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
        context_->SetTransform(D2D1::Matrix3x2F::Identity());
    }

    if (hasWindowMask)
        context_->PopLayer();

    // Draw roof drifts, the bottom snowbank, and avalanches above the mask.
    for (const DreamyRoofPile &pile : frame.roofPiles)
    {
        (void)DrawRoofPile(pile);
    }
    std::erase_if(roofLayers_, [this](const auto &layer) {
        return layer.second.lastSeenTick != renderFrameTick_;
    });

    if (!frame.bottomSand.isEmpty && frame.bottomSand.gridWidth > 0U &&
        frame.bottomSand.gridHeight > 0U)
    {
        DrawSnowVectorMesh(bottomSnowMesh_);
    }

    for (const DreamyAvalancheInstance &a : frame.avalanche)
    {
        if (a.isMist)
            QueueAxisAlignedSprite(a.center, a.radius, a.opacity);
    }
    FlushAxisAlignedBatch(flockSprites_[0].Get());

    for (const DreamyAvalancheInstance &a : frame.avalanche)
    {
        if (!a.isMist)
            QueueAxisAlignedSprite(a.center, 1.65f, a.opacity);
    }
    FlushAxisAlignedBatch(grainDotSprite_.Get());

    if (frame.showDisplayDebugOverlay)
    {
        if (!debugBrush_)
        {
            (void)context_->CreateSolidColorBrush(
                D2D1::ColorF(D2D1::ColorF::Magenta, 0.9f),
                debugBrush_.GetAddressOf());
        }
        if (debugBrush_)
        {
            const float right  = std::max(0.0f, frame.logicalSize.width - 0.5f);
            const float bottom = std::max(0.0f, frame.logicalSize.height - 0.5f);
            context_->DrawRectangle(
                D2D1::RectF(0.5f, 0.5f, right, bottom), debugBrush_.Get(), 1.0f);
        }
    }

    hr = context_->EndDraw();
    if (SUCCEEDED(hr))
        hr = swapChain_->Present(0, 0);

    if (IsDeviceLost(hr))
        DiscardDeviceResources();
    if (SUCCEEDED(hr))
        ++stats_.renderCount;
    return hr;
}

void DreamySnowRenderer::DiscardDeviceResources() noexcept
{
    if (stats_.active)
        ++stats_.deviceReleaseCount;
    stats_.active = false;
    spritesReady_ = false;
    for (auto &sp : crystalSprites_)
        sp.Reset();
    for (auto &sp : crystalShimmerSprites_)
        sp.Reset();
    for (auto &sp : flockSprites_)
        sp.Reset();
    starGrainSprite_.Reset();
    flockFlashSprite_.Reset();
    lensPuffSprite_.Reset();
    grainDotSprite_.Reset();
    debugBrush_.Reset();
    snowFillBrush_.Reset();
    snowCrestBrush_.Reset();
    snowShadowOuterBrush_.Reset();
    snowShadowInnerBrush_.Reset();
    snowBrushesReady_ = false;
    bottomSnowMesh_   = {};
    roofLayers_.clear();
    windowMaskLayer_.Reset();
    bottomSandRevision_   = 0;
    bottomLastUploadTick_ = 0;
    bottomWasEmpty_       = true;

    if (context_)
        context_->SetTarget(nullptr);
    backBuffer_.Reset();
    if (compositionTarget_)
        compositionTarget_->SetRoot(nullptr);
    if (compositionDevice_)
        (void)compositionDevice_->Commit();
    visual_.Reset();
    compositionTarget_.Reset();
    compositionDevice_.Reset();
    swapChain_.Reset();
    spriteBatch_.Reset();
    context3_.Reset();
    context_.Reset();
    d2dDevice_.Reset();
    d3dDevice_.Reset();
    window_ = nullptr;
    width_  = 0;
    height_ = 0;
}

void DreamySnowRenderer::DiscardAllResources() noexcept
{
    DiscardDeviceResources();
    snowCrestStroke_.Reset();
    windowMaskGeometry_.Reset();
    cachedWindowMasks_.clear();
    cachedMaskLogicalSize_ = {};
    factory_.Reset();
}

DreamyRendererStats DreamySnowRenderer::GetStats() const noexcept
{
    return stats_;
}

}  // namespace yuki::windows
