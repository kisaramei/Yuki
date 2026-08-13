#include "yuki/scene/SceneTracker.h"

#include <algorithm>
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
    scene.displayTransitions   = snapshot.displayTransitions;
    scene.carriers             = snapshot.carriers;

    const bool pointerDisplayExists =
        std::any_of(snapshot.displays.begin(),
                    snapshot.displays.end(),
                    [&snapshot](const DisplaySnapshot &display) {
                        return display.id == snapshot.pointer.displayId;
                    });
    if (!snapshot.pointer.valid || !isFinite(snapshot.pointer.position) ||
        !pointerDisplayExists)
    {
        reset();
        return scene;
    }

    scene.pointer.valid     = true;
    scene.pointer.displayId = snapshot.pointer.displayId;
    scene.pointer.position  = snapshot.pointer.position;

    const bool sameDisplay =
        hasPointerHistory_ &&
        snapshot.pointer.displayId == previousPointerDisplayId_;
    if (sameDisplay)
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

        if (scene.pointer.moving)
        {
            pendingPointerMovement_ = scene.pointer;
            hasPendingPointerMovement_ = true;
        }
        else if (hasPendingPointerMovement_)
        {
            // Preserve the complete movement input until a fixed step has
            // actually observed it. A later stationary render frame must not
            // erase movement sampled during a zero-step frame.
            scene.pointer = pendingPointerMovement_;
        }
    }
    else
    {
        // The first sample, including the first sample on a new display, only
        // establishes a local-coordinate baseline. Never derive velocity
        // across two display-local coordinate spaces.
        hasPendingPointerMovement_ = false;
        pendingPointerMovement_ = {};
    }

    // History advances for every valid sample, including stationary samples
    // and samples observed while pointer interaction is disabled elsewhere.
    hasPointerHistory_ = true;
    previousPointerDisplayId_ = snapshot.pointer.displayId;
    previousPointer_ = snapshot.pointer.position;
    previousPointerTimestampNanoseconds_ = snapshot.timestampNanoseconds;
    return scene;
}

void SceneTracker::consumePointerMovement() noexcept
{
    hasPendingPointerMovement_ = false;
    pendingPointerMovement_ = {};
}

void SceneTracker::reset() noexcept
{
    hasPointerHistory_ = false;
    previousPointerDisplayId_ = {};
    previousPointer_ = {};
    previousPointerTimestampNanoseconds_ = 0;
    hasPendingPointerMovement_ = false;
    pendingPointerMovement_ = {};
}

}  // namespace yuki
