#include "yuki/scene/SceneTracker.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>

namespace yuki
{
namespace
{
[[nodiscard]] bool WindowStateLess(WindowStateSnapshot lhs,
                                   WindowStateSnapshot rhs) noexcept
{
    return lhs.id.value < rhs.id.value ||
        (lhs.id.value == rhs.id.value && lhs.presence < rhs.presence);
}

[[nodiscard]] bool ContainsWindowId(
    const std::vector<WindowStateSnapshot> &states,
    WindowId id) noexcept
{
    const auto found = std::lower_bound(
        states.begin(), states.end(), id, [](WindowStateSnapshot state,
                                             WindowId candidate) {
            return state.id.value < candidate.value;
        });
    return found != states.end() && found->id == id;
}
}  // namespace

void SceneTracker::reconcileWindows(const DesktopSnapshot &snapshot,
                                    TrackedScene &scene)
{
    std::vector<WindowStateSnapshot> current;
    bool observationValid = snapshot.windowObservationValid;
    if (observationValid)
    {
        current.reserve(snapshot.windowStates.size());
        for (const WindowStateSnapshot state : snapshot.windowStates)
        {
            if (state.id.value != 0U &&
                state.presence != WindowPresence::retired)
            {
                current.push_back(state);
            }
        }
        std::sort(current.begin(), current.end(), WindowStateLess);
        std::vector<WindowStateSnapshot> unique;
        unique.reserve(current.size());
        for (const WindowStateSnapshot state : current)
        {
            if (!unique.empty() && unique.back().id == state.id)
            {
                // workspaceHidden sorts after active and is the conservative
                // winner for a malformed duplicate observation.
                unique.back() = state;
            }
            else
            {
                unique.push_back(state);
            }
        }
        current = std::move(unique);
        if (current.size() > kMaximumTrackedWindows)
            observationValid = false;
    }

    const auto tombstoneExpired = [&snapshot](
                                      const WindowTombstone &tombstone) {
        return snapshot.timestampNanoseconds >=
            tombstone.expiresAtNanoseconds;
    };
    windowTombstones_.erase(
        std::remove_if(windowTombstones_.begin(),
                       windowTombstones_.end(),
                       [&](const WindowTombstone &tombstone) {
                           return tombstoneExpired(tombstone) ||
                               (observationValid &&
                                ContainsWindowId(current, tombstone.id));
                       }),
        windowTombstones_.end());

    if (observationValid)
    {
        const std::int64_t maximum =
            (std::numeric_limits<std::int64_t>::max)();
        const std::int64_t expiresAt =
            snapshot.timestampNanoseconds >
                    maximum - kWindowTombstoneLifetimeNanoseconds
                ? maximum
                : snapshot.timestampNanoseconds +
                    kWindowTombstoneLifetimeNanoseconds;
        for (const WindowStateSnapshot previous : previousWindowStates_)
        {
            if (ContainsWindowId(current, previous.id))
                continue;
            const bool alreadyRetired = std::any_of(
                windowTombstones_.begin(),
                windowTombstones_.end(),
                [previous](const WindowTombstone &tombstone) {
                    return tombstone.id == previous.id;
                });
            if (!alreadyRetired)
                windowTombstones_.push_back({previous.id, expiresAt});
        }
        if (windowTombstones_.size() > kMaximumTrackedWindows)
        {
            windowTombstones_.erase(
                windowTombstones_.begin(),
                windowTombstones_.begin() +
                    static_cast<std::ptrdiff_t>(
                        windowTombstones_.size() - kMaximumTrackedWindows));
        }
        previousWindowStates_ = current;
    }
    else
    {
        // An atomic capture failure publishes ground-only carriers but must
        // not reinterpret every missing identity as a destroyed window.
        current = previousWindowStates_;
    }

    scene.windowObservationValid = observationValid;
    scene.windowStates = std::move(current);
    scene.windowStates.reserve(scene.windowStates.size() +
                               windowTombstones_.size());
    for (const WindowTombstone &tombstone : windowTombstones_)
        scene.windowStates.push_back({tombstone.id, WindowPresence::retired});
    std::sort(scene.windowStates.begin(),
              scene.windowStates.end(),
              WindowStateLess);
}

TrackedScene SceneTracker::reconcile(const DesktopSnapshot &snapshot)
{
    TrackedScene scene;
    scene.revision             = snapshot.revision;
    scene.timestampNanoseconds = snapshot.timestampNanoseconds;
    scene.displays             = snapshot.displays;
    scene.displayTransitions   = snapshot.displayTransitions;
    scene.carriers             = snapshot.carriers;
    reconcileWindows(snapshot, scene);

    const bool pointerDisplayExists =
        std::any_of(snapshot.displays.begin(),
                    snapshot.displays.end(),
                    [&snapshot](const DisplaySnapshot &display) {
                        return display.id == snapshot.pointer.displayId;
                    });
    if (!snapshot.pointer.valid || !isFinite(snapshot.pointer.position) ||
        !pointerDisplayExists)
    {
        resetPointerHistory();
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
    previousWindowStates_.clear();
    windowTombstones_.clear();
    resetPointerHistory();
}

void SceneTracker::resetPointerHistory() noexcept
{
    hasPointerHistory_ = false;
    previousPointerDisplayId_ = {};
    previousPointer_ = {};
    previousPointerTimestampNanoseconds_ = 0;
    hasPendingPointerMovement_ = false;
    pendingPointerMovement_ = {};
}

}  // namespace yuki
