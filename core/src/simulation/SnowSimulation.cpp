#include "yuki/simulation/SnowSimulation.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <utility>

namespace yuki
{
namespace
{
constexpr float kSpawnMargin = 300.0f;
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr float kPointerInteractionRadius = 100.0f;
constexpr float kPointerForcePerSecond = 600.0f;
constexpr float kMeltLifePerSecond = 0.15f;
constexpr float kUnsupportedNudge = 2.0f;
constexpr float kStateTolerance = 0.0001f;
constexpr float kTransitionInset = 0.01f;
constexpr float kLandedRenderCenterInsetRatio = 0.20f;
constexpr std::size_t kTopologyRebalanceStepCount = 30;

[[nodiscard]] bool isUsableDisplay(const DisplaySnapshot &display) noexcept
{
    return display.id.value != 0 && isFinite(display.logicalSize) &&
           display.logicalSize.width > 0.0f &&
           display.logicalSize.height > 0.0f;
}

[[nodiscard]] bool metadataLess(const DisplaySnapshot &lhs,
                                const DisplaySnapshot &rhs) noexcept
{
    if (lhs.id.value != rhs.id.value)
        return lhs.id.value < rhs.id.value;
    if (lhs.logicalSize.width != rhs.logicalSize.width)
        return lhs.logicalSize.width < rhs.logicalSize.width;
    if (lhs.logicalSize.height != rhs.logicalSize.height)
        return lhs.logicalSize.height < rhs.logicalSize.height;
    if (lhs.pixelSize.width != rhs.pixelSize.width)
        return lhs.pixelSize.width < rhs.pixelSize.width;
    if (lhs.pixelSize.height != rhs.pixelSize.height)
        return lhs.pixelSize.height < rhs.pixelSize.height;
    if (lhs.devicePixelsPerLogicalUnit.x !=
        rhs.devicePixelsPerLogicalUnit.x)
    {
        return lhs.devicePixelsPerLogicalUnit.x <
               rhs.devicePixelsPerLogicalUnit.x;
    }
    return lhs.devicePixelsPerLogicalUnit.y <
           rhs.devicePixelsPerLogicalUnit.y;
}

[[nodiscard]] bool transformIsFinite(const Transform2D &transform) noexcept
{
    return isFinite(transform.scale) && isFinite(transform.translation) &&
           transform.scale.x > 0.0f && transform.scale.y > 0.0f;
}

[[nodiscard]] float edgeCoordinate(DisplayEdge edge, Vec2 point) noexcept
{
    return edge == DisplayEdge::left || edge == DisplayEdge::right
               ? point.y
               : point.x;
}

struct BoundaryCrossing
{
    bool        crossed = false;
    DisplayEdge edge = DisplayEdge::left;
    float       fraction = 1.0f;
    Vec2        point;
};

[[nodiscard]] BoundaryCrossing findBoundaryCrossing(
    Vec2 start,
    Vec2 end,
    Size displaySize) noexcept
{
    const Rect bounds{0.0f, 0.0f, displaySize.width, displaySize.height};
    if (bounds.contains(end))
        return {};

    // The legacy spawn/respawn bands intentionally begin above the display
    // and may begin in a horizontal margin. Only a segment whose starting
    // point is already inside can represent a real display-edge exit.
    if (!bounds.contains(start))
        return {};

    BoundaryCrossing result;
    result.fraction = std::numeric_limits<float>::infinity();
    const Vec2 delta = end - start;

    const auto consider = [&result, start, delta](DisplayEdge edge,
                                                   float fraction) {
        if (!std::isfinite(fraction) || fraction < 0.0f || fraction > 1.0f ||
            fraction >= result.fraction)
        {
            return;
        }
        result.crossed = true;
        result.edge = edge;
        result.fraction = fraction;
        result.point = start + delta * fraction;
    };

    if (delta.x < 0.0f && end.x < 0.0f)
        consider(DisplayEdge::left, (0.0f - start.x) / delta.x);
    if (delta.y < 0.0f && end.y < 0.0f)
        consider(DisplayEdge::top, (0.0f - start.y) / delta.y);
    if (delta.x > 0.0f && end.x >= displaySize.width)
    {
        consider(DisplayEdge::right,
                 (displaySize.width - start.x) / delta.x);
    }
    if (delta.y > 0.0f && end.y >= displaySize.height)
    {
        consider(DisplayEdge::bottom,
                 (displaySize.height - start.y) / delta.y);
    }
    return result;
}

[[nodiscard]] bool pointIsOnEdge(Vec2        point,
                                 DisplayEdge edge,
                                 Size        displaySize) noexcept
{
    constexpr float tolerance = kTransitionInset * 2.0f;
    switch (edge)
    {
    case DisplayEdge::left:
        return std::fabs(point.x) <= tolerance && point.y >= 0.0f &&
               point.y < displaySize.height;
    case DisplayEdge::top:
        return std::fabs(point.y) <= tolerance && point.x >= 0.0f &&
               point.x < displaySize.width;
    case DisplayEdge::right:
        return std::fabs(point.x - displaySize.width) <= tolerance &&
               point.y >= 0.0f && point.y < displaySize.height;
    case DisplayEdge::bottom:
        return std::fabs(point.y - displaySize.height) <= tolerance &&
               point.x >= 0.0f && point.x < displaySize.width;
    }
    return false;
}

void insetCrossing(Vec2 &position,
                   DisplayEdge edge,
                   Size targetSize) noexcept
{
    const float right = std::max(0.0f, targetSize.width - kTransitionInset);
    const float bottom = std::max(0.0f, targetSize.height - kTransitionInset);
    switch (edge)
    {
    case DisplayEdge::left:
        position.x = std::min(kTransitionInset, right);
        break;
    case DisplayEdge::top:
        position.y = std::min(kTransitionInset, bottom);
        break;
    case DisplayEdge::right:
        position.x = right;
        break;
    case DisplayEdge::bottom:
        position.y = bottom;
        break;
    }
}

void clampInsideFromEdge(Vec2 &position,
                         DisplayEdge edge,
                         Size targetSize) noexcept
{
    const float right = std::max(0.0f, targetSize.width - kTransitionInset);
    const float bottom = std::max(0.0f, targetSize.height - kTransitionInset);
    position.x = std::clamp(position.x, 0.0f, right);
    position.y = std::clamp(position.y, 0.0f, bottom);
    if (edge == DisplayEdge::left || edge == DisplayEdge::right)
        position.x = std::clamp(position.x,
                                std::min(kTransitionInset, right),
                                right);
    else
        position.y = std::clamp(position.y,
                                std::min(kTransitionInset, bottom),
                                bottom);
}
}  // namespace

SnowSimulation::SnowSimulation(std::uint32_t seed)
    : seed_(seed), random_(seed)
{
    particles_.reserve(kMaximumFlakeCount);
}

void SnowSimulation::setSeed(std::uint32_t seed) noexcept
{
    seed_ = seed;
    random_.seed(seed_);
}

void SnowSimulation::reset(const TrackedScene &scene)
{
    random_.seed(seed_);
    particles_.clear();
    topologyTargetQuotas_.clear();
    topologyRebalanceStepsRemaining_ = 0;
    topologyRebalanceMovesCompleted_ = 0;
    tickCount_ = 0;
    activeDisplays_ = canonicalDisplays(scene.displays);
    synchronizeParticleDistribution(true);
}

void SnowSimulation::reset(std::uint32_t       seed,
                           const TrackedScene &scene,
                           const SnowConfig   &config)
{
    config_ = normalizeSnowConfig(config);
    seed_ = seed;
    reset(scene);
}

void SnowSimulation::setConfig(const SnowConfig &config)
{
    config_ = normalizeSnowConfig(config);
    topologyTargetQuotas_.clear();
    topologyRebalanceStepsRemaining_ = 0;
    topologyRebalanceMovesCompleted_ = 0;
    synchronizeParticleDistribution();
}

void SnowSimulation::reconcileDisplayTopology(const TrackedScene &scene)
{
    reconcileDisplays(scene);
}

std::vector<DisplaySnapshot> SnowSimulation::canonicalDisplays(
    std::span<const DisplaySnapshot> displays)
{
    std::vector<DisplaySnapshot> result;
    result.reserve(displays.size());
    for (DisplaySnapshot display : displays)
    {
        if (!isUsableDisplay(display))
            continue;

        // Missing device metadata is tolerated for platform-neutral tests and
        // the legacy adapter. New M3 providers supply the exact values.
        if (!isFinite(display.pixelSize) || display.pixelSize.width <= 0.0f ||
            display.pixelSize.height <= 0.0f)
        {
            display.pixelSize = display.logicalSize;
        }
        if (!isFinite(display.devicePixelsPerLogicalUnit) ||
            display.devicePixelsPerLogicalUnit.x <= 0.0f ||
            display.devicePixelsPerLogicalUnit.y <= 0.0f)
        {
            display.devicePixelsPerLogicalUnit = {
                display.pixelSize.width / display.logicalSize.width,
                display.pixelSize.height / display.logicalSize.height};
        }
        result.push_back(display);
    }

    std::sort(result.begin(), result.end(), metadataLess);
    result.erase(std::unique(result.begin(),
                             result.end(),
                             [](const DisplaySnapshot &lhs,
                                const DisplaySnapshot &rhs) {
                                 return lhs.id == rhs.id;
                             }),
                 result.end());
    return result;
}

std::vector<SnowSimulation::DisplayQuota>
SnowSimulation::allocateDisplayQuotas(
    std::span<const DisplaySnapshot> displays,
    std::size_t                      particleCount)
{
    std::vector<DisplayQuota> result;
    result.reserve(displays.size());
    if (displays.empty())
        return result;

    long double totalArea = 0.0L;
    for (const auto &display : displays)
    {
        totalArea += static_cast<long double>(display.logicalSize.width) *
                     static_cast<long double>(display.logicalSize.height);
        result.push_back({display.id, 0});
    }

    struct Remainder
    {
        std::size_t index = 0;
        long double value = 0.0L;
    };
    std::vector<Remainder> remainders;
    remainders.reserve(displays.size());

    std::size_t assigned = 0;
    for (std::size_t index = 0; index < displays.size(); ++index)
    {
        const long double area =
            static_cast<long double>(displays[index].logicalSize.width) *
            static_cast<long double>(displays[index].logicalSize.height);
        const long double exact =
            static_cast<long double>(particleCount) * area / totalArea;
        const auto base = static_cast<std::size_t>(std::floor(exact));
        result[index].particleCount = base;
        assigned += base;
        remainders.push_back({index, exact - static_cast<long double>(base)});
    }

    std::sort(remainders.begin(),
              remainders.end(),
              [&displays](const Remainder &lhs, const Remainder &rhs) {
                  if (lhs.value != rhs.value)
                      return lhs.value > rhs.value;
                  return displays[lhs.index].id.value <
                         displays[rhs.index].id.value;
              });
    for (std::size_t index = 0;
         assigned < particleCount && index < remainders.size();
         ++index, ++assigned)
    {
        ++result[remainders[index].index].particleCount;
    }
    return result;
}

const DisplaySnapshot *SnowSimulation::findDisplay(
    DisplayId displayId) const noexcept
{
    const auto found = std::lower_bound(
        activeDisplays_.begin(),
        activeDisplays_.end(),
        displayId.value,
        [](const DisplaySnapshot &display, std::uint64_t value) {
            return display.id.value < value;
        });
    return found != activeDisplays_.end() && found->id == displayId
               ? &*found
               : nullptr;
}

void SnowSimulation::reconcileDisplays(const TrackedScene &scene)
{
    std::vector<DisplaySnapshot> next = canonicalDisplays(scene.displays);
    const bool unchanged = next.size() == activeDisplays_.size() &&
        std::equal(next.begin(),
                   next.end(),
                   activeDisplays_.begin(),
                   [](const DisplaySnapshot &lhs,
                      const DisplaySnapshot &rhs) {
                       return lhs.id == rhs.id &&
                              lhs.logicalSize == rhs.logicalSize &&
                              lhs.pixelSize == rhs.pixelSize &&
                              lhs.devicePixelsPerLogicalUnit ==
                                  rhs.devicePixelsPerLogicalUnit;
                   });
    if (unchanged)
        return;

    for (auto &particle : particles_)
    {
        const auto oldDisplay = std::lower_bound(
            activeDisplays_.begin(),
            activeDisplays_.end(),
            particle.displayId.value,
            [](const DisplaySnapshot &display, std::uint64_t value) {
                return display.id.value < value;
            });
        const auto newDisplay = std::lower_bound(
            next.begin(),
            next.end(),
            particle.displayId.value,
            [](const DisplaySnapshot &display, std::uint64_t value) {
                return display.id.value < value;
            });
        if (oldDisplay == activeDisplays_.end() ||
            !(oldDisplay->id == particle.displayId) ||
            newDisplay == next.end() || !(newDisplay->id == particle.displayId) ||
            oldDisplay->logicalSize == newDisplay->logicalSize)
        {
            continue;
        }

        const Vec2 scale{newDisplay->logicalSize.width /
                             oldDisplay->logicalSize.width,
                         newDisplay->logicalSize.height /
                             oldDisplay->logicalSize.height};
        particle.position = componentMultiply(particle.position, scale);
        particle.previousPosition =
            componentMultiply(particle.previousPosition, scale);
    }

    activeDisplays_ = std::move(next);
    if (activeDisplays_.empty())
    {
        particles_.clear();
        topologyTargetQuotas_.clear();
        topologyRebalanceStepsRemaining_ = 0;
        topologyRebalanceMovesCompleted_ = 0;
        return;
    }

    if (particles_.empty())
    {
        synchronizeParticleDistribution();
        return;
    }

    beginTopologyRebalance();
}

void SnowSimulation::beginTopologyRebalance()
{
    topologyTargetQuotas_ = allocateDisplayQuotas(
        activeDisplays_, static_cast<std::size_t>(config_.flakeCount));
    topologyRebalanceStepsRemaining_ = kTopologyRebalanceStepCount;
    topologyRebalanceMovesCompleted_ = 0;

    std::vector<std::size_t> counts(topologyTargetQuotas_.size(), 0);
    for (const auto &particle : particles_)
    {
        for (std::size_t index = 0; index < topologyTargetQuotas_.size(); ++index)
        {
            if (particle.displayId == topologyTargetQuotas_[index].displayId)
            {
                ++counts[index];
                break;
            }
        }
    }

    // A removed display cannot retain ownership after its frame disappears.
    // Recycle those particles immediately, then spread all surviving-display
    // quota changes over the following half-second.
    for (auto &particle : particles_)
    {
        if (findDisplay(particle.displayId) != nullptr)
            continue;

        std::size_t recipient = 0;
        for (std::size_t index = 1; index < topologyTargetQuotas_.size(); ++index)
        {
            const std::size_t deficit =
                topologyTargetQuotas_[index].particleCount > counts[index]
                    ? topologyTargetQuotas_[index].particleCount - counts[index]
                    : 0;
            const std::size_t bestDeficit =
                topologyTargetQuotas_[recipient].particleCount > counts[recipient]
                    ? topologyTargetQuotas_[recipient].particleCount -
                          counts[recipient]
                    : 0;
            if (deficit > bestDeficit)
                recipient = index;
        }
        const DisplaySnapshot *display =
            findDisplay(topologyTargetQuotas_[recipient].displayId);
        if (display != nullptr)
        {
            respawnParticle(particle, *display);
            ++counts[recipient];
        }
    }
}

void SnowSimulation::applyTopologyRebalanceStep()
{
    if (topologyRebalanceStepsRemaining_ == 0 ||
        topologyTargetQuotas_.empty())
    {
        return;
    }

    std::vector<std::size_t> counts(topologyTargetQuotas_.size(), 0);
    for (const auto &particle : particles_)
    {
        for (std::size_t index = 0; index < topologyTargetQuotas_.size(); ++index)
        {
            if (particle.displayId == topologyTargetQuotas_[index].displayId)
            {
                ++counts[index];
                break;
            }
        }
    }

    std::size_t totalExcess = 0;
    for (std::size_t index = 0; index < topologyTargetQuotas_.size(); ++index)
    {
        if (counts[index] > topologyTargetQuotas_[index].particleCount)
            totalExcess += counts[index] - topologyTargetQuotas_[index].particleCount;
    }
    if (totalExcess == 0)
    {
        topologyTargetQuotas_.clear();
        topologyRebalanceStepsRemaining_ = 0;
        topologyRebalanceMovesCompleted_ = 0;
        return;
    }

    // Follow the integer cumulative target for this point in the fixed
    // thirty-step window. This is a bounded Bresenham-style schedule: small
    // quotas are spread across the complete half-second instead of all being
    // moved in its first frames, while the thirtieth step still consumes the
    // exact remaining deficit. Recomputing the required total also lets a
    // physical seam transfer contribute to (or increase) the work naturally.
    const std::size_t elapsedSteps =
        kTopologyRebalanceStepCount - topologyRebalanceStepsRemaining_ + 1;
    const std::size_t requiredMoveTotal =
        topologyRebalanceMovesCompleted_ + totalExcess;
    const std::size_t targetMovesCompleted =
        requiredMoveTotal * elapsedSteps / kTopologyRebalanceStepCount;
    std::size_t movesRemaining =
        targetMovesCompleted > topologyRebalanceMovesCompleted_
            ? targetMovesCompleted - topologyRebalanceMovesCompleted_
            : 0;
    std::size_t movesCompletedThisStep = 0;
    for (std::size_t recipient = 0;
         recipient < topologyTargetQuotas_.size() && movesRemaining != 0;
         ++recipient)
    {
        while (counts[recipient] <
                   topologyTargetQuotas_[recipient].particleCount &&
               movesRemaining != 0)
        {
            std::size_t donor = 0;
            while (donor < topologyTargetQuotas_.size() &&
                   counts[donor] <=
                       topologyTargetQuotas_[donor].particleCount)
            {
                ++donor;
            }
            if (donor == topologyTargetQuotas_.size())
                break;

            const auto particle = std::find_if(
                particles_.rbegin(),
                particles_.rend(),
                [displayId = topologyTargetQuotas_[donor].displayId](
                    const Particle &candidate) {
                    return candidate.displayId == displayId;
                });
            const DisplaySnapshot *display =
                findDisplay(topologyTargetQuotas_[recipient].displayId);
            if (particle == particles_.rend() || display == nullptr)
                break;

            respawnParticle(*particle, *display);
            --counts[donor];
            ++counts[recipient];
            --movesRemaining;
            ++movesCompletedThisStep;
        }
    }
    topologyRebalanceMovesCompleted_ += movesCompletedThisStep;
    --topologyRebalanceStepsRemaining_;
    if (topologyRebalanceStepsRemaining_ == 0)
    {
        topologyTargetQuotas_.clear();
        topologyRebalanceMovesCompleted_ = 0;
    }
}

void SnowSimulation::synchronizeParticleDistribution(bool initialPopulation)
{
    topologyTargetQuotas_.clear();
    topologyRebalanceStepsRemaining_ = 0;
    topologyRebalanceMovesCompleted_ = 0;
    if (activeDisplays_.empty() || config_.flakeCount == 0)
    {
        particles_.clear();
        return;
    }

    const std::size_t desired = static_cast<std::size_t>(config_.flakeCount);
    const auto quotas = allocateDisplayQuotas(activeDisplays_, desired);
    std::vector<Particle> distributed;
    distributed.reserve(desired);

    for (const auto &quota : quotas)
    {
        std::size_t kept = 0;
        if (!initialPopulation)
        {
            for (std::size_t index = 0;
                 index < particles_.size() && kept < quota.particleCount;
                 ++index)
            {
                if (particles_[index].displayId == quota.displayId)
                {
                    distributed.push_back(particles_[index]);
                    ++kept;
                }
            }
        }

        const DisplaySnapshot *display = findDisplay(quota.displayId);
        if (display == nullptr)
            continue;
        while (kept < quota.particleCount)
        {
            Particle particle;
            if (initialPopulation)
                initializeParticle(particle, *display);
            else
                respawnParticle(particle, *display);
            distributed.push_back(particle);
            ++kept;
        }
    }

    particles_ = std::move(distributed);
}

void SnowSimulation::initializeParticle(Particle              &particle,
                                        const DisplaySnapshot &display)
{
    particle = {};
    particle.displayId = display.id;
    particle.position.x = random_.uniform(0.0f, display.logicalSize.width);
    const float initialHeight = std::max(display.logicalSize.height, 5.0f);
    particle.position.y = random_.uniform(-initialHeight, -5.0f);
    particle.previousPosition = particle.position;
    particle.fallSpeedPerSecond = random_.uniform(30.0f, 60.0f);
    particle.radius = random_.uniform(3.0f, 6.0f);
    particle.maximumRadius = particle.radius;
    particle.phase = random_.uniform(0.0f, kTwoPi);
    particle.life = 1.0f;
    particle.landed = false;
    particle.visualVariant = 0;
}

void SnowSimulation::respawnParticle(Particle              &particle,
                                     const DisplaySnapshot &display)
{
    particle = {};
    particle.displayId = display.id;
    particle.position.x = random_.uniform(
        -kSpawnMargin, display.logicalSize.width + kSpawnMargin);
    particle.position.y = random_.uniform(-50.0f, -10.0f);

    const float radius =
        std::clamp(random_.normal(5.0f, 2.0f), 2.5f, 12.0f);
    particle.radius = radius;
    particle.maximumRadius = radius;

    const float legacyBaseSpeed = 1.0f + (radius - 2.5f) * 0.4f;
    const float legacySpeed =
        std::max(legacyBaseSpeed + random_.normal(0.0f, 0.2f), 0.5f);
    particle.fallSpeedPerSecond = legacySpeed * 30.0f;
    particle.phase = random_.uniform(0.0f, kTwoPi);
    particle.previousPosition = particle.position;
    particle.life = 1.0f;
    particle.landed = false;
    particle.visualVariant = 0;
}

bool SnowSimulation::particleIsValid(const Particle &particle) const noexcept
{
    const bool supportStateIsValid =
        particle.landed
            ? particle.supportCarrierId.value != 0
            : particle.supportCarrierId.value == 0 &&
                  particle.supportOwnerWindowId.value == 0 &&
                  !particle.supportHidden;
    return supportStateIsValid && findDisplay(particle.displayId) != nullptr &&
           isFinite(particle.previousPosition) && isFinite(particle.position) &&
           std::isfinite(particle.fallSpeedPerSecond) &&
           particle.fallSpeedPerSecond > 0.0f &&
           std::isfinite(particle.radius) && particle.radius > 0.0f &&
           std::isfinite(particle.maximumRadius) &&
           particle.maximumRadius >= 2.5f - kStateTolerance &&
           particle.maximumRadius <= 12.0f + kStateTolerance &&
           particle.radius <= particle.maximumRadius + kStateTolerance &&
           std::isfinite(particle.phase) && std::isfinite(particle.life) &&
           particle.life > 0.0f && particle.life <= 1.0f + kStateTolerance;
}

const CarrierSurface *SnowSimulation::boundSupportingCarrier(
    const Particle &particle,
    const TrackedScene &scene) const noexcept
{
    const DisplaySnapshot *display = findDisplay(particle.displayId);
    if (display == nullptr || particle.supportCarrierId.value == 0)
        return nullptr;

    for (std::size_t index = 0; index < scene.carriers.size(); ++index)
    {
        const auto &carrier = scene.carriers[index];
        if (!(carrier.id == particle.supportCarrierId))
            continue;

        // One stable carrier can be split into disjoint visible spans. Select
        // only the span that still owns this particle's half-open x position.
        if (!(carrier.displayId == particle.displayId) ||
            !(carrier.ownerWindowId == particle.supportOwnerWindowId) ||
            !carrier.canCarrySnow || !isFinite(carrier.bounds) ||
            carrier.bounds.empty() || carrier.bounds.top < 0.0f ||
            carrier.bounds.top >= display->logicalSize.height ||
            particle.position.x < carrier.bounds.left ||
            particle.position.x >= carrier.bounds.right)
        {
            continue;
        }

        return &carrier;
    }
    return nullptr;
}

bool SnowSimulation::windowOwnerRemainsLive(
    WindowId ownerWindowId,
    const TrackedScene &scene) noexcept
{
    if (ownerWindowId.value == 0)
        return false;

    for (const WindowStateSnapshot &state : scene.windowStates)
    {
        if (!(state.id == ownerWindowId))
            continue;
        return state.presence == WindowPresence::active ||
               state.presence == WindowPresence::workspaceHidden;
    }

    // A failed atomic observation is not evidence that an already-bound
    // native owner was destroyed. SceneTracker normally retains its previous
    // state, and this conservative fallback covers a direct core caller too.
    return !scene.windowObservationValid;
}

const WindowSnowSupportSnapshot *SnowSimulation::windowSnowSupportFor(
    WindowId ownerWindowId,
    DisplayId displayId,
    const TrackedScene &scene) noexcept
{
    if (ownerWindowId.value == 0U || displayId.value == 0U)
        return nullptr;

    const WindowSnowSupportSnapshot *found = nullptr;
    for (const WindowSnowSupportSnapshot &support :
         scene.windowSnowSupports)
    {
        if (!(support.windowId == ownerWindowId) ||
            !(support.displayId == displayId))
        {
            continue;
        }
        switch (support.state)
        {
        case WindowSnowSupportState::eligibleVisible:
        case WindowSnowSupportState::eligibleOccluded:
        case WindowSnowSupportState::eligibleSuppressed:
        case WindowSnowSupportState::ineligible:
            break;
        default:
            return nullptr;
        }
        if (found != nullptr)
        {
            // Direct core callers can bypass SceneTracker's atomic duplicate
            // rejection.  A malformed pair is never allowed to select the
            // first dormancy-capable record by vector order.
            return nullptr;
        }
        found = &support;
    }
    return found;
}

void SnowSimulation::releaseSupport(Particle &particle) noexcept
{
    particle.landed = false;
    particle.supportCarrierId = {};
    particle.supportOwnerWindowId = {};
    particle.supportHidden = false;
    particle.position.y += kUnsupportedNudge;
    particle.previousPosition = particle.position;
}

void SnowSimulation::applyAirborneStep(Particle              &particle,
                                       const DisplaySnapshot &display,
                                       const TrackedScene     &scene)
{
    particle.previousPosition = particle.position;

    if (config_.pointerInteractionEnabled && scene.pointer.valid &&
        scene.pointer.moving && scene.pointer.displayId == particle.displayId &&
        isFinite(scene.pointer.position))
    {
        const Vec2 delta = particle.position - scene.pointer.position;
        const float distanceSquared = delta.x * delta.x + delta.y * delta.y;
        constexpr float kRadiusSquared =
            kPointerInteractionRadius * kPointerInteractionRadius;
        if (distanceSquared < kRadiusSquared && distanceSquared > 1.0f)
        {
            const float distance = std::sqrt(distanceSquared);
            const Vec2 direction = delta / distance;
            const float forcePerSecond =
                (1.0f - distance / kPointerInteractionRadius) *
                kPointerForcePerSecond;
            const Vec2 displacement =
                direction * (forcePerSecond * kFixedStepSeconds);
            particle.position += displacement;
            particle.position.x += displacement.x * 0.1f;
        }
    }

    const float phaseVelocity = 2.1f - 0.15f * particle.radius;
    particle.phase += phaseVelocity * kFixedStepSeconds;
    if (particle.phase >= kTwoPi)
        particle.phase = std::fmod(particle.phase, kTwoPi);

    const float swayVelocity = std::sin(particle.phase) * 15.0f;
    const float windVelocity =
        config_.windStrength * particle.fallSpeedPerSecond * 0.5f;
    particle.position.x +=
        (swayVelocity + windVelocity) * kFixedStepSeconds;
    particle.position.y += particle.fallSpeedPerSecond *
                           config_.fallSpeedScale * kFixedStepSeconds;

    const Vec2 proposedPosition = particle.position;
    const BoundaryCrossing crossing = findBoundaryCrossing(
        particle.previousPosition, proposedPosition, display.logicalSize);
    float earliestHit = std::numeric_limits<float>::infinity();
    Vec2 hitPosition = proposedPosition;
    CarrierId hitCarrierId;
    WindowId hitOwnerWindowId;

    const float verticalTravel =
        proposedPosition.y - particle.previousPosition.y;
    if (verticalTravel > 0.0f)
    {
        for (std::size_t carrierIndex = 0;
             carrierIndex < scene.carriers.size();
             ++carrierIndex)
        {
            const auto &carrier = scene.carriers[carrierIndex];
            if (carrier.id.value == 0 || !carrier.canCarrySnow ||
                !(carrier.displayId == particle.displayId) ||
                !isFinite(carrier.bounds) || carrier.bounds.empty())
                continue;

            if (carrier.ownerWindowId.value != 0U)
            {
                const WindowSnowSupportSnapshot *support =
                    windowSnowSupportFor(carrier.ownerWindowId,
                                         carrier.displayId,
                                         scene);
                if (support == nullptr ||
                    support->state !=
                        WindowSnowSupportState::eligibleVisible ||
                    !windowOwnerRemainsLive(carrier.ownerWindowId, scene))
                {
                    continue;
                }
            }

            const float top = carrier.bounds.top;
            if (top < 0.0f || top >= display.logicalSize.height)
                continue;
            const float previousBottom =
                particle.previousPosition.y + particle.radius;
            const float proposedBottom = proposedPosition.y + particle.radius;
            if (previousBottom > top || proposedBottom < top)
                continue;

            const float hitFraction =
                (top - previousBottom) / verticalTravel;
            if (hitFraction < 0.0f || hitFraction > 1.0f ||
                hitFraction >= earliestHit)
                continue;

            const float hitX = particle.previousPosition.x +
                               (proposedPosition.x -
                                particle.previousPosition.x) *
                                   hitFraction;
            if (hitX < carrier.bounds.left || hitX >= carrier.bounds.right)
                continue;

            const Vec2 candidatePoint{hitX, top};
            bool occluded = false;
            for (std::size_t higherIndex = 0;
                 higherIndex < carrierIndex;
                 ++higherIndex)
            {
                const auto &higher = scene.carriers[higherIndex];
                if (higher.displayId == particle.displayId &&
                    isFinite(higher.bounds) &&
                    higher.bounds.contains(candidatePoint))
                {
                    occluded = true;
                    break;
                }
            }
            if (occluded)
                continue;

            earliestHit = hitFraction;
            hitPosition = candidatePoint;
            hitCarrierId = carrier.id;
            hitOwnerWindowId = carrier.ownerWindowId;
        }
    }

    if (std::isfinite(earliestHit) &&
        (!crossing.crossed || earliestHit <= crossing.fraction))
    {
        particle.position = {hitPosition.x,
                             hitPosition.y - particle.radius};
        particle.previousPosition = particle.position;
        particle.landed = true;
        particle.supportCarrierId = hitCarrierId;
        particle.supportOwnerWindowId = hitOwnerWindowId;
        particle.supportHidden = false;
        return;
    }

    if (crossing.crossed)
    {
        for (const auto &transition : scene.displayTransitions)
        {
            if (!(transition.sourceDisplayId == particle.displayId) ||
                transition.sourceEdge != crossing.edge ||
                transition.sourceEdgeRange.empty() ||
                transition.targetEdgeRange.empty() ||
                !isFinite(transition.sourceEdgeRange) ||
                !isFinite(transition.targetEdgeRange) ||
                !transformIsFinite(transition.sourceLocalToTargetLocal))
            {
                continue;
            }

            const float sourceAlong =
                edgeCoordinate(crossing.edge, crossing.point);
            if (!transition.sourceEdgeRange.contains(sourceAlong))
                continue;

            const DisplaySnapshot *target =
                findDisplay(transition.targetDisplayId);
            if (target == nullptr)
                continue;

            const Vec2 mappedCrossing =
                transition.sourceLocalToTargetLocal.apply(crossing.point);
            if (!isFinite(mappedCrossing) ||
                !pointIsOnEdge(mappedCrossing,
                               transition.targetEdge,
                               target->logicalSize) ||
                !transition.targetEdgeRange.contains(
                    edgeCoordinate(transition.targetEdge, mappedCrossing)))
            {
                continue;
            }

            Vec2 mappedPosition =
                transition.sourceLocalToTargetLocal.apply(proposedPosition);
            if (!isFinite(mappedPosition))
                break;
            Vec2 targetPreviousPosition = mappedCrossing;
            insetCrossing(targetPreviousPosition,
                          transition.targetEdge,
                          target->logicalSize);
            clampInsideFromEdge(mappedPosition,
                                transition.targetEdge,
                                target->logicalSize);
            particle.displayId = target->id;
            particle.previousPosition = targetPreviousPosition;
            particle.position = mappedPosition;
            return;
        }

        // A physical gap or exterior edge is not a wrap seam.
        respawnParticle(particle, display);
        return;
    }

    // An initialization/respawn point above the top edge enters the display
    // normally. It is neither an exterior exit nor a transition candidate.
    if (particle.previousPosition.y < 0.0f)
    {
        if (particle.position.y >= display.logicalSize.height)
            respawnParticle(particle, display);
        return;
    }

    // Particles may legitimately spawn in the horizontal margin. Preserve the
    // M2 spawn band without interpreting that initial outside point as a seam
    // crossing.
    if (particle.position.y > display.logicalSize.height)
    {
        respawnParticle(particle, display);
        return;
    }
    if (particle.position.x > display.logicalSize.width + kSpawnMargin)
        particle.position.x = -kSpawnMargin;
    if (particle.position.x < -kSpawnMargin)
        particle.position.x = display.logicalSize.width + kSpawnMargin;
}

void SnowSimulation::step(const TrackedScene &scene)
{
    reconcileDisplayTopology(scene);
    if (activeDisplays_.empty())
        return;

    applyTopologyRebalanceStep();
    ++tickCount_;
    for (auto &particle : particles_)
    {
        const DisplaySnapshot *display = findDisplay(particle.displayId);
        if (display == nullptr)
            continue;

        if (!particleIsValid(particle))
        {
            respawnParticle(particle, *display);
            continue;
        }

        if (particle.landed)
        {
            const bool windowOwned =
                particle.supportOwnerWindowId.value != 0U;
            const WindowSnowSupportSnapshot *windowSupport =
                windowOwned
                    ? windowSnowSupportFor(
                          particle.supportOwnerWindowId,
                          particle.displayId,
                          scene)
                    : nullptr;
            if (windowOwned)
            {
                if (!windowOwnerRemainsLive(
                        particle.supportOwnerWindowId, scene) ||
                    windowSupport == nullptr ||
                    windowSupport->state ==
                        WindowSnowSupportState::ineligible)
                {
                    releaseSupport(particle);
                    continue;
                }
                if (windowSupport->state ==
                        WindowSnowSupportState::eligibleOccluded ||
                    windowSupport->state ==
                        WindowSnowSupportState::eligibleSuppressed)
                {
                    // The exact owner/display pair remains eligible, but its
                    // top is deliberately unavailable.  Keep the old support
                    // dormant and unmelted until that same pair becomes
                    // visible.  A carrier belonging to another display is
                    // irrelevant and is never scanned as a proxy.
                    particle.supportHidden = true;
                    particle.previousPosition = particle.position;
                    continue;
                }
            }

            const CarrierSurface *support = boundSupportingCarrier(
                particle, scene);
            if (support == nullptr)
            {
                // An eligible-visible pair whose stable carrier or owning
                // half-open x span changed is a real move/contraction, not
                // occlusion.  Ownerless System/ground removal also releases.
                releaseSupport(particle);
                continue;
            }

            particle.position.y = support->bounds.top - particle.radius;
            particle.previousPosition = particle.position;
            particle.supportHidden = false;

            particle.life -= kMeltLifePerSecond * kFixedStepSeconds;
            if (particle.life <= 0.0f)
            {
                respawnParticle(particle, *display);
                continue;
            }
            particle.radius = particle.maximumRadius * particle.life;
            particle.position.y = support->bounds.top - particle.radius;
            particle.previousPosition = particle.position;
            continue;
        }

        applyAirborneStep(particle, *display, scene);
    }
}

RenderFrame SnowSimulation::buildRenderFrame(DisplayId displayId) const
{
    RenderFrame frame;
    frame.displayId = displayId;
    frame.simulationTick = tickCount_;

    const DisplaySnapshot *display = findDisplay(displayId);
    if (display == nullptr)
        return frame;

    frame.logicalSize = display->logicalSize;
    frame.pixelSize = display->pixelSize;
    frame.devicePixelsPerLogicalUnit =
        display->devicePixelsPerLogicalUnit;
    frame.particles.reserve(particles_.size());
    for (const auto &particle : particles_)
    {
        if (!(particle.displayId == displayId) ||
            !particleIsValid(particle) || particle.supportHidden ||
            particle.radius <= 0.1f)
        {
            continue;
        }

        Vec2 renderCenter = particle.position;
        if (particle.landed)
        {
            renderCenter.y +=
                particle.radius * kLandedRenderCenterInsetRatio;
        }
        frame.particles.push_back({renderCenter,
                                   particle.radius,
                                   0.8f * particle.life,
                                   particle.visualVariant});
    }
    return frame;
}

SimulationStats SnowSimulation::stats() const noexcept
{
    SimulationStats result;
    result.particleCount = particles_.size();
    result.tickCount = tickCount_;
    result.seed = seed_;
    for (const auto &particle : particles_)
    {
        if (particle.landed)
            ++result.landedCount;
        if (!particleIsValid(particle))
            ++result.invalidParticleCount;
    }
    return result;
}

}  // namespace yuki
