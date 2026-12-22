#include "yuki/dreamy/DreamySnowConfig.h"

#include <algorithm>
#include <cmath>

namespace yuki
{

DreamySnowConfig normalizeDreamySnowConfig(DreamySnowConfig config) noexcept
{
    switch (config.palette)
    {
    case DreamyPalette::twilightSnowscape:
    case DreamyPalette::sakuraBlossom:
        break;
    default:
        config.palette = DreamyPalette::twilightSnowscape;
        break;
    }

    switch (config.backdropMode)
    {
    case DreamyBackdropMode::autoDetect:
    case DreamyBackdropMode::darkBackdrop:
    case DreamyBackdropMode::lightBackdrop:
        break;
    default:
        config.backdropMode = DreamyBackdropMode::autoDetect;
        break;
    }

    if (!std::isfinite(config.densityScale))
        config.densityScale = 1.0f;
    config.densityScale = std::clamp(config.densityScale, 0.0f, 2.5f);

    if (!std::isfinite(config.fallSpeedScale))
        config.fallSpeedScale = 1.0f;
    config.fallSpeedScale = std::clamp(config.fallSpeedScale, 0.25f, 2.5f);

    if (!std::isfinite(config.windStrength))
        config.windStrength = 0.0f;
    config.windStrength = std::clamp(config.windStrength, -2.0f, 2.0f);

    if (!std::isfinite(config.maxPileHeightDip))
        config.maxPileHeightDip = 20.0f;
    config.maxPileHeightDip = std::clamp(config.maxPileHeightDip, 8.0f, 56.0f);

    config.crystalCount = std::min(config.crystalCount, 45U);

    return config;
}

}  // namespace yuki
