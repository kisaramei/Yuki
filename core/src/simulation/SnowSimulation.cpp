#include "yuki/simulation/SnowSimulation.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace yuki
{
namespace
{
constexpr float kSpawnMargin = 300.0f;
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr float kPointerInteractionRadius = 100.0f;
constexpr float kPointerForcePerSecond = 600.0f;
constexpr float kMeltLifePerSecond = 0.15f;
constexpr float kSupportTolerance = 10.0f;
constexpr float kUnsupportedNudge = 2.0f;
constexpr float kStateTolerance = 0.0001f;

[[nodiscard]] bool isUsableDisplay(const DisplaySnapshot &display) noexcept
{
    return isFinite(display.logicalSize) && display.logicalSize.width > 0.0f &&
           display.logicalSize.height > 0.0f;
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
    tickCount_ = 0;
    hasActiveDisplay_ = false;
    activeDisplayId_ = {};
    activeDisplaySize_ = {};
    adoptSceneDisplay(scene);
    populateInitialParticles();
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
    synchronizeParticleCount();
}

const DisplaySnapshot *
SnowSimulation::selectDisplay(const TrackedScene &scene) const noexcept
{
    if (hasActiveDisplay_)
    {
        for (const auto &display : scene.displays)
        {
            if (display.id == activeDisplayId_ && isUsableDisplay(display))
                return &display;
        }
    }

    for (const auto &display : scene.displays)
    {
        if (isUsableDisplay(display))
            return &display;
    }
    return nullptr;
}

void SnowSimulation::adoptSceneDisplay(const TrackedScene &scene)
{
    const DisplaySnapshot *display = selectDisplay(scene);
    if (display == nullptr)
    {
        particles_.clear();
        hasActiveDisplay_ = false;
        activeDisplayId_ = {};
        activeDisplaySize_ = {};
        return;
    }

    if (!hasActiveDisplay_ || !(display->id == activeDisplayId_))
    {
        particles_.clear();
        activeDisplayId_ = display->id;
        hasActiveDisplay_ = true;
    }
    activeDisplaySize_ = display->logicalSize;
}

void SnowSimulation::synchronizeParticleCount()
{
    if (!hasActiveDisplay_)
        return;

    const std::size_t desired = static_cast<std::size_t>(config_.flakeCount);
    if (desired < particles_.size())
    {
        particles_.resize(desired);
        return;
    }

    const std::size_t previous = particles_.size();
    particles_.resize(desired);
    for (std::size_t index = previous; index < particles_.size(); ++index)
        respawnParticle(particles_[index]);
}

void SnowSimulation::populateInitialParticles()
{
    if (!hasActiveDisplay_)
        return;

    particles_.resize(static_cast<std::size_t>(config_.flakeCount));
    for (auto &particle : particles_)
        initializeParticle(particle);
}

void SnowSimulation::initializeParticle(Particle &particle)
{
    particle = {};
    particle.displayId = activeDisplayId_;
    particle.position.x = random_.uniform(0.0f, activeDisplaySize_.width);
    const float initialHeight = std::max(activeDisplaySize_.height, 5.0f);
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

void SnowSimulation::respawnParticle(Particle &particle)
{
    particle = {};
    particle.displayId = activeDisplayId_;
    particle.position.x = random_.uniform(
        -kSpawnMargin, activeDisplaySize_.width + kSpawnMargin);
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
    return isFinite(particle.previousPosition) && isFinite(particle.position) &&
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

const CarrierSurface *
SnowSimulation::supportingCarrier(const Particle &particle,
                                  const TrackedScene &scene) const noexcept
{
    for (const auto &carrier : scene.carriers)
    {
        if (!(carrier.displayId == particle.displayId) ||
            !isFinite(carrier.bounds) || carrier.bounds.empty())
            continue;

        if (carrier.bounds.contains(particle.position))
        {
            if (std::fabs(particle.position.y - carrier.bounds.top) <
                kSupportTolerance)
                return carrier.canCarrySnow ? &carrier : nullptr;
            return nullptr;
        }
    }
    return nullptr;
}

void SnowSimulation::applyAirborneStep(Particle &particle,
                                       const TrackedScene &scene)
{
    particle.previousPosition = particle.position;

    if (config_.pointerInteractionEnabled && scene.pointer.valid &&
        scene.pointer.moving &&
        scene.pointer.displayId == particle.displayId &&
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
            // Preserve the legacy engine's intentional extra horizontal push.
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
    float earliestHit = std::numeric_limits<float>::infinity();
    Vec2 hitPosition = proposedPosition;

    const float verticalTravel =
        proposedPosition.y - particle.previousPosition.y;
    if (verticalTravel > 0.0f)
    {
        for (std::size_t carrierIndex = 0;
             carrierIndex < scene.carriers.size();
             ++carrierIndex)
        {
            const auto &carrier = scene.carriers[carrierIndex];
            if (!carrier.canCarrySnow ||
                !(carrier.displayId == particle.displayId) ||
                !isFinite(carrier.bounds) || carrier.bounds.empty())
                continue;

            const float top = carrier.bounds.top;
            // M2 retains the legacy overlay's 0-based vertical collision
            // viewport. In particular, a desktop-global carrier above y=0 is
            // not translated into view here; that coordinate fix belongs to
            // the per-display M3 adapter.
            if (top < 0.0f || top >= activeDisplaySize_.height)
                continue;
            if (particle.previousPosition.y > top || proposedPosition.y < top)
                continue;

            const float hitFraction =
                (top - particle.previousPosition.y) / verticalTravel;
            if (hitFraction < 0.0f || hitFraction > 1.0f ||
                hitFraction >= earliestHit)
                continue;

            const float hitX = particle.previousPosition.x +
                               (proposedPosition.x -
                                particle.previousPosition.x) *
                                   hitFraction;
            if (hitX < carrier.bounds.left || hitX >= carrier.bounds.right)
                continue;

            // Preserve the legacy M2 contract: input order is front-to-back,
            // and any earlier rectangle occludes a later landing point. A
            // richer occlusion role and visible-surface splitting belong to
            // M4, so they are deliberately not represented here.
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
        }
    }

    if (std::isfinite(earliestHit))
    {
        particle.position = hitPosition;
        particle.landed = true;
        particle.life = 1.0f;
    }

    if (particle.position.y > activeDisplaySize_.height)
    {
        respawnParticle(particle);
        return;
    }

    if (particle.position.x > activeDisplaySize_.width + kSpawnMargin)
        particle.position.x = -kSpawnMargin;
    if (particle.position.x < -kSpawnMargin)
        particle.position.x = activeDisplaySize_.width + kSpawnMargin;
}

void SnowSimulation::step(const TrackedScene &scene)
{
    adoptSceneDisplay(scene);
    synchronizeParticleCount();
    if (!hasActiveDisplay_)
        return;

    ++tickCount_;
    for (auto &particle : particles_)
    {
        if (!particleIsValid(particle))
        {
            respawnParticle(particle);
            continue;
        }

        if (particle.landed)
        {
            if (supportingCarrier(particle, scene) == nullptr)
            {
                particle.landed = false;
                particle.position.y += kUnsupportedNudge;
                particle.previousPosition = particle.position;
                continue;
            }

            particle.life -= kMeltLifePerSecond * kFixedStepSeconds;
            if (particle.life <= 0.0f)
            {
                respawnParticle(particle);
                continue;
            }
            particle.radius = particle.maximumRadius * particle.life;
            particle.previousPosition = particle.position;
            continue;
        }

        applyAirborneStep(particle, scene);
    }
}

RenderFrame SnowSimulation::buildRenderFrame(DisplayId displayId) const
{
    RenderFrame frame;
    frame.displayId = displayId;
    frame.simulationTick = tickCount_;

    if (!hasActiveDisplay_ || !(displayId == activeDisplayId_))
        return frame;

    frame.logicalSize = activeDisplaySize_;
    frame.particles.reserve(particles_.size());
    for (const auto &particle : particles_)
    {
        if (!particleIsValid(particle) || particle.radius <= 0.1f)
            continue;

        frame.particles.push_back({particle.position,
                                   particle.radius,
                                   0.8f * (particle.landed ? particle.life
                                                           : 1.0f),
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
