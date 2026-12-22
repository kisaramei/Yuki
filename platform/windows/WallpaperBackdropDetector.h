#pragma once

#include <cstddef>
#include <cstdint>

namespace yuki::windows
{

constexpr float kLightBackdropLuminanceThreshold = 0.58f;

struct WallpaperBackdropSample
{
    float luminance     = 0.0f;
    bool  isLight       = false;
    bool  fromImageFile = false;
};

[[nodiscard]] float ComputeBgraLuminance(const std::uint8_t *bgraPixels,
                                         std::size_t         pixelCount) noexcept;
[[nodiscard]] bool  IsLightBackdropLuminance(float luminance) noexcept;
[[nodiscard]] WallpaperBackdropSample DetectDesktopWallpaperBackdrop() noexcept;

}  // namespace yuki::windows
