#pragma once

#include "WindowUtils.h"
#include "yuki/scene/SceneTypes.h"

#include <windows.h>

#include <cstdint>
#include <vector>

namespace yuki::windows
{
// Temporary M2 bridge for the single-overlay MVP. It intentionally preserves
// the legacy coordinate contract: particle/display extents are 0..virtual
// width/height while obstacle and pointer positions remain desktop-global.
class LegacySceneAdapter
{
  public:
    DesktopSnapshot BuildSnapshot(int                          screenWidth,
                                  int                          screenHeight,
                                  const std::vector<Obstacle> &obstacles,
                                  POINT                        pointerPosition,
                                  bool                         pointerValid,
                                  std::int64_t timestampNanoseconds);

    [[nodiscard]] static constexpr DisplayId syntheticDisplayId() noexcept
    {
        return DisplayId{1};
    }

  private:
    std::uint64_t revision_ = 0;
};
}  // namespace yuki::windows
