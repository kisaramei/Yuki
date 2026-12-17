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

[[nodiscard]] std::uint32_t mixHash32(std::uint32_t x) noexcept
{
    x ^= x >> 16U;
    x *= 0x7feb352dU;
    x ^= x >> 15U;
    x *= 0x846ca68bU;
    x ^= x >> 16U;
    return x;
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
    std::uint32_t gridHeight,
    float cellDip = 2.0f)
{
    thread_local std::vector<float> tlsHeights;
    thread_local std::vector<float> tlsScratch;
    tlsHeights.assign(gridWidth, 0.0f);
    tlsScratch.resize(gridWidth);
    for (std::uint32_t gx = 0; gx < gridWidth; ++gx)
    {
        std::uint32_t topH = 0U;
        std::uint32_t massCount = 0U;
        for (std::uint32_t gy = 0; gy < gridHeight; ++gy)
        {
            if (cells[static_cast<std::size_t>(gy) * gridWidth + gx] != 0U)
            {
                if (topH == 0U)
                    topH = gridHeight - gy;
                ++massCount;
            }
        }
        if (topH > 0U)
        {
            tlsHeights[gx] =
                (0.55f * static_cast<float>(topH) +
                 0.45f * static_cast<float>(massCount)) *
                cellDip;
        }
    }
    for (int pass = 0; pass < 14; ++pass)
    {
        for (std::uint32_t gx = 0; gx < gridWidth; ++gx)
        {
            const float l = tlsHeights[gx > 0U ? gx - 1U : gx];
            const float c = tlsHeights[gx];
            const float r = tlsHeights[gx + 1U < gridWidth ? gx + 1U : gx];
            tlsScratch[gx] = 0.25f * l + 0.50f * c + 0.25f * r;
        }
        tlsHeights.swap(tlsScratch);
    }
    return tlsHeights;
}

[[nodiscard]] float sampleCatmullRomHeight(const std::vector<float> &h,
                                           float u) noexcept
{
    if (h.empty())
        return 0.0f;
    const int n = static_cast<int>(h.size());
    if (n == 1)
        return h[0];
    const float clampedU = std::clamp(u, 0.0f, static_cast<float>(n - 1));
    const int i1 = std::clamp(static_cast<int>(std::floor(clampedU)), 0, n - 2);
    const int i0 = std::max(0, i1 - 1);
    const int i2 = i1 + 1;
    const int i3 = std::min(n - 1, i1 + 2);
    const float t = clampedU - static_cast<float>(i1);
    const float t2 = t * t;
    const float t3 = t2 * t;

    const float p0 = h[static_cast<std::size_t>(i0)];
    const float p1 = h[static_cast<std::size_t>(i1)];
    const float p2 = h[static_cast<std::size_t>(i2)];
    const float p3 = h[static_cast<std::size_t>(i3)];

    const float val =
        0.5f * ((2.0f * p1) + (-p0 + p2) * t +
                (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t2 +
                (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t3);
    return std::max(0.0f, val);
}

[[nodiscard]] float sampleMicroPillowOffset(float xLocal,
                                            float baseH,
                                            std::uint32_t seed) noexcept
{
    const float p = static_cast<float>(seed & 0xFFFFU) * 0.000383495f;
    const float n = 0.50f * std::sin(xLocal * 0.136f + p) +
                    0.30f * std::cos(xLocal * 0.251f - p * 1.37f) +
                    0.18f * std::sin(xLocal * 0.418f + p * 2.11f) +
                    0.09f * std::cos(xLocal * 0.655f - p * 0.73f);
    const float env = smoothstep01((baseH - 0.75f) / 3.2f);
    const float amp = (0.55f + 0.085f * std::min(baseH, 12.0f)) * env;
    return n * amp;
}

void buildMergedSpans(const std::vector<Range> &rawSpans,
                      std::vector<Range> &outMerged)
{
    outMerged.clear();
    outMerged.reserve(rawSpans.size());
    for (const Range &span : rawSpans)
    {
        if (span.end <= span.begin)
            continue;
        if (!outMerged.empty() &&
            span.begin <= outMerged.back().end + 0.05f)
        {
            outMerged.back().end =
                std::max(outMerged.back().end, span.end);
        }
        else
        {
            outMerged.push_back(span);
        }
    }
}

[[nodiscard]] float lookupHeightLimitAtX(
    float x,
    float mBegin,
    float mEnd,
    const std::vector<Range> &subSpans,
    const std::vector<float> &subHeights) noexcept
{
    if (subHeights.empty())
        return 1.0e6f;

    float queryX = x;
    if (queryX < mBegin)
        queryX = mBegin + 0.01f;
    else if (queryX >= mEnd)
        queryX = mEnd - 0.01f;

    float maxHeight = 0.0f;
    for (std::size_t k = 0; k < subSpans.size(); ++k)
    {
        const Range &sub = subSpans[k];
        if (queryX >= sub.begin && queryX < sub.end)
        {
            const float lim =
                k < subHeights.size() ? subHeights[k] : 1.0e6f;
            maxHeight = std::max(maxHeight, lim);
        }
    }
    return maxHeight;
}
}  // namespace

void buildBottomSnowContours(const DreamySandBand &band,
                             std::vector<SnowDriftContourSpan> &outSpans)
{
    outSpans.clear();
    if (band.isEmpty || band.gridWidth == 0U || band.gridHeight == 0U ||
        band.cells.size() <
            static_cast<std::size_t>(band.gridWidth) * band.gridHeight)
    {
        return;
    }

    const auto &heights = buildSmoothedColumnHeights(
        band.cells, band.gridWidth, band.gridHeight, band.cellDip);
    const float maxHDip = *std::max_element(heights.begin(), heights.end());
    if (maxHDip < 0.25f)
        return;

    const float baseY =
        band.originY + static_cast<float>(band.gridHeight) * band.cellDip;
    const float totalWidth =
        static_cast<float>(band.gridWidth) * band.cellDip;
    constexpr std::uint32_t kBottomSeed = 0x59554B49U;
    constexpr float kStep = 1.8f;

    const auto evalHeightAtX = [&](float x) noexcept -> float {
        const float u = std::clamp(
            x / band.cellDip - 0.5f, 0.0f, static_cast<float>(band.gridWidth - 1U));
        const float baseH = sampleCatmullRomHeight(heights, u);
        return std::max(0.0f,
                        baseH + sampleMicroPillowOffset(x, baseH, kBottomSeed));
    };

    const int numSteps =
        std::max(1, static_cast<int>(std::ceil(totalWidth / kStep)));
    bool inRun = false;
    float runStart = 0.0f;
    SnowDriftContourSpan currentSpan;

    for (int s = 0; s <= numSteps; ++s)
    {
        const float x = (s == numSteps)
                            ? totalWidth
                            : std::min(totalWidth, static_cast<float>(s) * kStep);
        const float h = evalHeightAtX(x);
        const bool active = (h >= 0.22f);

        if (active)
        {
            if (!inRun)
            {
                inRun = true;
                runStart = x;
                currentSpan.upperCurve.clear();
                currentSpan.lowerBase.clear();
                currentSpan.upperCurve.push_back({x, baseY + 0.35f});
            }
            currentSpan.upperCurve.push_back({x, baseY - h});
        }
        else if (inRun)
        {
            inRun = false;
            currentSpan.upperCurve.push_back({x, baseY + 0.35f});
            if (currentSpan.upperCurve.size() >= 3U && (x - runStart) >= 3.0f)
            {
                currentSpan.lowerBase = {{x, baseY + 0.35f},
                                         {runStart, baseY + 0.35f}};
                outSpans.push_back(std::move(currentSpan));
            }
            currentSpan = {};
        }
    }

    if (inRun)
    {
        currentSpan.upperCurve.push_back({totalWidth, baseY + 0.35f});
        if (currentSpan.upperCurve.size() >= 3U &&
            (totalWidth - runStart) >= 3.0f)
        {
            currentSpan.lowerBase = {{totalWidth, baseY + 0.35f},
                                     {runStart, baseY + 0.35f}};
            outSpans.push_back(std::move(currentSpan));
        }
    }
}

void buildRoofSnowContours(const DreamyRoofPile &pile,
                           std::vector<SnowDriftContourSpan> &outSpans)
{
    outSpans.clear();
    if (pile.gridWidth == 0U || pile.gridHeight == 0U ||
        pile.visibleSpans.empty() ||
        pile.cells.size() <
            static_cast<std::size_t>(pile.gridWidth) * pile.gridHeight)
    {
        return;
    }

    const auto &heights = buildSmoothedColumnHeights(
        pile.cells, pile.gridWidth, pile.gridHeight, pile.cellDip);
    const float maxHDip = *std::max_element(heights.begin(), heights.end());
    if (maxHDip < 0.25f)
        return;

    std::vector<Range> mergedSpans;
    buildMergedSpans(pile.visibleSpans, mergedSpans);
    if (mergedSpans.empty())
        return;

    const float pileWidth =
        static_cast<float>(pile.gridWidth) * pile.cellDip;
    const float pileRight = pile.leftDip + pileWidth;
    const std::uint32_t seed = mixHash32(
        static_cast<std::uint32_t>(pile.windowId.value ^
                                   (pile.windowId.value >> 32U)));
    constexpr float kStep = 1.6f;

    for (const Range &m : mergedSpans)
    {
        const float mBegin = m.begin;
        const float mEnd = m.end;
        const bool hugLeft = (mBegin <= pile.leftDip + 0.6f);
        const bool hugRight = (mEnd >= pileRight - 0.6f);

        const float extBegin = hugLeft ? (mBegin - 5.5f) : mBegin;
        const float extEnd = hugRight ? (mEnd + 5.5f) : mEnd;
        const float extSpanW = extEnd - extBegin;
        if (extSpanW < 3.0f)
            continue;

        const auto cornerDrop = [&](float x) noexcept -> float {
            if (hugLeft && x < pile.leftDip)
            {
                const float dx = std::min(5.5f, pile.leftDip - x);
                return 9.0f - std::sqrt(std::max(0.0f, 81.0f - dx * dx));
            }
            if (hugRight && x > pileRight)
            {
                const float dx = std::min(5.5f, x - pileRight);
                return 9.0f - std::sqrt(std::max(0.0f, 81.0f - dx * dx));
            }
            return 0.35f;
        };

        const auto evalHeightAtX = [&](float x) noexcept -> float {
            const float u = std::clamp(
                (x - pile.leftDip) / pile.cellDip - 0.5f,
                0.0f,
                static_cast<float>(pile.gridWidth - 1U));
            const float baseH = sampleCatmullRomHeight(heights, u);
            const float edgeDist = std::min(x - extBegin, extEnd - x);
            const float edgeTaper = smoothstep01(edgeDist / 13.0f);
            float h = std::max(
                0.0f,
                (baseH + sampleMicroPillowOffset(x - pile.leftDip, baseH, seed)) *
                    edgeTaper);
            const float maxH = lookupHeightLimitAtX(
                x, mBegin, mEnd, pile.visibleSpans, pile.visibleSpanHeights);
            return std::min(h, maxH);
        };

        const auto finalizeRun = [&](float runStart,
                                     float runEnd,
                                     SnowDriftContourSpan &span) {
            if (span.upperCurve.size() < 3U || (runEnd - runStart) < 3.0f)
                return;
            span.lowerBase.clear();
            span.lowerBase.push_back({runEnd, pile.baseYDip + cornerDrop(runEnd)});
            if (hugRight && runEnd > pileRight && runStart < pileRight)
            {
                for (float bx = runEnd - 1.5f; bx > pileRight; bx -= 1.5f)
                {
                    span.lowerBase.push_back(
                        {bx, pile.baseYDip + cornerDrop(bx)});
                }
                span.lowerBase.push_back(
                    {pileRight, pile.baseYDip + cornerDrop(pileRight)});
            }
            if (hugLeft && runStart < pile.leftDip && runEnd > pile.leftDip)
            {
                span.lowerBase.push_back(
                    {pile.leftDip, pile.baseYDip + cornerDrop(pile.leftDip)});
                for (float bx = pile.leftDip - 1.5f; bx > runStart; bx -= 1.5f)
                {
                    span.lowerBase.push_back(
                        {bx, pile.baseYDip + cornerDrop(bx)});
                }
            }
            span.lowerBase.push_back(
                {runStart, pile.baseYDip + cornerDrop(runStart)});
            outSpans.push_back(std::move(span));
        };

        const int numSteps =
            std::max(1, static_cast<int>(std::ceil(extSpanW / kStep)));
        bool inRun = false;
        float runStart = extBegin;
        SnowDriftContourSpan currentSpan;

        for (int s = 0; s <= numSteps; ++s)
        {
            const float x = (s == numSteps)
                                ? extEnd
                                : std::min(extEnd, extBegin +
                                                       static_cast<float>(s) *
                                                           kStep);
            const float h = evalHeightAtX(x);
            const bool active = (h >= 0.18f);

            if (active)
            {
                if (!inRun)
                {
                    inRun = true;
                    runStart = x;
                    currentSpan.upperCurve.clear();
                    currentSpan.lowerBase.clear();
                    currentSpan.upperCurve.push_back(
                        {x, pile.baseYDip + cornerDrop(x)});
                }
                currentSpan.upperCurve.push_back({x, pile.baseYDip - h});
            }
            else if (inRun)
            {
                inRun = false;
                currentSpan.upperCurve.push_back(
                    {x, pile.baseYDip + cornerDrop(x)});
                finalizeRun(runStart, x, currentSpan);
                currentSpan = {};
            }
        }

        if (inRun)
        {
            currentSpan.upperCurve.push_back(
                {extEnd, pile.baseYDip + cornerDrop(extEnd)});
            finalizeRun(runStart, extEnd, currentSpan);
        }
    }
}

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
    if (maxHDip < 0.25f)
        return true;

    const auto activeTopRow = static_cast<std::uint32_t>(std::max(
        0, static_cast<int>(std::floor(static_cast<float>(bmpH) - maxHDip - 4.0f))));
    const auto spec = getDreamyPaletteSpec(palette);
    constexpr std::uint32_t kBottomSeed = 0x59554B49U;

    for (std::uint32_t px = 0; px < bmpW; ++px)
    {
        const float u = std::clamp(
            (static_cast<float>(px) + 0.5f) * 0.5f - 0.5f,
            0.0f,
            static_cast<float>(band.gridWidth - 1U));
        const float baseH = sampleCatmullRomHeight(heights, u);
        const float hDip = std::max(
            0.0f,
            baseH + sampleMicroPillowOffset(
                        static_cast<float>(px) + 0.5f, baseH, kBottomSeed));
        if (hDip < 0.25f)
            continue;

        const float surfPy = static_cast<float>(bmpH) - hDip;
        const auto pyStart = static_cast<std::uint32_t>(
            std::max(static_cast<int>(activeTopRow),
                     static_cast<int>(std::floor(surfPy - 1.0f))));

        for (std::uint32_t py = pyStart; py < bmpH; ++py)
        {
            const float pyCenter = static_cast<float>(py) + 0.5f;
            const float depth    = pyCenter - surfPy;
            if (depth < -0.5f)
                continue;

            const float topCov   = smoothstep01((depth + 0.5f) / 1.0f);
            const float ridgeMix = 1.0f - smoothstep01(depth / 1.8f);
            const float relDepth =
                std::clamp(depth / std::max(hDip, 4.0f), 0.0f, 1.0f);
            const float bodyShade =
                relDepth * (0.20f + 0.80f * std::sqrt(relDepth));

            float r = spec.sandBase.r +
                      (spec.sandShadow.r - spec.sandBase.r) * bodyShade;
            float g = spec.sandBase.g +
                      (spec.sandShadow.g - spec.sandBase.g) * bodyShade;
            float b = spec.sandBase.b +
                      (spec.sandShadow.b - spec.sandBase.b) * bodyShade;

            const float whiteBoost = ridgeMix * 0.82f;
            r = r + (1.0f - r) * whiteBoost;
            g = g + (1.0f - g) * whiteBoost;
            b = b + (1.0f - b) * whiteBoost;

            const float alpha = topCov * 0.96f;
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
    if (maxHDip < 0.25f)
        return true;

    const auto activeTopRow = static_cast<std::uint32_t>(std::max(
        0, static_cast<int>(std::floor(static_cast<float>(bmpH) - maxHDip - 4.0f))));
    const auto spec = getDreamyPaletteSpec(palette);
    const std::uint32_t seed = mixHash32(
        static_cast<std::uint32_t>(pile.windowId.value ^
                                   (pile.windowId.value >> 32U)));

    std::vector<Range> mergedSpans;
    buildMergedSpans(pile.visibleSpans, mergedSpans);
    if (mergedSpans.empty())
        return true;

    for (std::uint32_t px = 0; px < bmpW; ++px)
    {
        const float xDip      = pile.leftDip + (static_cast<float>(px) + 0.5f);
        float       spanEdgeD = 0.0f;
        for (const Range &span : mergedSpans)
        {
            if (xDip >= span.begin && xDip < span.end)
            {
                spanEdgeD =
                    std::max(spanEdgeD, std::min(xDip - span.begin, span.end - xDip));
            }
        }
        if (spanEdgeD <= 0.0f)
            continue;

        float maxHeightDip = 1.0e6f;
        if (!pile.visibleSpanHeights.empty())
        {
            maxHeightDip = 0.0f;
            for (std::size_t k = 0; k < pile.visibleSpans.size(); ++k)
            {
                const Range &sub = pile.visibleSpans[k];
                if (xDip >= sub.begin && xDip < sub.end)
                {
                    const float lim = k < pile.visibleSpanHeights.size()
                                          ? pile.visibleSpanHeights[k]
                                          : 1.0e6f;
                    maxHeightDip = std::max(maxHeightDip, lim);
                }
            }
            if (maxHeightDip <= 0.25f)
                continue;
        }

        const float u = std::clamp(
            (static_cast<float>(px) + 0.5f) * 0.5f - 0.5f,
            0.0f,
            static_cast<float>(pile.gridWidth - 1U));
        const float baseH = sampleCatmullRomHeight(heights, u);
        const float edgeTaper = smoothstep01(spanEdgeD / 13.0f);
        const float tipAlpha  = smoothstep01(spanEdgeD / 6.0f);
        const float hDip =
            std::max(0.0f,
                     (baseH + sampleMicroPillowOffset(
                                  static_cast<float>(px) + 0.5f, baseH, seed)) *
                         edgeTaper);
        if (hDip < 0.25f || tipAlpha <= 0.02f)
            continue;

        const float surfPy = static_cast<float>(bmpH) - hDip;
        const auto pyStart = static_cast<std::uint32_t>(
            std::max(static_cast<int>(activeTopRow),
                     static_cast<int>(std::floor(surfPy - 1.0f))));

        for (std::uint32_t py = pyStart; py < bmpH; ++py)
        {
            const float pyCenter     = static_cast<float>(py) + 0.5f;
            const float distFromBase = static_cast<float>(bmpH) - pyCenter;
            if (distFromBase >= maxHeightDip)
                continue;
            const float ceilingClip =
                smoothstep01((maxHeightDip - distFromBase) / 1.0f);
            const float depth = pyCenter - surfPy;
            if (depth < -0.5f)
                continue;

            const float topCov   = smoothstep01((depth + 0.5f) / 1.0f);
            const float ridgeMix = 1.0f - smoothstep01(depth / 1.8f);
            const float relDepth =
                std::clamp(depth / std::max(hDip, 3.5f), 0.0f, 1.0f);
            const float bodyShade =
                relDepth * (0.20f + 0.80f * std::sqrt(relDepth));

            float r = spec.sandBase.r +
                      (spec.sandShadow.r - spec.sandBase.r) * bodyShade;
            float g = spec.sandBase.g +
                      (spec.sandShadow.g - spec.sandBase.g) * bodyShade;
            float b = spec.sandBase.b +
                      (spec.sandShadow.b - spec.sandBase.b) * bodyShade;

            const float whiteBoost = ridgeMix * 0.82f;
            r = r + (1.0f - r) * whiteBoost;
            g = g + (1.0f - g) * whiteBoost;
            b = b + (1.0f - b) * whiteBoost;

            const float alpha = topCov * tipAlpha * ceilingClip * 0.96f;
            if (alpha <= 0.008f)
                continue;

            outPixels[static_cast<std::size_t>(py) * bmpW + px] =
                packPixel(order, r, g, b, alpha);
        }
    }
    return true;
}

}  // namespace yuki
