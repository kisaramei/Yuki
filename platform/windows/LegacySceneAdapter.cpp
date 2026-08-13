#include "LegacySceneAdapter.h"

namespace yuki::windows
{
DesktopSnapshot LegacySceneAdapter::BuildSnapshot(
    const DisplayRegistry       &displays,
    const std::vector<Obstacle> &obstacles,
    POINT                        pointerPosition,
    bool                         pointerValid,
    std::int64_t                 timestampNanoseconds)
{
    DesktopSnapshot snapshot;
    snapshot.revision             = ++revision_;
    snapshot.timestampNanoseconds = timestampNanoseconds;
    snapshot.displays           = displays.snapshots();
    snapshot.displayTransitions = displays.transitions();

    snapshot.carriers.reserve(obstacles.size() * snapshot.displays.size());
    std::uint64_t carrierValue = 1;
    for (const Obstacle &obstacle : obstacles)
    {
        const RECT &rect = obstacle.rect;
        if (rect.right <= rect.left || rect.bottom <= rect.top)
            continue;

        for (const NativeDisplayRecord &display : displays.records())
        {
            RECT overlap = {};
            if (!IntersectRect(&overlap, &display.monitorRect, &rect) ||
                overlap.right <= overlap.left || overlap.bottom <= overlap.top)
                continue;
            // M3 represents a desktop obstacle as one clipped carrier per
            // display. M4 will add edge provenance so clipped monitor seams
            // can be distinguished from real window edges.
            const Rect local = DesktopRectToLocal(display, overlap);
            snapshot.carriers.push_back({CarrierId{carrierValue++},
                                         display.id,
                                         local,
                                         obstacle.canAccumulate});
        }
    }

    if (pointerValid)
    {
        const std::optional<DisplayLocalPoint> local =
            displays.locateDesktopPoint(pointerPosition);
        if (local)
        {
            snapshot.pointer.valid     = true;
            snapshot.pointer.displayId = local->displayId;
            snapshot.pointer.position  = local->position;
        }
    }
    return snapshot;
}
}  // namespace yuki::windows
