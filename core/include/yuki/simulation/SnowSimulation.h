#pragma once

#include "yuki/config/SnowConfig.h"
#include "yuki/render/RenderFrame.h"
#include "yuki/scene/SceneTypes.h"
#include "yuki/simulation/DeterministicRng.h"

#include <cstddef>
#include <cstdint>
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
        std::uint32_t visualVariant  = 0;
    };

    [[nodiscard]] const DisplaySnapshot *
    selectDisplay(const TrackedScene &scene) const noexcept;
    void adoptSceneDisplay(const TrackedScene &scene);
    void populateInitialParticles();
    void synchronizeParticleCount();
    void initializeParticle(Particle &particle);
    void respawnParticle(Particle &particle);
    [[nodiscard]] bool particleIsValid(const Particle &particle) const noexcept;
    [[nodiscard]] const CarrierSurface *
    supportingCarrier(const Particle &particle,
                      const TrackedScene &scene) const noexcept;
    void applyAirborneStep(Particle &particle, const TrackedScene &scene);

    SnowConfig       config_;
    std::uint32_t    seed_ = kDefaultSeed;
    DeterministicRng random_;
    std::vector<Particle> particles_;
    DisplayId        activeDisplayId_;
    Size             activeDisplaySize_;
    bool             hasActiveDisplay_ = false;
    std::uint64_t    tickCount_ = 0;
};

}  // namespace yuki
