#include "DreamySnowRenderer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace yuki::windows
{
namespace
{
using Microsoft::WRL::ComPtr;

struct RgbaColor
{
    float r = 1.0f;
    float g = 1.0f;
    float b = 1.0f;
    float a = 1.0f;
};

struct PaletteSpec
{
    std::array<RgbaColor, 4> crystalGlow;
    std::array<RgbaColor, 2> fluffGlow;
    std::array<RgbaColor, 4> bokehOrb;
    RgbaColor                sandBase;
    RgbaColor                sandShadow;
    RgbaColor                sandSparkle;
    RgbaColor                sandHalo;
};

[[nodiscard]] PaletteSpec GetPaletteSpec(DreamyPalette palette) noexcept
{
    switch (palette)
    {
    case DreamyPalette::pureIce:
        return {
            {{{0.38f, 0.88f, 1.00f, 1.0f},
              {0.56f, 0.94f, 1.00f, 1.0f},
              {0.48f, 0.80f, 1.00f, 1.0f},
              {0.68f, 0.96f, 1.00f, 1.0f}}},
            {{{0.52f, 0.92f, 1.00f, 1.0f}, {0.72f, 0.96f, 1.00f, 1.0f}}},
            {{{0.42f, 0.89f, 1.00f, 1.0f},
              {0.58f, 0.83f, 1.00f, 1.0f},
              {0.74f, 0.96f, 1.00f, 1.0f},
              {0.48f, 0.78f, 1.00f, 1.0f}}},
            {0.95f, 0.99f, 1.00f, 0.95f},
            {0.66f, 0.85f, 0.99f, 0.92f},
            {0.90f, 0.99f, 1.00f, 0.98f},
            {0.58f, 0.91f, 1.00f, 0.36f},
        };

    case DreamyPalette::warmGlow:
        return {
            {{{1.00f, 0.87f, 0.65f, 1.0f},
              {0.70f, 0.89f, 1.00f, 1.0f},
              {1.00f, 0.78f, 0.68f, 1.0f},
              {1.00f, 0.93f, 0.78f, 1.0f}}},
            {{{1.00f, 0.91f, 0.74f, 1.0f}, {0.80f, 0.92f, 1.00f, 1.0f}}},
            {{{1.00f, 0.86f, 0.58f, 1.0f},
              {1.00f, 0.76f, 0.64f, 1.0f},
              {1.00f, 0.95f, 0.80f, 1.0f},
              {0.72f, 0.87f, 1.00f, 1.0f}}},
            {1.00f, 0.98f, 0.96f, 0.95f},
            {0.84f, 0.83f, 0.90f, 0.92f},
            {1.00f, 0.96f, 0.84f, 0.98f},
            {1.00f, 0.90f, 0.74f, 0.35f},
        };

    case DreamyPalette::y2kDreamy:
        return {
            {{{0.46f, 0.87f, 1.00f, 1.0f},
              {0.83f, 0.68f, 1.00f, 1.0f},
              {1.00f, 0.71f, 0.91f, 1.0f},
              {0.64f, 0.77f, 1.00f, 1.0f}}},
            {{{0.60f, 0.91f, 1.00f, 1.0f}, {0.92f, 0.78f, 1.00f, 1.0f}}},
            {{{0.50f, 0.88f, 1.00f, 1.0f},
              {0.65f, 0.76f, 1.00f, 1.0f},
              {1.00f, 0.71f, 0.90f, 1.0f},
              {0.85f, 0.70f, 1.00f, 1.0f}}},
            {0.96f, 0.98f, 1.00f, 0.95f},
            {0.71f, 0.84f, 0.98f, 0.92f},
            {1.00f, 0.94f, 0.99f, 0.98f},
            {0.72f, 0.88f, 1.00f, 0.36f},
        };

    case DreamyPalette::twilightSnowscape:
    default:
        return {
            {{{0.48f, 0.91f, 1.00f, 1.0f},
              {0.88f, 0.71f, 1.00f, 1.0f},
              {0.77f, 0.84f, 1.00f, 1.0f},
              {0.62f, 0.89f, 1.00f, 1.0f}}},
            {{{0.77f, 0.84f, 1.00f, 1.0f}, {0.71f, 0.80f, 0.99f, 1.0f}}},
            {{{0.83f, 0.89f, 1.00f, 1.0f},
              {0.78f, 0.85f, 1.00f, 1.0f},
              {0.88f, 0.92f, 1.00f, 1.0f},
              {0.75f, 0.83f, 0.99f, 1.0f}}},
            {0.97f, 0.985f, 1.00f, 0.96f},
            {0.70f, 0.78f, 0.93f, 0.92f},
            {1.00f, 1.00f, 1.00f, 0.99f},
            {0.74f, 0.84f, 1.00f, 0.30f},
        };
    }
}

[[nodiscard]] std::uint32_t PackPremultipliedBgra(float r,
                                                  float g,
                                                  float b,
                                                  float a) noexcept
{
    const float ca = std::clamp(a, 0.0f, 1.0f);
    const auto  pb = static_cast<std::uint32_t>(
        std::lround(std::clamp(b, 0.0f, 1.0f) * ca * 255.0f));
    const auto pg = static_cast<std::uint32_t>(
        std::lround(std::clamp(g, 0.0f, 1.0f) * ca * 255.0f));
    const auto pr = static_cast<std::uint32_t>(
        std::lround(std::clamp(r, 0.0f, 1.0f) * ca * 255.0f));
    const auto pa = static_cast<std::uint32_t>(std::lround(ca * 255.0f));
    return pb | (pg << 8U) | (pr << 16U) | (pa << 24U);
}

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

    const PaletteSpec spec     = GetPaletteSpec(palette);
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

    // 5. Sandpile Premultiplied BGRA LUT
    sandPremulBgraLut_[0] = 0U;
    for (std::uint32_t i = 1U; i < 256U; ++i)
    {
        const bool  isSparkle = i >= 238U;
        const float t         = static_cast<float>(i % 64U) / 63.0f;
        const RgbaColor &hi   = isSparkle ? spec.sandSparkle : spec.sandBase;
        const RgbaColor &lo   = spec.sandShadow;
        const float      mix  = isSparkle ? 0.94f : (0.32f + 0.68f * t);
        const float r = lo.r + (hi.r - lo.r) * mix;
        const float g = lo.g + (hi.g - lo.g) * mix;
        const float b = lo.b + (hi.b - lo.b) * mix;
        const float a = isSparkle ? 0.98f : 0.94f;
        sandPremulBgraLut_[i] = PackPremultipliedBgra(r, g, b, a);
    }
    sandCrustPremulBgra_ = PackPremultipliedBgra(1.0f, 1.0f, 1.0f, 0.98f);
    sandHaloPremulBgra_  = PackPremultipliedBgra(
        spec.sandHalo.r, spec.sandHalo.g, spec.sandHalo.b, spec.sandHalo.a);

    cachedPalette_      = palette;
    spritesReady_       = true;
    bottomSandRevision_ = 0; // Force sand bitmap recolor on palette change
    return S_OK;
}

HRESULT DreamySnowRenderer::UpdateBottomSandBitmap(const DreamySandBand &band,
                                                   DreamyPalette         palette)
{
    if (band.gridWidth == 0U || band.gridHeight == 0U ||
        band.cells.size() <
            static_cast<std::size_t>(band.gridWidth) * band.gridHeight)
    {
        return S_OK;
    }

    const std::uint32_t bmpW = band.gridWidth * 2U;
    const std::uint32_t bmpH = band.gridHeight * 2U;

    if (!bottomSandBitmap_ || bottomSandWidth_ != bmpW ||
        bottomSandHeight_ != bmpH)
    {
        bottomSandBitmap_.Reset();
        const auto props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                              D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f,
            96.0f);
        const HRESULT hr = context_->CreateBitmap(
            D2D1::SizeU(bmpW, bmpH),
            nullptr,
            0,
            props,
            bottomSandBitmap_.GetAddressOf());
        if (FAILED(hr))
            return hr;
        bottomSandWidth_    = bmpW;
        bottomSandHeight_   = bmpH;
        bottomSandRevision_ = 0;
    }

    if (bottomSandRevision_ == band.revision && cachedPalette_ == palette)
        return S_OK;

    const PaletteSpec spec = GetPaletteSpec(palette);
    std::vector<float> hA(band.gridWidth, 0.0f);
    std::vector<float> hB(band.gridWidth, 0.0f);
    for (std::uint32_t gx = 0; gx < band.gridWidth; ++gx)
    {
        for (std::uint32_t gy = 0; gy < band.gridHeight; ++gy)
        {
            if (band.cells[static_cast<std::size_t>(gy) * band.gridWidth + gx] !=
                0U)
            {
                hA[gx] = static_cast<float>(band.gridHeight - gy) * 2.0f;
                break;
            }
        }
    }
    for (int pass = 0; pass < 7; ++pass)
    {
        for (std::uint32_t gx = 0; gx < band.gridWidth; ++gx)
        {
            const float l = hA[gx > 0U ? gx - 1U : gx];
            const float c = hA[gx];
            const float r = hA[gx + 1U < band.gridWidth ? gx + 1U : gx];
            hB[gx]        = 0.25f * l + 0.50f * c + 0.25f * r;
        }
        hA.swap(hB);
    }

    const std::size_t total = static_cast<std::size_t>(bmpW) * bmpH;
    pixelScratch_.assign(total, 0U);

    const auto smooth01 = [](float t) noexcept {
        const float c = std::clamp(t, 0.0f, 1.0f);
        return c * c * (3.0f - 2.0f * c);
    };

    for (std::uint32_t px = 0; px < bmpW; ++px)
    {
        const float u  = (static_cast<float>(px) + 0.5f) * 0.5f - 0.5f;
        const int   i0 = std::clamp(
            static_cast<int>(std::floor(u)), 0, static_cast<int>(band.gridWidth) - 1);
        const int i1 =
            std::min(i0 + 1, static_cast<int>(band.gridWidth) - 1);
        const float frac = std::clamp(u - static_cast<float>(i0), 0.0f, 1.0f);
        const float hDip =
            hA[static_cast<std::size_t>(i0)] * (1.0f - frac) +
            hA[static_cast<std::size_t>(i1)] * frac;
        if (hDip < 0.30f)
            continue;

        const float surfPy = static_cast<float>(bmpH) - hDip;
        const int   pyStart =
            std::max(0, static_cast<int>(std::floor(surfPy - 2.4f)));

        for (int py = pyStart; py < static_cast<int>(bmpH); ++py)
        {
            const float pyCenter = static_cast<float>(py) + 0.5f;
            const float depth    = pyCenter - surfPy;

            // Soft moonlight air glow just above the snow ridge
            if (depth < -0.35f)
            {
                const float haloA = smooth01((depth + 2.3f) / 2.0f) * 0.20f;
                if (haloA > 0.005f)
                {
                    pixelScratch_[static_cast<std::size_t>(py) * bmpW + px] =
                        PackPremultipliedBgra(
                            spec.sandHalo.r * 0.5f + 0.5f,
                            spec.sandHalo.g * 0.5f + 0.5f,
                            1.0f,
                            haloA);
                }
                continue;
            }

            const float topCov       = smooth01((depth + 1.15f) / 1.75f);
            const float distFromBase = static_cast<float>(bmpH) - pyCenter;
            const float frostBaseFade =
                0.38f + 0.62f * smooth01(distFromBase / 3.4f);

            // Velvet subsurface scattering gradient (bright white ridge -> silky twilight periwinkle shadow)
            const float ridgeMix = 1.0f - smooth01(depth / 2.4f);
            const float relDepth =
                std::clamp(depth / std::max(hDip, 4.0f), 0.0f, 1.0f);
            const float bodyShade = std::pow(relDepth, 0.85f);

            float r = spec.sandBase.r +
                      (spec.sandShadow.r - spec.sandBase.r) * bodyShade;
            float g = spec.sandBase.g +
                      (spec.sandShadow.g - spec.sandBase.g) * bodyShade;
            float b = spec.sandBase.b +
                      (spec.sandShadow.b - spec.sandBase.b) * bodyShade;

            // Luminous pure-white sunlit crest + sparse delicate crystal glints
            const bool crestSparkle =
                (hDip >= 5.0f && depth >= 0.1f && depth <= 1.5f &&
                 ((px * 13U + 7U) % 31U == 0U));
            const float whiteBoost =
                crestSparkle ? 1.0f : (ridgeMix * 0.88f);
            r = r + (1.0f - r) * whiteBoost;
            g = g + (1.0f - g) * whiteBoost;
            b = b + (1.0f - b) * whiteBoost;

            const float alpha =
                topCov * frostBaseFade * (crestSparkle ? 0.98f : 0.91f);
            if (alpha <= 0.008f)
                continue;

            pixelScratch_[static_cast<std::size_t>(py) * bmpW + px] =
                PackPremultipliedBgra(r, g, b, alpha);
        }
    }

    const D2D1_RECT_U dest = D2D1::RectU(0U, 0U, bmpW, bmpH);
    const HRESULT     hr   = bottomSandBitmap_->CopyFromMemory(
        &dest, pixelScratch_.data(), bmpW * 4U);
    if (SUCCEEDED(hr))
        bottomSandRevision_ = band.revision;
    return hr;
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

    const std::uint32_t bmpW = pile.gridWidth * 2U;
    const std::uint32_t bmpH = pile.gridHeight * 2U;

    if (!roofScratchBitmap_ || roofScratchWidth_ < bmpW ||
        roofScratchHeight_ < bmpH)
    {
        roofScratchBitmap_.Reset();
        const std::uint32_t allocW = std::max(bmpW, 1024U);
        const std::uint32_t allocH = std::max(bmpH, 64U);
        const auto props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                              D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f,
            96.0f);
        const HRESULT hr = context_->CreateBitmap(
            D2D1::SizeU(allocW, allocH),
            nullptr,
            0,
            props,
            roofScratchBitmap_.GetAddressOf());
        if (FAILED(hr))
            return hr;
        roofScratchWidth_  = allocW;
        roofScratchHeight_ = allocH;
    }

    const PaletteSpec  spec = GetPaletteSpec(cachedPalette_);
    std::vector<float> hA(pile.gridWidth, 0.0f);
    std::vector<float> hB(pile.gridWidth, 0.0f);
    for (std::uint32_t gx = 0; gx < pile.gridWidth; ++gx)
    {
        for (std::uint32_t gy = 0; gy < pile.gridHeight; ++gy)
        {
            if (pile.cells[static_cast<std::size_t>(gy) * pile.gridWidth + gx] !=
                0U)
            {
                hA[gx] = static_cast<float>(pile.gridHeight - gy) * 2.0f;
                break;
            }
        }
    }
    for (int pass = 0; pass < 7; ++pass)
    {
        for (std::uint32_t gx = 0; gx < pile.gridWidth; ++gx)
        {
            const float l = hA[gx > 0U ? gx - 1U : gx];
            const float c = hA[gx];
            const float r = hA[gx + 1U < pile.gridWidth ? gx + 1U : gx];
            hB[gx]        = 0.25f * l + 0.50f * c + 0.25f * r;
        }
        hA.swap(hB);
    }

    const std::size_t total = static_cast<std::size_t>(bmpW) * bmpH;
    if (pixelScratch_.size() < total)
        pixelScratch_.resize(total);
    std::fill_n(pixelScratch_.begin(), total, 0U);

    const auto smooth01 = [](float t) noexcept {
        const float c = std::clamp(t, 0.0f, 1.0f);
        return c * c * (3.0f - 2.0f * c);
    };

    for (std::uint32_t px = 0; px < bmpW; ++px)
    {
        const float xDip      = pile.leftDip + (static_cast<float>(px) + 0.5f);
        float       spanEdgeD = 0.0f;
        for (const Range &span : pile.visibleSpans)
        {
            if (xDip >= span.begin && xDip < span.end)
            {
                spanEdgeD =
                    std::max(spanEdgeD, std::min(xDip - span.begin, span.end - xDip));
            }
        }
        if (spanEdgeD <= 0.0f)
            continue;

        const float u  = (static_cast<float>(px) + 0.5f) * 0.5f - 0.5f;
        const int   i0 = std::clamp(
            static_cast<int>(std::floor(u)), 0, static_cast<int>(pile.gridWidth) - 1);
        const int i1 =
            std::min(i0 + 1, static_cast<int>(pile.gridWidth) - 1);
        const float frac = std::clamp(u - static_cast<float>(i0), 0.0f, 1.0f);
        const float edgeTaper = smooth01(spanEdgeD / 14.0f);
        const float tipAlpha  = smooth01(spanEdgeD / 7.0f);
        const float hDip =
            (hA[static_cast<std::size_t>(i0)] * (1.0f - frac) +
             hA[static_cast<std::size_t>(i1)] * frac) *
            edgeTaper;
        if (hDip < 0.30f || tipAlpha <= 0.02f)
            continue;

        const float surfPy = static_cast<float>(bmpH) - hDip;
        const int   pyStart =
            std::max(0, static_cast<int>(std::floor(surfPy - 2.2f)));

        for (int py = pyStart; py < static_cast<int>(bmpH); ++py)
        {
            const float pyCenter = static_cast<float>(py) + 0.5f;
            const float depth    = pyCenter - surfPy;

            if (depth < -0.35f)
            {
                const float haloA =
                    smooth01((depth + 2.1f) / 1.8f) * 0.19f * tipAlpha;
                if (haloA > 0.005f)
                {
                    pixelScratch_[static_cast<std::size_t>(py) * bmpW + px] =
                        PackPremultipliedBgra(
                            spec.sandHalo.r * 0.5f + 0.5f,
                            spec.sandHalo.g * 0.5f + 0.5f,
                            1.0f,
                            haloA);
                }
                continue;
            }

            const float topCov       = smooth01((depth + 1.15f) / 1.7f);
            const float distFromBase = static_cast<float>(bmpH) - pyCenter;
            const float frostBaseFade =
                0.34f + 0.66f * smooth01(distFromBase / 3.2f);

            const float ridgeMix = 1.0f - smooth01(depth / 2.2f);
            const float relDepth =
                std::clamp(depth / std::max(hDip, 3.5f), 0.0f, 1.0f);
            const float bodyShade = std::pow(relDepth, 0.85f);

            float r = spec.sandBase.r +
                      (spec.sandShadow.r - spec.sandBase.r) * bodyShade;
            float g = spec.sandBase.g +
                      (spec.sandShadow.g - spec.sandBase.g) * bodyShade;
            float b = spec.sandBase.b +
                      (spec.sandShadow.b - spec.sandBase.b) * bodyShade;

            const bool crestSparkle =
                (hDip >= 4.5f && depth >= 0.1f && depth <= 1.4f &&
                 ((px * 17U + 5U) % 33U == 0U));
            const float whiteBoost =
                crestSparkle ? 1.0f : (ridgeMix * 0.90f);
            r = r + (1.0f - r) * whiteBoost;
            g = g + (1.0f - g) * whiteBoost;
            b = b + (1.0f - b) * whiteBoost;

            const float alpha = topCov * tipAlpha * frostBaseFade *
                                (crestSparkle ? 0.97f : 0.90f);
            if (alpha <= 0.008f)
                continue;

            pixelScratch_[static_cast<std::size_t>(py) * bmpW + px] =
                PackPremultipliedBgra(r, g, b, alpha);
        }
    }

    const D2D1_RECT_U uploadRect = D2D1::RectU(0U, 0U, bmpW, bmpH);
    const HRESULT     hr         = roofScratchBitmap_->CopyFromMemory(
        &uploadRect, pixelScratch_.data(), bmpW * 4U);
    if (FAILED(hr))
        return hr;

    const float stripHeightDip =
        static_cast<float>(pile.gridHeight) * pile.cellDip;
    const float stripWidthDip =
        static_cast<float>(pile.gridWidth) * pile.cellDip;
    const D2D1_RECT_F destRect = D2D1::RectF(pile.leftDip,
                                             pile.baseYDip - stripHeightDip,
                                             pile.leftDip + stripWidthDip,
                                             pile.baseYDip);
    const D2D1_RECT_F srcRect =
        D2D1::RectF(0.0f, 0.0f, static_cast<float>(bmpW), static_cast<float>(bmpH));
    context_->DrawBitmap(roofScratchBitmap_.Get(),
                         destRect,
                         1.0f,
                         D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,
                         srcRect);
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

HRESULT DreamySnowRenderer::Render(HWND                     window,
                                   const DreamyRenderFrame &frame)
{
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

    hr = UpdateBottomSandBitmap(frame.bottomSand, frame.palette);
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

    // 1. Far Layer: Y2K Bokeh Orbs (only in preserved Y2K palettes; Twilight uses near-lens puffs in front!)
    if (!twilight)
    {
        for (const DreamyBokehInstance &b : frame.bokeh)
        {
            ID2D1Bitmap *sp = bokehSprites_[b.colorIndex % 4U].Get();
            const D2D1_RECT_F rc = D2D1::RectF(b.center.x - b.radius,
                                               b.center.y - b.radius,
                                               b.center.x + b.radius,
                                               b.center.y + b.radius);
            context_->DrawBitmap(
                sp, rc, b.opacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
    }

    // 2. Starry Snow Dust + Mid Irregular Snow Flocks (Twilight) OR Crisp Fluffs (Y2K)
    if (twilight)
    {
        for (const DreamyFluffInstance &f : frame.fluffs)
        {
            if (!f.isStarDust)
                continue;
            const float       rad = f.radius * 2.1f;
            const D2D1_RECT_F rc  = D2D1::RectF(f.center.x - rad,
                                                f.center.y - rad,
                                                f.center.x + rad,
                                                f.center.y + rad);
            context_->DrawBitmap(starGrainSprite_.Get(),
                                 rc,
                                 f.opacity,
                                 D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }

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

            if (f.glintStrength > 0.05f && flockFlashSprite_)
            {
                context_->SetTransform(D2D1::Matrix3x2F::Identity());
                const float       gRad = f.radius * 2.4f;
                const D2D1_RECT_F gRc  = D2D1::RectF(f.center.x - gRad,
                                                     f.center.y - gRad,
                                                     f.center.x + gRad,
                                                     f.center.y + gRad);
                context_->DrawBitmap(flockFlashSprite_.Get(),
                                     gRc,
                                     std::min(1.0f, f.glintStrength * 0.90f),
                                     D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            }
        }
        context_->SetTransform(D2D1::Matrix3x2F::Identity());
    }
    else
    {
        for (const DreamyFluffInstance &f : frame.fluffs)
        {
            ID2D1Bitmap      *sp      = fluffSprites_[f.variant % 2U].Get();
            const float       drawRad = f.radius * 1.95f;
            const D2D1_RECT_F rc      = D2D1::RectF(f.center.x - drawRad,
                                                    f.center.y - drawRad,
                                                    f.center.x + drawRad,
                                                    f.center.y + drawRad);
            context_->DrawBitmap(
                sp, rc, f.opacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);

            if (f.glintStrength > 0.05f && glintSprite_)
            {
                const float       gRad = f.radius * 2.6f;
                const D2D1_RECT_F gRc  = D2D1::RectF(f.center.x - gRad,
                                                     f.center.y - gRad,
                                                     f.center.x + gRad,
                                                     f.center.y + gRad);
                context_->DrawBitmap(glintSprite_.Get(),
                                     gRc,
                                     std::min(1.0f, f.glintStrength * 0.92f),
                                     D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            }
        }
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

    // 5. Foreground Velvet Snowdrifts (Window Roof Drifts + Bottom Snowbank + Unclipped Cascading Avalanche!)
    for (const DreamyRoofPile &pile : frame.roofPiles)
    {
        (void)DrawRoofPile(pile);
    }

    if (bottomSandBitmap_ && frame.bottomSand.gridWidth > 0U &&
        frame.bottomSand.gridHeight > 0U)
    {
        const float wDip =
            static_cast<float>(frame.bottomSand.gridWidth) *
            frame.bottomSand.cellDip;
        const float hDip =
            static_cast<float>(frame.bottomSand.gridHeight) *
            frame.bottomSand.cellDip;
        const D2D1_RECT_F rc = D2D1::RectF(0.0f,
                                           frame.bottomSand.originY,
                                           wDip,
                                           frame.bottomSand.originY + hDip);
        context_->DrawBitmap(bottomSandBitmap_.Get(),
                             rc,
                             1.0f,
                             D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }

    for (const DreamyAvalancheInstance &a : frame.avalanche)
    {
        if (a.isMist)
        {
            ID2D1Bitmap      *mistSp = fluffSprites_[0].Get();
            const D2D1_RECT_F rc     = D2D1::RectF(a.center.x - a.radius,
                                                   a.center.y - a.radius,
                                                   a.center.x + a.radius,
                                                   a.center.y + a.radius);
            context_->DrawBitmap(
                mistSp, rc, a.opacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
        else
        {
            const float       r  = 1.65f;
            const D2D1_RECT_F rc = D2D1::RectF(
                a.center.x - r, a.center.y - r, a.center.x + r, a.center.y + r);
            context_->DrawBitmap(grainDotSprite_.Get(),
                                 rc,
                                 a.opacity,
                                 D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
    }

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
    bottomSandBitmap_.Reset();
    roofScratchBitmap_.Reset();
    windowMaskLayer_.Reset();
    bottomSandWidth_    = 0;
    bottomSandHeight_   = 0;
    bottomSandRevision_ = 0;
    roofScratchWidth_   = 0;
    roofScratchHeight_  = 0;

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
