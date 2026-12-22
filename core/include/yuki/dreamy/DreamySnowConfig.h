#pragma once

#include <cstdint>

namespace yuki
{

enum class DreamyPalette : std::uint8_t
{
    twilightSnowscape = 0, // 暮色漫雪 · 写实冬夜羽晶 (默认)
    sakuraBlossom     = 1, // 春樱吹雪 · 染井吉野落樱
};

enum class DreamyBackdropMode : std::uint8_t
{
    autoDetect    = 0,
    darkBackdrop  = 1,
    lightBackdrop = 2,
};

[[nodiscard]] constexpr bool resolveLightBackdrop(
    DreamyBackdropMode mode,
    bool               detectedLightBackdrop) noexcept
{
    switch (mode)
    {
    case DreamyBackdropMode::lightBackdrop:
        return true;
    case DreamyBackdropMode::darkBackdrop:
        return false;
    case DreamyBackdropMode::autoDetect:
    default:
        return detectedLightBackdrop;
    }
}

struct DreamySnowConfig
{
    DreamyPalette      palette                   = DreamyPalette::twilightSnowscape;
    DreamyBackdropMode backdropMode              = DreamyBackdropMode::autoDetect;
    float              densityScale              = 1.0f;  // 0.0 .. 2.5
    float         fallSpeedScale            = 1.0f;  // 0.25 .. 2.5
    float         windStrength              = 0.0f;  // -2.0 .. 2.0
    float         maxPileHeightDip          = 20.0f; // 8.0 .. 56.0 DIP comfortable cap
    std::uint32_t crystalCount              = 8U;    // 5..10 hero crystals sweet spot (0..45)
    bool          accumulationEnabled       = true;
    bool          bottomMeltEnabled         = true;
    bool          pointerInteractionEnabled = true;
    bool          snowInFrontOfWindows      = true;

    friend constexpr bool operator==(const DreamySnowConfig &,
                                     const DreamySnowConfig &) = default;
};

[[nodiscard]] DreamySnowConfig
normalizeDreamySnowConfig(DreamySnowConfig config) noexcept;

}  // namespace yuki
