#pragma once

#include "yuki/scene/SceneTypes.h"

namespace yuki
{

class SceneTracker
{
  public:
    // The return value may be ignored when a caller only needs to advance or
    // invalidate pointer history.
    TrackedScene reconcile(const DesktopSnapshot &snapshot);
    void reset() noexcept;

  private:
    bool         hasPointerHistory_ = false;
    Vec2         previousPointer_;
    std::int64_t previousPointerTimestampNanoseconds_ = 0;
};

}  // namespace yuki
