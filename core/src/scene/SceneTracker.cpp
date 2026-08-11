#include "yuki/scene/SceneTracker.h"

#include <cmath>
#include <limits>

namespace yuki
{

TrackedScene SceneTracker::reconcile(const DesktopSnapshot &snapshot)
{
    TrackedScene scene;
    scene.revision             = snapshot.revision;
    scene.timestampNanoseconds = snapshot.timestampNanoseconds;
    scene.displays             = snapshot.displays;
    scene.carriers             = snapshot.carriers;

    if (!snapshot.pointer.valid || !isFinite(snapshot.pointer.position))
    {
        reset();
        return scene;
    }

    scene.pointer.valid    = true;
    scene.pointer.position = snapshot.pointer.position;

    if (hasPointerHistory_)
    {
        scene.pointer.moving =
            snapshot.pointer.position.x != previousPointer_.x ||
            snapshot.pointer.position.y != previousPointer_.y;

        // Convert before subtracting so even the full signed timestamp range
        // cannot overflow. At real steady-clock magnitudes the conversion is
        // exact enough for pointer velocity diagnostics.
        const double elapsedNanoseconds =
            static_cast<double>(snapshot.timestampNanoseconds) -
            static_cast<double>(previousPointerTimestampNanoseconds_);
        if (elapsedNanoseconds > 0)
        {
            constexpr double kNanosecondsPerSecond = 1'000'000'000.0;
            const double scale = kNanosecondsPerSecond / elapsedNanoseconds;
            const double velocityX =
                (static_cast<double>(snapshot.pointer.position.x) -
                 static_cast<double>(previousPointer_.x)) *
                scale;
            const double velocityY =
                (static_cast<double>(snapshot.pointer.position.y) -
                 static_cast<double>(previousPointer_.y)) *
                scale;
            constexpr double kMaximumFloat =
                static_cast<double>(std::numeric_limits<float>::max());
            if (std::isfinite(velocityX) && std::isfinite(velocityY) &&
                std::fabs(velocityX) <= kMaximumFloat &&
                std::fabs(velocityY) <= kMaximumFloat)
            {
                scene.pointer.velocityPerSecond = {
                    static_cast<float>(velocityX),
                    static_cast<float>(velocityY)};
            }
        }
    }

    // History advances for every valid sample, including stationary samples
    // and samples observed while pointer interaction is disabled elsewhere.
    hasPointerHistory_ = true;
    previousPointer_ = snapshot.pointer.position;
    previousPointerTimestampNanoseconds_ = snapshot.timestampNanoseconds;
    return scene;
}

void SceneTracker::reset() noexcept
{
    hasPointerHistory_ = false;
    previousPointer_ = {};
    previousPointerTimestampNanoseconds_ = 0;
}

}  // namespace yuki
