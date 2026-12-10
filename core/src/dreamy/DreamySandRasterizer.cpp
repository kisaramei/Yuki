#include "yuki/dreamy/DreamySandRasterizer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace yuki
{
namespace
{
[[nodiscard]] float smoothstep01(float t) noexcept
{
    const float c = std::clamp(t, 0.0f, 1.0f);
    return c * c * (3.0f - 2.0f * c);
}

[[nodiscard]] std::uint32_t packPixel(PixelChannelOrder order,
                                      float             r,
                                      float             g,
                                      float             b,
                                      float             a) noexcept
{
    return order == PixelChannelOrder::rgbaPremultiplied
               ? packPremultipliedRgba(r, g, b, a)
               : packPremultipliedBgra(r, g, b, a);
}

[[nodiscard]] const std::vector<float> &buildSmoothedColumnHeights(
    const std::vector<std::uint8_t> &cells,
    std::uint32_t gridWidth,
    std::uint32_t gridHeight)
{
    thread_local std::vector<float> tlsHeights;
    thread_local std::vector<float> tlsScratch;
    tlsHeights.assign(gridWidth, 0.0f);
    tlsScratch.resize(gridWidth);
    for (std::uint32_t gx = 0; gx < gridWidth; ++gx)
    {
        for (std::uint32_t gy = 0; gy < gridHeight; ++gy)
        {
            if (cells[static_cast<std::size_t>(gy) * gridWidth + gx] != 0U)
            {
                tlsHeights[gx] = static_cast<float>(gridHeight - gy) * 2.0f;
                break;
            }
        }
    }
    for (int pass = 0; pass < 7; ++pass)
    {
        for (std::uint32_t gx = 0; gx < gridWidth; ++gx)
        {
            const float l  = tlsHeights[gx > 0U ? gx - 1U : gx];
            const float c  = tlsHeights[gx];
            const float r  = tlsHeights[gx + 1U < gridWidth ? gx + 1U : gx];
            tlsScratch[gx]    = 0.25f * l + 0.50f * c + 0.25f * r;
        }
        tlsHeights.swap(tlsScratch);
    }
    return tlsHeights;
}
}  // namespace

bool rasterizeBottomSandBand(const DreamySandBand      &band,
                             DreamyPalette              palette,
                             std::vector<std::uint32_t> &outPixels,
                             std::uint32_t              &outWidth,
                             std::uint32_t              &outHeight,
                             PixelChannelOrder          order)
{
    outWidth  = 0U;
    outHeight = 0U;
    if (band.gridWidth == 0U || band.gridHeight == 0U ||
        band.cells.size() <
            static_cast<std::size_t>(band.gridWidth) * band.gridHeight)
    {
        return false;
    }

    const std::uint32_t bmpW = band.gridWidth * 2U;
    const std::uint32_t bmpH = band.gridHeight * 2U;
    outWidth                 = bmpW;
    outHeight                = bmpH;

    const std::size_t total = static_cast<std::size_t>(bmpW) * bmpH;
    outPixels.resize(total);
    std::fill_n(outPixels.begin(), total, 0U);
    if (band.isEmpty)
        return true;

    const auto &heights =
        buildSmoothedColumnHeights(band.cells, band.gridWidth, band.gridHeight);
    const float maxHDip = *std::max_element(heights.begin(), heights.end());
    if (maxHDip < 0.30f)
        return true;

    const auto activeTopRow = static_cast<std::uint32_t>(std::max(
        0, static_cast<int>(std::floor(static_cast<float>(bmpH) - maxHDip - 3.0f))));
    const auto spec = getDreamyPaletteSpec(palette);

    for (std::uint32_t px = 0; px < bmpW; ++px)
    {
        const float u  = (static_cast<float>(px) + 0.5f) * 0.5f - 0.5f;
        const int   i0 = std::clamp(
            static_cast<int>(std::floor(u)), 0, static_cast<int>(band.gridWidth) - 1);
        const int i1 =
            std::min(i0 + 1, static_cast<int>(band.gridWidth) - 1);
        const float frac = std::clamp(u - static_cast<float>(i0), 0.0f, 1.0f);
        const float hDip =
            heights[static_cast<std::size_t>(i0)] * (1.0f - frac) +
            heights[static_cast<std::size_t>(i1)] * frac;
        if (hDip < 0.30f)
            continue;

        const float surfPy = static_cast<float>(bmpH) - hDip;
        const auto pyStart = static_cast<std::uint32_t>(
            std::max(static_cast<int>(activeTopRow),
                     static_cast<int>(std::floor(surfPy - 2.4f))));

        for (std::uint32_t py = pyStart; py < bmpH; ++py)
        {
            const float pyCenter = static_cast<float>(py) + 0.5f;
            const float depth    = pyCenter - surfPy;

            if (depth < -0.35f)
            {
                const float haloA = smoothstep01((depth + 2.3f) / 2.0f) * 0.20f;
                if (haloA > 0.005f)
                {
                    outPixels[static_cast<std::size_t>(py) * bmpW + px] =
                        packPixel(order,
                                  spec.sandHalo.r * 0.5f + 0.5f,
                                  spec.sandHalo.g * 0.5f + 0.5f,
                                  1.0f,
                                  haloA);
                }
                continue;
            }

            const float topCov       = smoothstep01((depth + 1.15f) / 1.75f);
            const float distFromBase = static_cast<float>(bmpH) - pyCenter;
            const float frostBaseFade =
                0.38f + 0.62f * smoothstep01(distFromBase / 3.4f);

            const float ridgeMix = 1.0f - smoothstep01(depth / 2.4f);
            const float relDepth =
                std::clamp(depth / std::max(hDip, 4.0f), 0.0f, 1.0f);
            const float bodyShade = relDepth * (0.20f + 0.80f * std::sqrt(relDepth));

            float r = spec.sandBase.r +
                      (spec.sandShadow.r - spec.sandBase.r) * bodyShade;
            float g = spec.sandBase.g +
                      (spec.sandShadow.g - spec.sandBase.g) * bodyShade;
            float b = spec.sandBase.b +
                      (spec.sandShadow.b - spec.sandBase.b) * bodyShade;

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

            outPixels[static_cast<std::size_t>(py) * bmpW + px] =
                packPixel(order, r, g, b, alpha);
        }
    }
    return true;
}

bool rasterizeRoofSnowPile(const DreamyRoofPile      &pile,
                           DreamyPalette              palette,
                           std::vector<std::uint32_t> &outPixels,
                           std::uint32_t              &outWidth,
                           std::uint32_t              &outHeight,
                           PixelChannelOrder          order)
{
    outWidth  = 0U;
    outHeight = 0U;
    if (pile.gridWidth == 0U || pile.gridHeight == 0U ||
        pile.visibleSpans.empty() ||
        pile.cells.size() <
            static_cast<std::size_t>(pile.gridWidth) * pile.gridHeight)
    {
        return false;
    }

    const std::uint32_t bmpW = pile.gridWidth * 2U;
    const std::uint32_t bmpH = pile.gridHeight * 2U;
    outWidth                 = bmpW;
    outHeight                = bmpH;

    const std::size_t total = static_cast<std::size_t>(bmpW) * bmpH;
    outPixels.resize(total);
    std::fill_n(outPixels.begin(), total, 0U);

    const auto &heights =
        buildSmoothedColumnHeights(pile.cells, pile.gridWidth, pile.gridHeight);
    const float maxHDip = *std::max_element(heights.begin(), heights.end());
    if (maxHDip < 0.30f)
        return true;

    const auto activeTopRow = static_cast<std::uint32_t>(std::max(
        0, static_cast<int>(std::floor(static_cast<float>(bmpH) - maxHDip - 3.0f))));
    const auto spec = getDreamyPaletteSpec(palette);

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
        const float frac      = std::clamp(u - static_cast<float>(i0), 0.0f, 1.0f);
        const float edgeTaper = smoothstep01(spanEdgeD / 14.0f);
        const float tipAlpha  = smoothstep01(spanEdgeD / 7.0f);
        const float hDip =
            (heights[static_cast<std::size_t>(i0)] * (1.0f - frac) +
             heights[static_cast<std::size_t>(i1)] * frac) *
            edgeTaper;
        if (hDip < 0.30f || tipAlpha <= 0.02f)
            continue;

        const float surfPy = static_cast<float>(bmpH) - hDip;
        const auto pyStart = static_cast<std::uint32_t>(
            std::max(static_cast<int>(activeTopRow),
                     static_cast<int>(std::floor(surfPy - 2.2f))));

        for (std::uint32_t py = pyStart; py < bmpH; ++py)
        {
            const float pyCenter = static_cast<float>(py) + 0.5f;
            const float depth    = pyCenter - surfPy;

            if (depth < -0.35f)
            {
                const float haloA =
                    smoothstep01((depth + 2.1f) / 1.8f) * 0.19f * tipAlpha;
                if (haloA > 0.005f)
                {
                    outPixels[static_cast<std::size_t>(py) * bmpW + px] =
                        packPixel(order,
                                  spec.sandHalo.r * 0.5f + 0.5f,
                                  spec.sandHalo.g * 0.5f + 0.5f,
                                  1.0f,
                                  haloA);
                }
                continue;
            }

            const float topCov       = smoothstep01((depth + 1.15f) / 1.7f);
            const float distFromBase = static_cast<float>(bmpH) - pyCenter;
            const float frostBaseFade =
                0.34f + 0.66f * smoothstep01(distFromBase / 3.2f);

            const float ridgeMix = 1.0f - smoothstep01(depth / 2.2f);
            const float relDepth =
                std::clamp(depth / std::max(hDip, 3.5f), 0.0f, 1.0f);
            const float bodyShade = relDepth * (0.20f + 0.80f * std::sqrt(relDepth));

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

            outPixels[static_cast<std::size_t>(py) * bmpW + px] =
                packPixel(order, r, g, b, alpha);
        }
    }
    return true;
}

}  // namespace yuki
