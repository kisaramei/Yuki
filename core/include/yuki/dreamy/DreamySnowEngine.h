#pragma once

#include "yuki/dreamy/DreamySnowConfig.h"
#include "yuki/scene/SceneTypes.h"
#include "yuki/simulation/DeterministicRng.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace yuki
{

struct DreamyBokehInstance
{
    Vec2         center;
    float        radius         = 0.0f;
    float        opacity        = 1.0f;
    float        angleRadians   = 0.0f;
    std::uint8_t colorIndex     = 0;
    bool         isNearLensPuff = false;
    float        aspectX        = 1.0f;
    float        aspectY        = 1.0f;
};

struct DreamyFluffInstance
{
    Vec2         center;
    float        radius        = 0.0f;
    float        opacity       = 1.0f;
    float        glintStrength = 0.0f;
    float        angleRadians  = 0.0f;
    float        stretchX      = 1.0f;
    float        squashY       = 1.0f;
    std::uint8_t variant       = 0;
    bool         isStarDust    = false;
};

struct DreamyCrystalInstance
{
    Vec2         center;
    float        radius          = 0.0f;
    float        angleRadians    = 0.0f;
    float        tiltScale       = 1.0f;
    float        opacity         = 1.0f;
    float        shimmerStrength = 0.0f;
    std::uint8_t variant         = 0;
    float        tiltScaleY      = 1.0f;
};

struct DreamyAvalancheInstance
{
    Vec2         center;
    float        radius  = 1.2f;
    float        opacity = 1.0f;
    std::uint8_t shade   = 220;
    bool         isMist  = false;
};

struct DreamySandBand
{
    float                     originY    = 0.0f;
    float                     cellDip    = 2.0f;
    std::uint32_t             gridWidth  = 0;
    std::uint32_t             gridHeight = 0;
    std::uint64_t             revision   = 0;
    std::vector<std::uint8_t> cells;
    bool                      isEmpty = false;
};

struct DreamyRoofPile
{
    WindowId                  windowId;
    float                     leftDip    = 0.0f;
    float                     baseYDip   = 0.0f;
    float                     cellDip    = 2.0f;
    std::uint32_t             gridWidth  = 0;
    std::uint32_t             gridHeight = 0;
    std::uint64_t             revision   = 0;
    std::vector<Range>        visibleSpans;
    std::vector<float>        visibleSpanHeights;
    std::vector<std::uint8_t> cells;
};

struct DreamyRenderFrame
{
    DisplayId                            displayId;
    Size                                 logicalSize;
    Size                                 pixelSize;
    Vec2                                 devicePixelsPerLogicalUnit{1.0f, 1.0f};
    DreamyPalette                        palette                = DreamyPalette::twilightSnowscape;
    bool                                 useLightBackdropContrast = false;
    std::uint64_t                        simulationTick         = 0;
    bool                                 showDisplayDebugOverlay = false;
    std::vector<DreamyBokehInstance>     bokeh;
    std::vector<DreamyFluffInstance>     fluffs;
    std::vector<DreamyCrystalInstance>   crystals;
    std::vector<DreamyAvalancheInstance> avalanche;
    DreamySandBand                       bottomSand;
    std::vector<DreamyRoofPile>          roofPiles;
    std::vector<Rect>                    windowMasks;
};

struct DreamyEngineStats
{
    std::size_t   displayCount       = 0;
    std::size_t   airborneFlakeCount = 0;
    std::size_t   sandGrainCount     = 0;
    std::size_t   roofGrainCount     = 0;
    std::size_t   avalancheCount     = 0;
    std::uint64_t tickCount          = 0;
};

class DreamySnowEngine
{
  public:
    static constexpr std::uint32_t kDefaultSeed      = 0x59324B53U;
    static constexpr float         kFixedStepSeconds = 1.0f / 60.0f;
    static constexpr float         kSandCellDip      = 2.0f;
    static constexpr std::uint32_t kBottomBandRows   = 144U; // Up to 288 DIP snowbank
    static constexpr std::uint32_t kRoofBandRows     = 30U;  // Up to 60 DIP window roof snow

    explicit DreamySnowEngine(std::uint32_t seed = kDefaultSeed);
    ~DreamySnowEngine();

    DreamySnowEngine(DreamySnowEngine &&) noexcept;
    DreamySnowEngine &operator=(DreamySnowEngine &&) noexcept;
    DreamySnowEngine(const DreamySnowEngine &)            = delete;
    DreamySnowEngine &operator=(const DreamySnowEngine &) = delete;

    void setSeed(std::uint32_t seed) noexcept;
    [[nodiscard]] std::uint32_t seed() const noexcept;

    void setConfig(const DreamySnowConfig &config);
    [[nodiscard]] const DreamySnowConfig &config() const noexcept;

    void reset(const TrackedScene &scene);
    void clearAccumulatedSnow();
    void reconcileDisplayTopology(const TrackedScene &scene);
    void step(const TrackedScene &scene);

    void buildRenderFrame(DisplayId displayId, DreamyRenderFrame &frame) const;
    [[nodiscard]] DreamyEngineStats stats() const noexcept;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace yuki
