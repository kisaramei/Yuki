#pragma once

#include <cstdint>

namespace yuki
{

struct SnowConfig
{
    std::uint32_t flakeCount               = 1000;
    float         fallSpeedScale           = 1.0f;
    float         windStrength             = 0.0f;
    bool          pointerInteractionEnabled = false;

    friend constexpr bool operator==(const SnowConfig &,
                                     const SnowConfig &) = default;
};

inline constexpr std::uint32_t kMinimumFlakeCount = 0;
inline constexpr std::uint32_t kMaximumFlakeCount = 5000;
inline constexpr float         kMinimumFallSpeedScale = 0.1f;
inline constexpr float         kMaximumFallSpeedScale = 3.0f;
inline constexpr float         kMinimumWindStrength = -2.0f;
inline constexpr float         kMaximumWindStrength = 2.0f;

[[nodiscard]] SnowConfig normalizeSnowConfig(SnowConfig config) noexcept;
[[nodiscard]] bool isValidSnowConfig(const SnowConfig &config) noexcept;

}  // namespace yuki
