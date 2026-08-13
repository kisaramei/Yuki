#pragma once

#include "WindowUtils.h"
#include "DisplayRegistry.h"
#include "yuki/scene/SceneTypes.h"

#include <windows.h>

#include <cstdint>
#include <vector>

namespace yuki::windows
{
// Converts Win32 desktop-pixel observations into the display-local DIP scene
// contract consumed by core. A desktop obstacle is split at monitor seams.
class LegacySceneAdapter
{
  public:
    DesktopSnapshot BuildSnapshot(const DisplayRegistry       &displays,
                                  const std::vector<Obstacle> &obstacles,
                                  POINT                        pointerPosition,
                                  bool                         pointerValid,
                                  std::int64_t timestampNanoseconds);

  private:
    std::uint64_t revision_ = 0;
};
}  // namespace yuki::windows
