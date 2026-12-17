#pragma once

#include <cstdint>

namespace yuki
{

enum class DreamyPalette : std::uint8_t
{
    twilightSnowscape = 0, // 暮色漫雪 + A款珠光羽晶 (新默认)
    y2kDreamy         = 1, // 冰蓝粉紫千禧梦幻 (保留)
    pureIce           = 2, // 清透纯冰蓝白 (保留)
    warmGlow          = 3, // 冬日暖金柔光 (保留)
};

struct DreamySnowConfig
{
    DreamyPalette palette                   = DreamyPalette::twilightSnowscape;
    float         densityScale              = 1.0f;  // 0.0 .. 2.5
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
