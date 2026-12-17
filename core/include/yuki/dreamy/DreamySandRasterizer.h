#pragma once

#include "yuki/dreamy/DreamyPaletteSpec.h"
#include "yuki/dreamy/DreamySnowEngine.h"

#include <cstdint>
#include <vector>

namespace yuki
{

struct SnowDriftContourSpan
{
    std::vector<Vec2> upperCurve;
    std::vector<Vec2> lowerBase;
};

void buildBottomSnowContours(const DreamySandBand              &band,
                             std::vector<SnowDriftContourSpan> &outSpans);

void buildRoofSnowContours(const DreamyRoofPile              &pile,
                           std::vector<SnowDriftContourSpan> &outSpans);

enum class PixelChannelOrder : std::uint8_t
{
    bgraPremultiplied = 0,
    rgbaPremultiplied = 1,
};

[[nodiscard]] bool rasterizeBottomSandBand(
    const DreamySandBand      &band,
    DreamyPalette              palette,
    std::vector<std::uint32_t> &outPixels,
    std::uint32_t              &outWidth,
    std::uint32_t              &outHeight,
    PixelChannelOrder          order = PixelChannelOrder::bgraPremultiplied);

[[nodiscard]] bool rasterizeRoofSnowPile(
    const DreamyRoofPile      &pile,
    DreamyPalette              palette,
    std::vector<std::uint32_t> &outPixels,
    std::uint32_t              &outWidth,
    std::uint32_t              &outHeight,
    PixelChannelOrder          order = PixelChannelOrder::bgraPremultiplied);

}  // namespace yuki
