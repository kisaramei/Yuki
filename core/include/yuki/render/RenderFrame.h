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
    Size                         pixelSize;
    Vec2                         devicePixelsPerLogicalUnit{1.0f, 1.0f};
    std::uint64_t                simulationTick = 0;
    bool                         showDisplayDebugOverlay = false;
    std::vector<ParticleInstance> particles;
};

}  // namespace yuki
