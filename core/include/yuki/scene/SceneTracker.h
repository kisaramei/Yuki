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
    // A movement sample remains pending across render frames that execute no
    // fixed step. Call this once after one or more fixed steps have observed
    // the latest reconciled scene; all steps in that batch share the sample.
    void consumePointerMovement() noexcept;
    void reset() noexcept;

  private:
    bool         hasPointerHistory_ = false;
    DisplayId    previousPointerDisplayId_;
    Vec2         previousPointer_;
    std::int64_t previousPointerTimestampNanoseconds_ = 0;
    bool         hasPendingPointerMovement_ = false;
    PointerState pendingPointerMovement_;
};

}  // namespace yuki
