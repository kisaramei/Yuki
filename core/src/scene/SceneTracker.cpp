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

[[nodiscard]] bool WindowSnowSupportLess(
    const WindowSnowSupportSnapshot &lhs,
    const WindowSnowSupportSnapshot &rhs) noexcept
{
    return lhs.windowId.value < rhs.windowId.value ||
        (lhs.windowId.value == rhs.windowId.value &&
         lhs.displayId.value < rhs.displayId.value);
}

[[nodiscard]] bool SameWindowSnowSupportPair(
    const WindowSnowSupportSnapshot &lhs,
    const WindowSnowSupportSnapshot &rhs) noexcept
{
    return lhs.windowId == rhs.windowId && lhs.displayId == rhs.displayId;
}

[[nodiscard]] bool ValidWindowSnowSupportState(
    WindowSnowSupportState state) noexcept
{
    switch (state)
    {
    case WindowSnowSupportState::eligibleVisible:
    case WindowSnowSupportState::eligibleOccluded:
    case WindowSnowSupportState::eligibleSuppressed:
    case WindowSnowSupportState::ineligible:
        return true;
    }
    return false;
}

[[nodiscard]] const WindowStateSnapshot *FindWindowState(
    const std::vector<WindowStateSnapshot> &states,
    WindowId id) noexcept
{
    const auto found = std::lower_bound(
        states.begin(), states.end(), id, [](WindowStateSnapshot state,
                                             WindowId candidate) {
            return state.id.value < candidate.value;
        });
    return found == states.end() || !(found->id == id) ? nullptr : &*found;
}

[[nodiscard]] bool ContainsDisplayId(
    const std::vector<DisplaySnapshot> &displays,
    DisplayId id) noexcept
{
    return std::any_of(displays.begin(),
                       displays.end(),
                       [id](const DisplaySnapshot &display) {
                           return display.id == id;
                       });
}
}  // namespace

void SceneTracker::reconcileWindows(const DesktopSnapshot &snapshot,
                                    TrackedScene &scene)
{
    std::vector<WindowStateSnapshot> current;
    std::vector<WindowSnowSupportSnapshot> currentSupports;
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

    if (observationValid)
    {
        currentSupports.reserve(snapshot.windowSnowSupports.size());
        for (const WindowSnowSupportSnapshot support :
             snapshot.windowSnowSupports)
        {
            const WindowStateSnapshot *owner =
                FindWindowState(current, support.windowId);
            if (support.windowId.value == 0U ||
                support.displayId.value == 0U ||
                !ValidWindowSnowSupportState(support.state) ||
                (support.motionActive &&
                 support.state != WindowSnowSupportState::ineligible) ||
                !ContainsDisplayId(snapshot.displays, support.displayId) ||
                owner == nullptr ||
                owner->presence != WindowPresence::active)
            {
                observationValid = false;
                break;
            }
            currentSupports.push_back(support);
        }
        std::sort(currentSupports.begin(),
                  currentSupports.end(),
                  WindowSnowSupportLess);
        if (currentSupports.size() > kMaximumTrackedWindowSnowSupports ||
            std::adjacent_find(currentSupports.begin(),
                               currentSupports.end(),
                               SameWindowSnowSupportPair) !=
                currentSupports.end())
        {
            // Duplicate pairs are an atomic-capture contract violation even
            // when both values happen to agree.  Never let vector order pick
            // the disposition that can keep landed snow dormant.
            observationValid = false;
        }
    }

    if (observationValid)
    {
        // Workspace-hidden windows have no current display fragments.  Carry
        // forward their exact last-known eligible pairs as an explicit policy
        // suppression rather than inferring support from another display's
        // carrier.  A previously ineligible pair remains ineligible.
        for (const WindowStateSnapshot state : current)
        {
            if (state.presence != WindowPresence::workspaceHidden)
                continue;
            auto support = std::lower_bound(
                previousWindowSnowSupports_.begin(),
                previousWindowSnowSupports_.end(),
                state.id,
                [](const WindowSnowSupportSnapshot &candidate,
                   WindowId windowId) {
                    return candidate.windowId.value < windowId.value;
                });
            for (; support != previousWindowSnowSupports_.end() &&
                   support->windowId == state.id;
                 ++support)
            {
                if (!ContainsDisplayId(snapshot.displays,
                                       support->displayId))
                {
                    // A hidden owner can retain only pairs for displays that
                    // still belong to the current topology.  Removed-display
                    // facts are not authoritative support state.
                    continue;
                }
                WindowSnowSupportSnapshot retained = *support;
                if (retained.state != WindowSnowSupportState::ineligible)
                {
                    retained.state =
                        WindowSnowSupportState::eligibleSuppressed;
                }
                currentSupports.push_back(retained);
            }
        }
        std::sort(currentSupports.begin(),
                  currentSupports.end(),
                  WindowSnowSupportLess);
        if (currentSupports.size() > kMaximumTrackedWindowSnowSupports ||
            std::adjacent_find(currentSupports.begin(),
                               currentSupports.end(),
                               SameWindowSnowSupportPair) !=
                currentSupports.end())
        {
            observationValid = false;
        }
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
        previousWindowSnowSupports_ = currentSupports;
    }
    else
    {
        // An atomic capture failure publishes ground-only carriers but must
        // not reinterpret every missing identity as a destroyed window.
        current = previousWindowStates_;
        currentSupports = previousWindowSnowSupports_;
        for (WindowSnowSupportSnapshot &support : currentSupports)
        {
            if (support.state != WindowSnowSupportState::ineligible)
            {
                // The previous geometry is last-known-good, not currently
                // publishable.  Mark it explicitly suppressed so a missing
                // carrier sleeps rather than releases, while an ineligible
                // owner can never acquire dormancy through capture failure.
                support.state =
                    WindowSnowSupportState::eligibleSuppressed;
            }
        }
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
    scene.windowSnowSupports = std::move(currentSupports);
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
    if (scene.windowObservationValid)
    {
        scene.windowOverhangs.reserve(snapshot.windowOverhangs.size());
        for (const WindowOverhangRect &overhang : snapshot.windowOverhangs)
        {
            if (overhang.windowId.value != 0U &&
                ContainsDisplayId(snapshot.displays, overhang.displayId) &&
                isFinite(overhang.bounds) && !overhang.bounds.empty())
            {
                scene.windowOverhangs.push_back(overhang);
            }
        }
    }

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
    previousWindowSnowSupports_.clear();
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
