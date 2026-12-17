#pragma once

#include "yuki/dreamy/DreamySnowConfig.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace yuki
{

struct RgbaColor
{
    float r = 1.0f;
    float g = 1.0f;
    float b = 1.0f;
    float a = 1.0f;
};

struct DreamyPaletteSpec
{
    std::array<RgbaColor, 4> crystalGlow;
    std::array<RgbaColor, 2> fluffGlow;
    std::array<RgbaColor, 4> bokehOrb;
    RgbaColor                sandBase;
    RgbaColor                sandShadow;
    RgbaColor                sandSparkle;
    RgbaColor                sandHalo;
    RgbaColor                snowDriftTop;
    RgbaColor                snowDriftBottom;
    RgbaColor                snowDriftCrest;
};

[[nodiscard]] constexpr DreamyPaletteSpec getDreamyPaletteSpec(
    DreamyPalette palette) noexcept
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
            {0.935f, 0.970f, 0.995f, 0.96f},
            {0.759f, 0.867f, 0.961f, 0.96f},
            {0.975f, 0.990f, 1.000f, 0.88f},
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
            {0.960f, 0.965f, 0.975f, 0.96f},
            {0.834f, 0.859f, 0.923f, 0.96f},
            {0.975f, 0.990f, 1.000f, 0.88f},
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
            {0.940f, 0.965f, 0.995f, 0.96f},
            {0.780f, 0.863f, 0.957f, 0.96f},
            {0.975f, 0.990f, 1.000f, 0.88f},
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
            {0.920f, 0.955f, 0.990f, 0.96f},
            {0.775f, 0.838f, 0.936f, 0.96f},
            {0.975f, 0.990f, 1.000f, 0.88f},
        };
    }
}

[[nodiscard]] inline std::uint32_t packPremultipliedBgra(float r,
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

[[nodiscard]] inline std::uint32_t packPremultipliedRgba(float r,
                                                         float g,
                                                         float b,
                                                         float a) noexcept
{
    const float ca = std::clamp(a, 0.0f, 1.0f);
    const auto  pr = static_cast<std::uint32_t>(
        std::lround(std::clamp(r, 0.0f, 1.0f) * ca * 255.0f));
    const auto pg = static_cast<std::uint32_t>(
        std::lround(std::clamp(g, 0.0f, 1.0f) * ca * 255.0f));
    const auto pb = static_cast<std::uint32_t>(
        std::lround(std::clamp(b, 0.0f, 1.0f) * ca * 255.0f));
    const auto pa = static_cast<std::uint32_t>(std::lround(ca * 255.0f));
    return pr | (pg << 8U) | (pb << 16U) | (pa << 24U);
}

}  // namespace yuki
