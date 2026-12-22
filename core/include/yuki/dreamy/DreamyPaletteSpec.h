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

struct DreamySnowDriftStyle
{
    RgbaColor top;
    RgbaColor bottom;
    RgbaColor crest;
    RgbaColor shadow;
};

[[nodiscard]] constexpr DreamySnowDriftStyle getDreamySnowDriftStyle(
    DreamyPalette palette,
    bool          lightBackdrop) noexcept
{
    if (palette == DreamyPalette::sakuraBlossom)
    {
        if (lightBackdrop)
        {
            return {
                {1.000f, 0.918f, 0.949f, 0.97f},
                {0.910f, 0.686f, 0.780f, 0.96f},
                {1.000f, 0.984f, 0.992f, 0.94f},
                {0.680f, 0.350f, 0.490f, 0.24f},
            };
        }
        return {
            {1.000f, 0.945f, 0.965f, 0.96f},
            {0.933f, 0.776f, 0.839f, 0.95f},
            {1.000f, 0.984f, 0.992f, 0.92f},
            {0.680f, 0.350f, 0.490f, 0.14f},
        };
    }

    if (lightBackdrop)
    {
        return {
            {0.910f, 0.953f, 1.000f, 0.98f},
            {0.604f, 0.729f, 0.878f, 0.97f},
            {1.000f, 1.000f, 1.000f, 0.96f},
            {0.188f, 0.298f, 0.478f, 0.34f},
        };
    }
    return {
        {0.949f, 0.973f, 1.000f, 0.97f},
        {0.714f, 0.800f, 0.910f, 0.96f},
        {1.000f, 1.000f, 1.000f, 0.94f},
        {0.243f, 0.353f, 0.525f, 0.24f},
    };
}

[[nodiscard]] constexpr DreamyPaletteSpec getDreamyPaletteSpec(
    DreamyPalette palette) noexcept
{
    switch (palette)
    {
    case DreamyPalette::sakuraBlossom:
        return {
            {{{1.00f, 0.78f, 0.86f, 1.0f},
              {1.00f, 0.88f, 0.93f, 1.0f},
              {0.96f, 0.65f, 0.78f, 1.0f},
              {1.00f, 0.94f, 0.97f, 1.0f}}},
            {{{1.00f, 0.88f, 0.93f, 1.0f}, {0.98f, 0.76f, 0.86f, 1.0f}}},
            {{{1.000f, 0.780f, 0.855f, 1.0f},
              {0.980f, 0.840f, 0.902f, 1.0f},
              {1.000f, 0.910f, 0.945f, 1.0f},
              {0.950f, 0.710f, 0.820f, 1.0f}}},
            {1.000f, 0.945f, 0.965f, 0.96f},
            {0.925f, 0.765f, 0.831f, 0.93f},
            {1.000f, 0.984f, 0.992f, 0.98f},
            {1.000f, 0.760f, 0.855f, 0.32f},
            {1.000f, 0.945f, 0.965f, 0.96f},
            {0.933f, 0.776f, 0.839f, 0.95f},
            {1.000f, 0.984f, 0.992f, 0.92f},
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
