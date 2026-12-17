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

void DrawCrystalBranches(ID2D1RenderTarget *rt,
                         ID2D1Brush        *brush,
                         ID2D1StrokeStyle  *roundStroke,
                         float              cx,
                         float              cy,
                         float              armR,
                         float              strokeWidth,
                         std::uint32_t      variant)
{
    constexpr float kPi = 3.14159265359f;
    for (int i = 0; i < 6; ++i)
    {
        const float angleDeg = static_cast<float>(i) * 60.0f;
        rt->SetTransform(
            D2D1::Matrix3x2F::Rotation(angleDeg, D2D1::Point2F(cx, cy)));

        // Main branch
        rt->DrawLine(D2D1::Point2F(cx, cy),
                     D2D1::Point2F(cx, cy - armR),
                     brush,
                     strokeWidth,
                     roundStroke);

        if (variant == 0U)
        {
            // Fern crystal: 3 lush chevrons
            const float stops[3] = {0.36f, 0.62f, 0.83f};
            for (float t : stops)
            {
                const float len = armR * 0.34f * (1.10f - t * 0.45f);
                const float y   = cy - armR * t;
                rt->DrawLine(D2D1::Point2F(cx, y),
                             D2D1::Point2F(cx - len * 0.82f, y - len * 0.58f),
                             brush,
                             strokeWidth * 0.85f,
                             roundStroke);
                rt->DrawLine(D2D1::Point2F(cx, y),
                             D2D1::Point2F(cx + len * 0.82f, y - len * 0.58f),
                             brush,
                             strokeWidth * 0.85f,
                             roundStroke);
            }
        }
        else if (variant == 1U)
        {
            // Star-Crown crystal: wider crown forks + starlet tips
            const float stops[2] = {0.46f, 0.74f};
            for (float t : stops)
            {
                const float len = armR * 0.38f * (1.08f - t * 0.38f);
                const float y   = cy - armR * t;
                rt->DrawLine(D2D1::Point2F(cx, y),
                             D2D1::Point2F(cx - len * 0.86f, y - len * 0.52f),
                             brush,
                             strokeWidth * 0.90f,
                             roundStroke);
                rt->DrawLine(D2D1::Point2F(cx, y),
                             D2D1::Point2F(cx + len * 0.86f, y - len * 0.52f),
                             brush,
                             strokeWidth * 0.90f,
                             roundStroke);
            }
        }
        else if (variant == 2U)
        {
            // Hex-Petal crystal: inner hexagon ring + delicate outer forks
            const float hexR = armR * 0.42f;
            const float nextX = cx + hexR * std::sin(kPi / 3.0f);
            const float nextY = cy - hexR * std::cos(kPi / 3.0f);
            rt->DrawLine(D2D1::Point2F(cx, cy - hexR),
                         D2D1::Point2F(nextX, nextY),
                         brush,
                         strokeWidth * 0.88f,
                         roundStroke);
            const float y   = cy - armR * 0.68f;
            const float len = armR * 0.26f;
            rt->DrawLine(D2D1::Point2F(cx, y),
                         D2D1::Point2F(cx - len * 0.80f, y - len * 0.60f),
                         brush,
                         strokeWidth * 0.82f,
                         roundStroke);
            rt->DrawLine(D2D1::Point2F(cx, y),
                         D2D1::Point2F(cx + len * 0.80f, y - len * 0.60f),
                         brush,
                         strokeWidth * 0.82f,
                         roundStroke);
        }
        else
        {
            // Stellar-Dendrite needle crystal: diamond mid-ribs + fine tip forks
            const float midY = cy - armR * 0.48f;
            const float dLen = armR * 0.22f;
            rt->DrawLine(D2D1::Point2F(cx, cy - armR * 0.26f),
                         D2D1::Point2F(cx - dLen, midY),
                         brush,
                         strokeWidth * 0.80f,
                         roundStroke);
            rt->DrawLine(D2D1::Point2F(cx, cy - armR * 0.26f),
                         D2D1::Point2F(cx + dLen, midY),
                         brush,
                         strokeWidth * 0.80f,
                         roundStroke);
            rt->DrawLine(D2D1::Point2F(cx - dLen, midY),
                         D2D1::Point2F(cx, cy - armR * 0.66f),
                         brush,
                         strokeWidth * 0.80f,
                         roundStroke);
            rt->DrawLine(D2D1::Point2F(cx + dLen, midY),
                         D2D1::Point2F(cx, cy - armR * 0.66f),
                         brush,
                         strokeWidth * 0.80f,
                         roundStroke);
        }
    }
    rt->SetTransform(D2D1::Matrix3x2F::Identity());
}

HRESULT CreateGlowingCrystalSprite(ID2D1Factory1       *factory,
                                   ID2D1DeviceContext  *ctx,
                                   const RgbaColor     &glowColor,
                                   const RgbaColor     &secondaryGlow,
                                   std::uint32_t        variant,
                                   ComPtr<ID2D1Bitmap> &outBitmap)
{
    constexpr float kSide = 128.0f;
    constexpr float kHalf = 64.0f;
    constexpr float kArmR = 40.0f;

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

    // Ambient Y2K colored aura behind the crystal
    const D2D1_GRADIENT_STOP auraStops[4] = {
        {0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.78f)},
        {0.26f, D2D1::ColorF(glowColor.r, glowColor.g, glowColor.b, 0.44f)},
        {0.68f,
         D2D1::ColorF(
             secondaryGlow.r, secondaryGlow.g, secondaryGlow.b, 0.16f)},
        {1.00f,
         D2D1::ColorF(
             secondaryGlow.r, secondaryGlow.g, secondaryGlow.b, 0.0f)},
    };
    ComPtr<ID2D1GradientStopCollection> auraCollection;
    hr = rt->CreateGradientStopCollection(auraStops,
                                          4U,
                                          D2D1_GAMMA_2_2,
                                          D2D1_EXTEND_MODE_CLAMP,
                                          auraCollection.GetAddressOf());
    if (FAILED(hr))
        return hr;
    ComPtr<ID2D1RadialGradientBrush> auraBrush;
    hr = rt->CreateRadialGradientBrush(
        D2D1::RadialGradientBrushProperties(D2D1::Point2F(kHalf, kHalf),
                                            D2D1::Point2F(0.0f, 0.0f),
                                            kArmR * 1.42f,
                                            kArmR * 1.42f),
        auraCollection.Get(),
        auraBrush.GetAddressOf());
    if (FAILED(hr))
        return hr;

    // Bright center star nucleus
    const D2D1_GRADIENT_STOP coreStops[3] = {
        {0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f)},
        {0.45f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.82f)},
        {1.00f, D2D1::ColorF(glowColor.r, glowColor.g, glowColor.b, 0.0f)},
    };
    ComPtr<ID2D1GradientStopCollection> coreCollection;
    hr = rt->CreateGradientStopCollection(coreStops,
                                          3U,
                                          D2D1_GAMMA_2_2,
                                          D2D1_EXTEND_MODE_CLAMP,
                                          coreCollection.GetAddressOf());
    if (FAILED(hr))
        return hr;
    ComPtr<ID2D1RadialGradientBrush> coreBrush;
    hr = rt->CreateRadialGradientBrush(
        D2D1::RadialGradientBrushProperties(
            D2D1::Point2F(kHalf, kHalf), D2D1::Point2F(0.0f, 0.0f), 11.5f, 11.5f),
        coreCollection.Get(),
        coreBrush.GetAddressOf());
    if (FAILED(hr))
        return hr;

    ComPtr<ID2D1SolidColorBrush> outerGlowBrush;
    ComPtr<ID2D1SolidColorBrush> innerGlowBrush;
    ComPtr<ID2D1SolidColorBrush> whiteCoreBrush;
    hr = rt->CreateSolidColorBrush(
        D2D1::ColorF(glowColor.r, glowColor.g, glowColor.b, 0.34f),
        outerGlowBrush.GetAddressOf());
    if (FAILED(hr))
        return hr;
    hr = rt->CreateSolidColorBrush(
        D2D1::ColorF(0.88f + glowColor.r * 0.12f,
                     0.94f + glowColor.g * 0.06f,
                     1.00f,
                     0.62f),
        innerGlowBrush.GetAddressOf());
    if (FAILED(hr))
        return hr;
    hr = rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f),
                                   whiteCoreBrush.GetAddressOf());
    if (FAILED(hr))
        return hr;

    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    rt->FillEllipse(
        D2D1::Ellipse(D2D1::Point2F(kHalf, kHalf), kArmR * 1.42f, kArmR * 1.42f),
        auraBrush.Get());

    // Multi-pass luminous branches: wide colored glow -> soft frost halo -> crisp white core
    DrawCrystalBranches(rt.Get(),
                        outerGlowBrush.Get(),
                        roundStroke.Get(),
                        kHalf,
                        kHalf,
                        kArmR,
                        6.8f,
                        variant);
    DrawCrystalBranches(rt.Get(),
                        innerGlowBrush.Get(),
                        roundStroke.Get(),
                        kHalf,
                        kHalf,
                        kArmR,
                        3.8f,
                        variant);
    DrawCrystalBranches(rt.Get(),
                        whiteCoreBrush.Get(),
                        roundStroke.Get(),
                        kHalf,
                        kHalf,
                        kArmR,
                        1.9f,
                        variant);

    rt->FillEllipse(
        D2D1::Ellipse(D2D1::Point2F(kHalf, kHalf), 11.5f, 11.5f), coreBrush.Get());

    hr = rt->EndDraw();
    if (FAILED(hr))
        return hr;

    return rt->GetBitmap(outBitmap.GetAddressOf());
}

HRESULT CreateStarGlintSprite(ID2D1Factory1       *factory,
                              ID2D1DeviceContext  *ctx,
                              const RgbaColor     &glowColor,
                              ComPtr<ID2D1Bitmap> &outBitmap)
{
    constexpr float kSide = 48.0f;
    constexpr float kHalf = 24.0f;

    ComPtr<ID2D1BitmapRenderTarget> rt;
    HRESULT hr = ctx->CreateCompatibleRenderTarget(
        D2D1::SizeF(kSide, kSide),
        D2D1::SizeU(48U, 48U),
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                          D2D1_ALPHA_MODE_PREMULTIPLIED),
        D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE,
        rt.GetAddressOf());
    if (FAILED(hr))
        return hr;
    rt->SetDpi(96.0f, 96.0f);

    ComPtr<ID2D1StrokeStyle> roundStroke;
    hr = factory->CreateStrokeStyle(
        D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_TRIANGLE,
                                    D2D1_CAP_STYLE_TRIANGLE,
                                    D2D1_CAP_STYLE_ROUND,
                                    D2D1_LINE_JOIN_ROUND),
        nullptr,
        0,
        roundStroke.GetAddressOf());
    if (FAILED(hr))
        return hr;

    ComPtr<ID2D1SolidColorBrush> glowBrush;
    ComPtr<ID2D1SolidColorBrush> whiteBrush;
    hr = rt->CreateSolidColorBrush(
        D2D1::ColorF(glowColor.r, glowColor.g, glowColor.b, 0.55f),
        glowBrush.GetAddressOf());
    if (FAILED(hr))
        return hr;
    hr = rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f),
                                   whiteBrush.GetAddressOf());
    if (FAILED(hr))
        return hr;

    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    rt->DrawLine(D2D1::Point2F(4.0f, kHalf),
                 D2D1::Point2F(kSide - 4.0f, kHalf),
                 glowBrush.Get(),
                 3.2f,
                 roundStroke.Get());
    rt->DrawLine(D2D1::Point2F(kHalf, 4.0f),
                 D2D1::Point2F(kHalf, kSide - 4.0f),
                 glowBrush.Get(),
                 3.2f,
                 roundStroke.Get());
    rt->DrawLine(D2D1::Point2F(5.0f, kHalf),
                 D2D1::Point2F(kSide - 5.0f, kHalf),
                 whiteBrush.Get(),
                 1.4f,
                 roundStroke.Get());
    rt->DrawLine(D2D1::Point2F(kHalf, 5.0f),
                 D2D1::Point2F(kHalf, kSide - 5.0f),
                 whiteBrush.Get(),
                 1.4f,
                 roundStroke.Get());
    hr = rt->EndDraw();
    if (FAILED(hr))
        return hr;

    return rt->GetBitmap(outBitmap.GetAddressOf());
}

// Mode-A Soft-Core Feathered Blossom Crystal + True Iridescent Branch Shimmer!
HRESULT CreateTwilightBlossomCrystalSprite(ID2D1Factory1       *factory,
                                           ID2D1DeviceContext  *ctx,
                                           std::uint32_t        variant,
                                           bool                 iridescentOverlay,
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

    if (iridescentOverlay)
    {
        const D2D1_GRADIENT_STOP bloomStops[4] = {
            {0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.92f)},
            {0.32f, D2D1::ColorF(0.62f, 0.89f, 1.0f, 0.44f)},
            {0.68f, D2D1::ColorF(0.85f, 0.72f, 1.0f, 0.24f)},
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
            {0.00f, D2D1::ColorF(0.48f, 0.91f, 1.00f, 0.96f)},
            {0.50f, D2D1::ColorF(1.00f, 1.00f, 1.00f, 1.00f)},
            {1.00f, D2D1::ColorF(0.88f, 0.71f, 1.00f, 0.96f)},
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

    // Calm base state: pure luminous snow-white core + soft feathered petal arms
    const D2D1_GRADIENT_STOP coreStops[3] = {
        {0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.82f)},
        {0.35f, D2D1::ColorF(0.85f, 0.92f, 1.0f, 0.32f)},
        {1.00f, D2D1::ColorF(0.76f, 0.85f, 1.0f, 0.0f)},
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
        {0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.98f)},
        {0.72f, D2D1::ColorF(0.95f, 0.98f, 1.0f, 0.88f)},
        {1.00f, D2D1::ColorF(0.92f, 0.96f, 1.0f, 0.25f)},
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

    ComPtr<ID2D1SolidColorBrush> featherPetalBrush;
    hr = rt->CreateSolidColorBrush(D2D1::ColorF(0.96f, 0.98f, 1.0f, 0.30f),
                                   featherPetalBrush.GetAddressOf());
    if (FAILED(hr))
        return hr;

    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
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
    hr = rt->EndDraw();
    if (FAILED(hr))
        return hr;

    return rt->GetBitmap(outBitmap.GetAddressOf());
}

// Irregular Multi-Lobe Organic Snow Flock Sprite (matches photographic snow tufts!)
HRESULT CreateOrganicSnowFlockSprite(ID2D1DeviceContext  *ctx,
                                     std::uint32_t        variant,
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

    const D2D1_GRADIENT_STOP mistStops[3] = {
        {0.00f, D2D1::ColorF(0.85f, 0.91f, 1.0f, 0.35f)},
        {0.55f, D2D1::ColorF(0.71f, 0.80f, 0.99f, 0.12f)},
        {1.00f, D2D1::ColorF(0.71f, 0.80f, 0.99f, 0.0f)},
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
        {0.00f, D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.96f)},
        {0.38f, D2D1::ColorF(0.96f, 0.98f, 1.00f, 0.72f)},
        {0.74f, D2D1::ColorF(0.80f, 0.87f, 1.00f, 0.22f)},
        {1.00f, D2D1::ColorF(0.80f, 0.87f, 1.00f, 0.0f)},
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

HRESULT DreamySnowRenderer::EnsurePaletteResources(DreamyPalette palette)
{
    if (spritesReady_ && cachedPalette_ == palette)
        return S_OK;

    const DreamyPaletteSpec spec     = getDreamyPaletteSpec(palette);
    const bool        twilight = (palette == DreamyPalette::twilightSnowscape);

    if (twilight)
    {
        // Mode-A Soft-Core Feathered Blossom Crystals + Iridescent Branch Shimmer
        for (std::uint32_t i = 0; i < 2U; ++i)
        {
            crystalSprites_[i].Reset();
            crystalShimmerSprites_[i].Reset();
            HRESULT hr = CreateTwilightBlossomCrystalSprite(
                factory_.Get(), context_.Get(), i, false, crystalSprites_[i]);
            if (FAILED(hr))
                return hr;
            hr = CreateTwilightBlossomCrystalSprite(factory_.Get(),
                                                    context_.Get(),
                                                    i,
                                                    true,
                                                    crystalShimmerSprites_[i]);
            if (FAILED(hr))
                return hr;
        }
        crystalSprites_[2] = crystalSprites_[0];
        crystalSprites_[3] = crystalSprites_[1];

        // Starry snow grain (crisp white pinpoint + twilight periwinkle air halo)
        starGrainSprite_.Reset();
        const D2D1_GRADIENT_STOP starStops[5] = {
            {0.00f, D2D1::ColorF(1.00f, 1.00f, 1.00f, 1.00f)},
            {0.20f, D2D1::ColorF(0.98f, 0.99f, 1.00f, 0.92f)},
            {0.46f, D2D1::ColorF(0.77f, 0.84f, 1.00f, 0.34f)},
            {0.78f, D2D1::ColorF(0.69f, 0.77f, 0.97f, 0.08f)},
            {1.00f, D2D1::ColorF(0.69f, 0.77f, 0.97f, 0.00f)},
        };
        HRESULT hr = CreateRadialSprite(
            context_.Get(), 32.0f, starStops, 5U, starGrainSprite_);
        if (FAILED(hr))
            return hr;

        // 3 Irregular organic snow flock shapes
        for (std::uint32_t i = 0; i < 3U; ++i)
        {
            flockSprites_[i].Reset();
            hr = CreateOrganicSnowFlockSprite(context_.Get(), i, flockSprites_[i]);
            if (FAILED(hr))
                return hr;
        }
        fluffSprites_[0] = flockSprites_[0];
        fluffSprites_[1] = flockSprites_[1];

        // Soft pearlescent flash for mid snow flocks
        flockFlashSprite_.Reset();
        const D2D1_GRADIENT_STOP flashStops[5] = {
            {0.00f, D2D1::ColorF(1.00f, 1.00f, 1.00f, 1.00f)},
            {0.24f, D2D1::ColorF(0.84f, 0.95f, 1.00f, 0.80f)},
            {0.55f, D2D1::ColorF(0.67f, 0.84f, 1.00f, 0.30f)},
            {0.82f, D2D1::ColorF(0.85f, 0.74f, 1.00f, 0.14f)},
            {1.00f, D2D1::ColorF(0.85f, 0.74f, 1.00f, 0.00f)},
        };
        hr = CreateRadialSprite(
            context_.Get(), 64.0f, flashStops, 5U, flockFlashSprite_);
        if (FAILED(hr))
            return hr;

        // Near-lens solid milky Gaussian snow puff (zero soap-bubble rim!)
        lensPuffSprite_.Reset();
        const D2D1_GRADIENT_STOP puffStops[5] = {
            {0.00f, D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.64f)},
            {0.24f, D2D1::ColorF(0.96f, 0.98f, 1.00f, 0.45f)},
            {0.54f, D2D1::ColorF(0.83f, 0.89f, 1.00f, 0.18f)},
            {0.82f, D2D1::ColorF(0.75f, 0.82f, 0.99f, 0.05f)},
            {1.00f, D2D1::ColorF(0.75f, 0.82f, 0.99f, 0.00f)},
        };
        hr = CreateRadialSprite(
            context_.Get(), 96.0f, puffStops, 5U, lensPuffSprite_);
        if (FAILED(hr))
            return hr;
    }
    else
    {
        // Preserved Y2K Palettes: 4 Glowing 6-Branch Crystals
        for (std::uint32_t i = 0; i < 4U; ++i)
        {
            crystalSprites_[i].Reset();
            const HRESULT hr = CreateGlowingCrystalSprite(
                factory_.Get(),
                context_.Get(),
                spec.crystalGlow[i],
                spec.crystalGlow[(i + 1U) % 4U],
                i,
                crystalSprites_[i]);
            if (FAILED(hr))
                return hr;
        }

        // 4 Dreamy Optical Bokeh Orbs
        for (std::uint32_t i = 0; i < 4U; ++i)
        {
            bokehSprites_[i].Reset();
            const RgbaColor         &c        = spec.bokehOrb[i];
            const D2D1_GRADIENT_STOP stops[4] = {
                {0.00f, D2D1::ColorF(c.r, c.g, c.b, 0.13f)},
                {0.48f, D2D1::ColorF(c.r, c.g, c.b, 0.09f)},
                {0.78f, D2D1::ColorF(c.r, c.g, c.b, 0.04f)},
                {1.00f, D2D1::ColorF(c.r, c.g, c.b, 0.0f)},
            };
            const HRESULT hr = CreateRadialSprite(
                context_.Get(), 96.0f, stops, 4U, bokehSprites_[i]);
            if (FAILED(hr))
                return hr;
        }

        // 2 Crisp Fine Snow Fluffs
        for (std::uint32_t i = 0; i < 2U; ++i)
        {
            fluffSprites_[i].Reset();
            const RgbaColor         &g        = spec.fluffGlow[i];
            const D2D1_GRADIENT_STOP stops[4] = {
                {0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f)},
                {0.34f,
                 D2D1::ColorF(0.85f + g.r * 0.15f,
                              0.90f + g.g * 0.10f,
                              1.0f,
                              0.62f)},
                {0.68f, D2D1::ColorF(g.r, g.g, g.b, 0.22f)},
                {1.00f, D2D1::ColorF(g.r, g.g, g.b, 0.0f)},
            };
            const HRESULT hr = CreateRadialSprite(
                context_.Get(), 48.0f, stops, 4U, fluffSprites_[i]);
            if (FAILED(hr))
                return hr;
        }

        glintSprite_.Reset();
        const HRESULT glintHr = CreateStarGlintSprite(
            factory_.Get(), context_.Get(), spec.crystalGlow[0], glintSprite_);
        if (FAILED(glintHr))
            return glintHr;
    }

    grainDotSprite_.Reset();
    const D2D1_GRADIENT_STOP grainStops[3] = {
        {0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f)},
        {0.65f,
         D2D1::ColorF(spec.sandBase.r, spec.sandBase.g, spec.sandBase.b, 0.85f)},
        {1.00f,
         D2D1::ColorF(spec.sandHalo.r, spec.sandHalo.g, spec.sandHalo.b, 0.0f)},
    };
    const HRESULT hr = CreateRadialSprite(
        context_.Get(), 16.0f, grainStops, 3U, grainDotSprite_);
    if (FAILED(hr))
        return hr;

    cachedPalette_      = palette;
    spritesReady_       = true;
    return S_OK;
}

HRESULT DreamySnowRenderer::EnsureSnowDriftBrushes(DreamyPalette palette)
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
        snowFillBrush_ && snowCrestBrush_)
    {
        return S_OK;
    }

    const DreamyPaletteSpec spec = getDreamyPaletteSpec(palette);
    const D2D1_COLOR_F topCol = D2D1::ColorF(spec.snowDriftTop.r,
                                             spec.snowDriftTop.g,
                                             spec.snowDriftTop.b,
                                             spec.snowDriftTop.a);
    const D2D1_COLOR_F botCol = D2D1::ColorF(spec.snowDriftBottom.r,
                                             spec.snowDriftBottom.g,
                                             spec.snowDriftBottom.b,
                                             spec.snowDriftBottom.a);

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
        D2D1::ColorF(spec.snowDriftCrest.r,
                     spec.snowDriftCrest.g,
                     spec.snowDriftCrest.b,
                     spec.snowDriftCrest.a),
        snowCrestBrush_.GetAddressOf());
    if (FAILED(hr))
        return hr;

    snowBrushPalette_ = palette;
    snowBrushesReady_ = true;
    return S_OK;
}

void DreamySnowRenderer::DrawSnowVectorMesh(
    const SnowVectorMesh &mesh) noexcept
{
    if (!mesh.fillGeometry || !snowFillBrush_)
        return;

    context_->SetTransform(D2D1::Matrix3x2F::Identity());
    context_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    snowFillBrush_->SetStartPoint(D2D1::Point2F(0.0f, mesh.minY));
    snowFillBrush_->SetEndPoint(
        D2D1::Point2F(0.0f, std::max(mesh.minY + 2.0f, mesh.maxY)));
    context_->FillGeometry(mesh.fillGeometry.Get(), snowFillBrush_.Get());
    if (mesh.crestGeometry && snowCrestBrush_)
    {
        context_->DrawGeometry(mesh.crestGeometry.Get(),
                               snowCrestBrush_.Get(),
                               1.15f,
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

    hr = EnsurePaletteResources(frame.palette);
    if (FAILED(hr))
    {
        if (IsDeviceLost(hr))
            DiscardDeviceResources();
        return hr;
    }

    hr = EnsureSnowDriftBrushes(frame.palette);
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

    // Draw distant bokeh by sprite variant.
    if (!twilight)
    {
        for (std::size_t variant = 0; variant < bokehSprites_.size(); ++variant)
        {
            for (const DreamyBokehInstance &b : frame.bokeh)
            {
                if (b.colorIndex % bokehSprites_.size() == variant)
                    QueueAxisAlignedSprite(b.center, b.radius, b.opacity);
            }
            FlushAxisAlignedBatch(bokehSprites_[variant].Get());
        }
    }

    if (twilight)
    {
        for (const DreamyFluffInstance &f : frame.fluffs)
        {
            if (f.isStarDust)
                QueueAxisAlignedSprite(f.center, f.radius * 2.1f, f.opacity);
        }
        FlushAxisAlignedBatch(starGrainSprite_.Get());

        for (const DreamyFluffInstance &f : frame.fluffs)
        {
            if (f.isStarDust)
                continue;
            ID2D1Bitmap        *sp       = flockSprites_[f.variant % 3U].Get();
            const float         rad      = f.radius * 1.95f;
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
    }
    else
    {
        for (std::size_t variant = 0; variant < fluffSprites_.size(); ++variant)
        {
            for (const DreamyFluffInstance &f : frame.fluffs)
            {
                if (f.variant % fluffSprites_.size() == variant)
                    QueueAxisAlignedSprite(f.center, f.radius * 1.95f, f.opacity);
            }
            FlushAxisAlignedBatch(fluffSprites_[variant].Get());
        }

        for (const DreamyFluffInstance &f : frame.fluffs)
        {
            if (f.glintStrength > 0.05f)
            {
                QueueAxisAlignedSprite(f.center, f.radius * 2.6f,
                                       f.glintStrength * 0.92f);
            }
        }
        FlushAxisAlignedBatch(glintSprite_.Get());
    }

    // 4. Near Layer: Mode-A Pearlescent Blossom Crystals (or Y2K Crystals) with 3D Leaf Flutter
    for (const DreamyCrystalInstance &c : frame.crystals)
    {
        ID2D1Bitmap *sp =
            crystalSprites_[c.variant % (twilight ? 2U : 4U)].Get();
        const float         angleDeg = c.angleRadians * 57.2957795f;
        const float         drawRad  = c.radius * (64.0f / 42.0f);
        const D2D1_POINT_2F pt       = D2D1::Point2F(c.center.x, c.center.y);
        context_->SetTransform(D2D1::Matrix3x2F::Scale(c.tiltScale, 1.0f, pt) *
                               D2D1::Matrix3x2F::Rotation(angleDeg, pt));
        const D2D1_RECT_F rc = D2D1::RectF(c.center.x - drawRad,
                                           c.center.y - drawRad,
                                           c.center.x + drawRad,
                                           c.center.y + drawRad);
        context_->DrawBitmap(
            sp, rc, c.opacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);

        if (twilight && c.shimmerStrength > 0.04f)
        {
            ID2D1Bitmap *shimmerSp = crystalShimmerSprites_[c.variant % 2U].Get();
            const float  sRad      = drawRad * 1.08f;
            const D2D1_RECT_F sRc  = D2D1::RectF(c.center.x - sRad,
                                                 c.center.y - sRad,
                                                 c.center.x + sRad,
                                                 c.center.y + sRad);
            context_->DrawBitmap(shimmerSp,
                                 sRc,
                                 std::min(1.0f, c.shimmerStrength * 0.98f),
                                 D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
    }

    // 4.5. Near-Camera Fast Out-of-Focus Milky Snow Puffs (Twilight foreground parallax!)
    if (twilight && lensPuffSprite_)
    {
        for (const DreamyBokehInstance &b : frame.bokeh)
        {
            const float         angleDeg = b.angleRadians * 57.2957795f;
            const D2D1_POINT_2F pt       = D2D1::Point2F(b.center.x, b.center.y);
            context_->SetTransform(D2D1::Matrix3x2F::Scale(1.22f, 0.88f, pt) *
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
    FlushAxisAlignedBatch(fluffSprites_[0].Get());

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
    for (auto &sp : bokehSprites_)
        sp.Reset();
    for (auto &sp : fluffSprites_)
        sp.Reset();
    starGrainSprite_.Reset();
    flockFlashSprite_.Reset();
    lensPuffSprite_.Reset();
    glintSprite_.Reset();
    grainDotSprite_.Reset();
    debugBrush_.Reset();
    snowFillBrush_.Reset();
    snowCrestBrush_.Reset();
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
