#pragma once

#include "yuki/config/SnowConfig.h"
#include "yuki/render/RenderFrame.h"
#include "yuki/scene/SceneTypes.h"
#include "yuki/simulation/DeterministicRng.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace yuki
{

struct SimulationStats
{
    std::size_t   particleCount        = 0;
    std::size_t   landedCount          = 0;
    std::size_t   invalidParticleCount = 0;
    std::uint64_t tickCount            = 0;
    std::uint32_t seed                 = 0;
};

class SnowSimulation
{
  public:
    static constexpr std::uint32_t kDefaultSeed = 0x594B4931U;
    static constexpr float         kFixedStepSeconds = 1.0f / 60.0f;

    explicit SnowSimulation(std::uint32_t seed = kDefaultSeed);

    // Set the seed before reset() to make initialization and all later
    // respawns reproducible. Existing particles are not rewritten.
    void setSeed(std::uint32_t seed) noexcept;
    [[nodiscard]] std::uint32_t seed() const noexcept { return seed_; }

    void reset(const TrackedScene &scene);
    void reset(std::uint32_t       seed,
               const TrackedScene &scene,
               const SnowConfig   &config);

    void setConfig(const SnowConfig &config);
    [[nodiscard]] const SnowConfig &config() const noexcept { return config_; }

    // Reconciles display add/remove/resize metadata without advancing
    // physics. Platform topology notifications use this entry point so the
    // fixed-step scheduler remains the only owner of simulation time.
    void reconcileDisplayTopology(const TrackedScene &scene);

    // Advances exactly one 1/60-second fixed step. Pointer movement is read
    // from the scene and is deliberately not consumed by this call.
    void step(const TrackedScene &scene);

    [[nodiscard]] RenderFrame buildRenderFrame(DisplayId displayId) const;
    [[nodiscard]] SimulationStats stats() const noexcept;

  private:
    struct Particle
    {
        DisplayId displayId;
        Vec2      previousPosition;
        Vec2      position;
        float     fallSpeedPerSecond = 0.0f;
        float     radius             = 0.0f;
        float     maximumRadius      = 0.0f;
        float     phase              = 0.0f;
        float     life               = 1.0f;
        bool      landed             = false;
        CarrierId supportCarrierId;
        WindowId  supportOwnerWindowId;
        bool      supportHidden      = false;
        std::uint32_t visualVariant  = 0;
    };

    struct DisplayQuota
    {
        DisplayId  displayId;
        std::size_t particleCount = 0;
    };

    [[nodiscard]] static std::vector<DisplaySnapshot>
    canonicalDisplays(std::span<const DisplaySnapshot> displays);
    [[nodiscard]] static std::vector<DisplayQuota>
    allocateDisplayQuotas(std::span<const DisplaySnapshot> displays,
                          std::size_t                      particleCount);
    [[nodiscard]] const DisplaySnapshot *
    findDisplay(DisplayId displayId) const noexcept;
    void reconcileDisplays(const TrackedScene &scene);
    void beginTopologyRebalance();
    void applyTopologyRebalanceStep();
    void synchronizeParticleDistribution(bool initialPopulation = false);
    void initializeParticle(Particle              &particle,
                            const DisplaySnapshot &display);
    void respawnParticle(Particle              &particle,
                         const DisplaySnapshot &display);
    [[nodiscard]] bool particleIsValid(const Particle &particle) const noexcept;
    [[nodiscard]] const CarrierSurface *boundSupportingCarrier(
        const Particle &particle,
        const TrackedScene &scene) const noexcept;
    [[nodiscard]] static bool windowOwnerRemainsLive(
        WindowId ownerWindowId,
        const TrackedScene &scene) noexcept;
    [[nodiscard]] static bool windowOwnerHasCarrier(
        WindowId ownerWindowId,
        const TrackedScene &scene) noexcept;
    [[nodiscard]] static bool displaySuppressesWindowCarriers(
        DisplayId displayId,
        const TrackedScene &scene) noexcept;
    static void releaseSupport(Particle &particle) noexcept;
    void applyAirborneStep(Particle              &particle,
                           const DisplaySnapshot &display,
                           const TrackedScene     &scene);

    SnowConfig       config_;
    std::uint32_t    seed_ = kDefaultSeed;
    DeterministicRng random_;
    std::vector<Particle> particles_;
    std::vector<DisplaySnapshot> activeDisplays_;
    std::vector<DisplayQuota> topologyTargetQuotas_;
    std::size_t topologyRebalanceStepsRemaining_ = 0;
    std::size_t topologyRebalanceMovesCompleted_ = 0;
    std::uint64_t    tickCount_ = 0;
};

}  // namespace yuki
