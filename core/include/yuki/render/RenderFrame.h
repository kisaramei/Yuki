#pragma once

#include "yuki/scene/SceneTypes.h"

#include <cstdint>
#include <vector>

namespace yuki
{

struct ParticleInstance
{
    Vec2          center;
    float         radius        = 0.0f;
    float         opacity       = 0.0f;
    std::uint32_t visualVariant = 0;
};

struct RenderFrame
{
    DisplayId                    displayId;
    Size                         logicalSize;
    std::uint64_t                simulationTick = 0;
    std::vector<ParticleInstance> particles;
};

}  // namespace yuki
