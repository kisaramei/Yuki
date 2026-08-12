#include "LegacySceneAdapter.h"

namespace yuki::windows
{
DesktopSnapshot LegacySceneAdapter::BuildSnapshot(
    int                          screenWidth,
    int                          screenHeight,
    const std::vector<Obstacle> &obstacles,
    POINT                        pointerPosition,
    bool                         pointerValid,
    std::int64_t                 timestampNanoseconds)
{
    DesktopSnapshot snapshot;
    snapshot.revision             = ++revision_;
    snapshot.timestampNanoseconds = timestampNanoseconds;
    snapshot.displays.push_back(
        {syntheticDisplayId(),
         {static_cast<SceneUnit>(screenWidth),
          static_cast<SceneUnit>(screenHeight)}});

    snapshot.carriers.reserve(obstacles.size());
    std::uint64_t carrierValue = 1;
    for (const Obstacle &obstacle : obstacles)
    {
        const RECT &rect = obstacle.rect;
        if (rect.right <= rect.left || rect.bottom <= rect.top)
            continue;

        // Deliberately do not subtract SM_X/YVIRTUALSCREEN here. M2 keeps the
        // MVP's global obstacle coordinates alongside 0-based particle space;
        // per-display transforms are introduced in M3.
        snapshot.carriers.push_back(
            {CarrierId{carrierValue++},
             syntheticDisplayId(),
             {static_cast<SceneUnit>(rect.left),
              static_cast<SceneUnit>(rect.top),
              static_cast<SceneUnit>(rect.right),
              static_cast<SceneUnit>(rect.bottom)},
             obstacle.canAccumulate});
    }

    if (pointerValid)
    {
        snapshot.pointer.valid = true;
        snapshot.pointer.displayId = syntheticDisplayId();
        // Pointer coordinates remain desktop-global for legacy parity.
        snapshot.pointer.position = {
            static_cast<SceneUnit>(pointerPosition.x),
            static_cast<SceneUnit>(pointerPosition.y)};
    }
    return snapshot;
}
}  // namespace yuki::windows
