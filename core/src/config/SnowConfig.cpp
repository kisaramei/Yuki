#include "yuki/config/SnowConfig.h"

#include <algorithm>
#include <cmath>

namespace yuki
{

SnowConfig normalizeSnowConfig(SnowConfig config) noexcept
{
    config.flakeCount =
        std::clamp(config.flakeCount, kMinimumFlakeCount, kMaximumFlakeCount);

    if (!std::isfinite(config.fallSpeedScale))
        config.fallSpeedScale = SnowConfig{}.fallSpeedScale;
    config.fallSpeedScale = std::clamp(config.fallSpeedScale,
                                       kMinimumFallSpeedScale,
                                       kMaximumFallSpeedScale);

    if (!std::isfinite(config.windStrength))
        config.windStrength = SnowConfig{}.windStrength;
    config.windStrength = std::clamp(config.windStrength,
                                     kMinimumWindStrength,
                                     kMaximumWindStrength);
    return config;
}

bool isValidSnowConfig(const SnowConfig &config) noexcept
{
    return config.flakeCount <= kMaximumFlakeCount &&
           std::isfinite(config.fallSpeedScale) &&
           config.fallSpeedScale >= kMinimumFallSpeedScale &&
           config.fallSpeedScale <= kMaximumFallSpeedScale &&
           std::isfinite(config.windStrength) &&
           config.windStrength >= kMinimumWindStrength &&
           config.windStrength <= kMaximumWindStrength;
}

}  // namespace yuki
