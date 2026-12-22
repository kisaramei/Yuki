#include "yuki/dreamy/DreamySnowEngine.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace yuki
{
namespace
{
constexpr float kTwoPi                = 6.28318530718f;
constexpr float kSpawnMarginDip       = 36.0f;
constexpr float kWindowCornerInsetDip = 9.5f;  // Win11 ~8-9 DIP rounded top corners
constexpr float kAvalancheGravity     = 1120.0f;
constexpr float kAvalancheMaxSpeedY   = 680.0f;
constexpr float kPointerBaseRadius    = 58.0f;
constexpr float kPointerBrushRadius   = 22.0f;
constexpr std::size_t kMaxAvalanchePerDisplay = 24000U;

[[nodiscard]] std::uint32_t mixHash(std::uint32_t x) noexcept
{
    x ^= x >> 16U;
    x *= 0x7feb352dU;
    x ^= x >> 15U;
    x *= 0x846ca68bU;
    x ^= x >> 16U;
    return x;
}

[[nodiscard]] float smoothstep01(float t) noexcept
{
    const float c = std::clamp(t, 0.0f, 1.0f);
    return c * c * (3.0f - 2.0f * c);
}

struct WindSample
{
    float vx = 0.0f;
    float vy = 0.0f;
};

// 2D Long-Breathing Coherent Spatial Wind Field W(x, y, t):
// - Locks primary wind direction (zero rapid left-right reversals)
// - Breathes gently in speed over ~34..58s winter-night cycles
// - Uses screen-wide spatial wavelengths (~7400+ DIP) so falling snow traces
//   graceful diagonal arcs instead of S-curve wiggling
[[nodiscard]] WindSample sampleSpatialWind(float x,
                                           float y,
                                           float timeSec,
                                           float windStrength) noexcept
{
    const float absW = std::fabs(windStrength);
    if (absW < 0.03f)
    {
        // True calm air: balanced ~380-DIP 2D micro-convection eddies with zero net screen-wide drift
        const float eddyA  = x * 0.0165f + y * 0.0110f + timeSec * 0.42f;
        const float eddyB  = x * 0.0115f - y * 0.0145f - timeSec * 0.31f + 1.7f;
        const float calmVx = std::sin(eddyA) * 1.35f + std::cos(eddyB) * 0.95f;
        const float calmVy = std::cos(eddyA * 0.8f) * 1.4f;
        return {calmVx, calmVy};
    }

    const float slowBreath = std::clamp(
        0.50f + 0.32f * std::sin(timeSec * 0.185f) +
            0.18f * std::cos(timeSec * 0.108f + 0.7f),
        0.0f,
        1.0f);
    const float gustMul = 0.56f + 0.80f * slowBreath; // [0.56, 1.36]

    const float dir      = windStrength >= 0.0f ? 1.0f : -1.0f;
    const float basePeak = absW * 42.0f + std::min(absW * 36.0f, 6.5f);
    const float macroVx  = dir * basePeak * gustMul;

    const float wavePhase =
        x * 0.00085f + y * 0.00065f - timeSec * 0.085f;
    const float spatialMod =
        std::sin(wavePhase) * (2.4f + absW * 5.2f) +
        std::cos(wavePhase * 0.55f - timeSec * 0.052f) * 1.6f;

    float totalVx = macroVx + spatialMod;
    if (absW >= 0.05f)
    {
        if (windStrength > 0.0f)
            totalVx = std::max(2.2f, totalVx);
        else
            totalVx = std::min(-2.2f, totalVx);
    }

    const float liftY = std::sin(wavePhase * 0.9f + 0.6f) * 3.2f;
    return {totalVx, liftY};
}

// Capsule segment distance so fast mouse flicks slice a continuous wake without skipping flakes!
void applyMouseAirWake(const Vec2 &prevPtr,
                       const Vec2 &curPtr,
                       const Vec2 &ptrVel,
                       float       dt,
                       float       depthMul,
                       const Vec2 &pos,
                       Vec2       &vel) noexcept
{
    const Vec2  ab  = curPtr - prevPtr;
    const float ab2 = ab.x * ab.x + ab.y * ab.y;
    float       t   = 0.0f;
    if (ab2 > 0.25f)
    {
        const Vec2 ap = pos - prevPtr;
        t = std::clamp((ap.x * ab.x + ap.y * ab.y) / ab2, 0.0f, 1.0f);
    }
    const Vec2  closest = {prevPtr.x + ab.x * t, prevPtr.y + ab.y * t};
    const Vec2  delta   = pos - closest;
    const float d2      = delta.x * delta.x + delta.y * delta.y;

    const float speed = std::hypot(ptrVel.x, ptrVel.y);
    const float radius =
        std::clamp(kPointerBaseRadius + speed * 0.055f, kPointerBaseRadius, 148.0f);
    if (d2 >= radius * radius)
        return;

    const float d       = std::sqrt(std::max(d2, 0.5f));
    const Vec2  dir     = (d2 > 0.5f) ? Vec2{delta.x / d, delta.y / d}
                                      : Vec2{0.0f, -1.0f};
    const float falloff = std::pow(1.0f - d / radius, 1.35f);
    const float radialPush =
        (250.0f + std::min(1250.0f, speed * 0.92f)) * falloff * depthMul;

    vel.x += (dir.x * radialPush +
              std::clamp(ptrVel.x * 0.36f, -380.0f, 380.0f) * falloff *
                  depthMul) *
             dt;
    vel.y += (dir.y * radialPush * 0.55f +
              std::clamp(ptrVel.y * 0.24f, -280.0f, 280.0f) * falloff *
                  depthMul) *
             dt;
}

[[nodiscard]] std::uint8_t makeGrainShade(DeterministicRng &rng,
                                          bool              sparkleBias = false) noexcept
{
    if (sparkleBias || rng.uniform(0.0f, 1.0f) < 0.12f)
    {
        return static_cast<std::uint8_t>(
            std::clamp(static_cast<int>(rng.uniform(238.0f, 255.0f)), 238, 255));
    }
    return static_cast<std::uint8_t>(
        std::clamp(static_cast<int>(rng.uniform(1.0f, 236.0f)), 1, 236));
}

struct BokehParticle
{
    Vec2         pos;
    Vec2         vel;
    float        radius         = 20.0f;
    float        speedY         = 14.0f;
    float        driftX         = 0.0f;
    float        lastVx         = 0.0f;
    float        aeroFactor     = 1.0f;
    float        opacity        = 1.0f;
    float        phase          = 0.0f;
    float        retireAlpha    = 1.0f;
    float        retireRate     = 1.0f;
    float        aspectX        = 1.0f;
    float        aspectY        = 1.0f;
    std::uint8_t colorIndex     = 0;
    bool         isNearLensPuff = false;
    bool         retiring       = false;
};

struct FluffParticle
{
    Vec2         prevPos;
    Vec2         pos;
    Vec2         vel;
    float        lastVx       = 0.0f;
    float        aeroFactor   = 1.0f;
    float        radius       = 3.2f;
    float        depth        = 1.0f;
    float        baseOpacity  = 1.0f;
    float        baseSpeedY   = 46.0f;
    float        swayFreq     = 1.8f;
    float        phase        = 0.0f;
    float        flutterPhase = 0.0f;
    float        flutterSpeed = 1.6f;
    float        stretchX     = 1.0f;
    float        settleAlpha  = 1.0f;
    float        settleLimitY = 0.0f;
    float        retireAlpha  = 1.0f;
    float        retireRate   = 1.0f;
    float        glideAmp     = 0.0f;
    float        rollPhase    = 0.0f;
    bool         settling     = false;
    bool         retiring     = false;
    bool         hasGlint     = false;
    bool         isStarDust   = false;
    std::uint8_t variant      = 0;
};

struct CrystalParticle
{
    Vec2         prevPos;
    Vec2         pos;
    Vec2         vel;
    float        lastVx       = 0.0f;
    float        aeroFactor   = 1.0f;
    float        radius       = 10.5f;
    float        baseSpeedY   = 32.0f;
    float        angle        = 0.0f;
    float        spinSpeed    = 0.4f;
    float        flutterPhase = 0.0f;
    float        flutterSpeed = 2.1f;
    float        settleAlpha  = 1.0f;
    float        settleLimitY = 0.0f;
    float        retireAlpha  = 1.0f;
    float        retireRate   = 1.0f;
    float        glideAmp     = 0.0f;
    float        rollPhase    = 0.0f;
    bool         settling     = false;
    bool         retiring     = false;
    bool         autorotate   = false;
    std::uint8_t variant      = 0;
};

struct AvalancheParticle
{
    Vec2         pos;
    Vec2         vel;
    float        delay  = 0.0f;
    float        life   = 1.0f;
    float        radius = 1.2f;
    std::uint8_t shade  = 210;
    bool         isMist = false;
};

struct RoofSurface
{
    WindowId                  windowId;
    float                     leftDip    = 0.0f;
    float                     rightDip   = 0.0f;
    float                     topDip     = 0.0f;
    std::uint32_t             cols       = 0;
    std::uint32_t             rows       = DreamySnowEngine::kRoofBandRows;
    std::uint32_t             topUsedRow = DreamySnowEngine::kRoofBandRows;
    std::uint64_t             revision   = 0;
    bool                      dormant    = false;
    bool                      seenInStep = false;
    std::vector<Range>        visibleSpans;
    std::vector<float>        visibleSpanHeights;
    std::vector<Range>        mergedVisibleSpans;
    std::vector<std::uint8_t> cells;

    [[nodiscard]] bool spanContainsX(float x) const noexcept
    {
        const auto &spans =
            mergedVisibleSpans.empty() ? visibleSpans : mergedVisibleSpans;
        for (const Range &span : spans)
        {
            if (x >= span.begin && x < span.end)
                return true;
        }
        return false;
    }

    [[nodiscard]] float minDistToSpanEdge(float x) const noexcept
    {
        float       best  = 0.0f;
        const auto &spans =
            mergedVisibleSpans.empty() ? visibleSpans : mergedVisibleSpans;
        for (const Range &span : spans)
        {
            if (x >= span.begin && x < span.end)
            {
                best = std::max(best, std::min(x - span.begin, span.end - x));
            }
        }
        return best;
    }

    [[nodiscard]] float heightLimitAtX(float x) const noexcept
    {
        for (std::size_t i = 0; i < visibleSpans.size(); ++i)
        {
            const Range &span = visibleSpans[i];
            if (x >= span.begin && x < span.end)
            {
                return i < visibleSpanHeights.size() ? visibleSpanHeights[i]
                                                     : 1.0e6f;
            }
        }
        return 0.0f;
    }

    [[nodiscard]] std::uint32_t columnStackHeight(std::uint32_t gx) const noexcept
    {
        if (gx >= cols)
            return 0U;
        for (std::uint32_t gy = topUsedRow; gy < rows; ++gy)
        {
            if (cells[static_cast<std::size_t>(gy) * cols + gx] != 0U)
                return rows - gy;
        }
        return 0U;
    }

    [[nodiscard]] std::uint32_t allowedRowsAtColumn(
        std::uint32_t gx,
        std::uint32_t maxRoofRows) const noexcept
    {
        if (gx >= cols || maxRoofRows == 0U)
            return 0U;
        const float x =
            leftDip + (static_cast<float>(gx) + 0.5f) * DreamySnowEngine::kSandCellDip;
        const float edgeDist = minDistToSpanEdge(x);
        if (edgeDist <= 0.5f)
            return 0U;

        // Anti-aliasing micro-pillow continuous height profile in physical DIP coordinates
        const float xRel = x - leftDip;
        const std::uint32_t hSeed = mixHash(
            static_cast<std::uint32_t>(windowId.value ^ (windowId.value >> 32U)));
        const float p1 = static_cast<float>(hSeed & 0xFFU) * 0.0245f;
        const float p2 = static_cast<float>((hSeed >> 8U) & 0xFFU) * 0.0245f;
        const float p3 = static_cast<float>((hSeed >> 16U) & 0xFFU) * 0.0245f;

        const float wave =
            0.76f + 0.11f * std::sin(xRel * 0.075f + p1) +
            0.08f * std::cos(xRel * 0.165f - p2) +
            0.05f * std::sin(xRel * 0.310f + p3);
        const float taper = smoothstep01(edgeDist / 16.0f);
        const float maxHeightRows =
            std::max(0.0f, heightLimitAtX(x)) / DreamySnowEngine::kSandCellDip;
        const float eff = std::min(maxHeightRows,
                                   static_cast<float>(maxRoofRows) *
                                       std::clamp(wave, 0.54f, 0.98f) * taper);
        return static_cast<std::uint32_t>(std::lround(std::max(0.0f, eff)));
    }

    [[nodiscard]] float surfaceYAtColumn(std::uint32_t gx) const noexcept
    {
        const std::uint32_t h = columnStackHeight(gx);
        return topDip - static_cast<float>(h) * DreamySnowEngine::kSandCellDip;
    }
};

struct WindowMotionState
{
    WindowId windowId;
    float    leftDip     = 0.0f;
    float    rightDip    = 0.0f;
    float    topDip      = 0.0f;
    float    vx          = 0.0f;
    float    vy          = 0.0f;
    float    cooldownSec = 0.0f;
    bool     seenInStep  = false;
};

struct DisplayWorld
{
    DisplaySnapshot                display;
    float                          floorY            = 0.0f;
    std::uint32_t                  sandCols          = 0;
    std::uint32_t                  sandRows          = DreamySnowEngine::kBottomBandRows;
    std::uint32_t                  topUsedRow        = DreamySnowEngine::kBottomBandRows;
    std::uint64_t                  bottomRevision    = 0;
    std::uint32_t                  stepParity        = 0;
    float                          meltBudget         = 0.0f;
    float                          meltStepAccumSec   = 0.0f;
    std::size_t                    targetBokeh        = 0;
    std::size_t                    targetFluffs       = 0;
    std::size_t                    targetCrystals     = 0;
    float                          bokehSpawnBudget   = 0.0f;
    float                          fluffSpawnBudget   = 0.0f;
    float                          crystalSpawnBudget = 0.0f;
    float                          nextFlockProb      = 0.34f;
    Vec2                           prevPointerPos{};
    bool                           hasPrevPointer    = false;
    std::vector<std::uint8_t>      bottomSand;
    std::vector<RoofSurface>       roofs;
    std::vector<WindowMotionState> windowMotions;
    std::vector<BokehParticle>     bokeh;
    std::vector<FluffParticle>     fluffs;
    std::vector<CrystalParticle>   crystals;
    std::vector<AvalancheParticle> avalanche;
    std::vector<Rect>              overhangs;
    std::vector<WindowOverhangRect> overhangRecords;

    [[nodiscard]] std::uint32_t bottomAllowedRowsAtColumn(
        std::uint32_t gx,
        std::uint32_t maxBottomRows) const noexcept
    {
        if (gx >= sandCols || maxBottomRows == 0U)
            return 0U;
        const float xDip =
            (static_cast<float>(gx) + 0.5f) * DreamySnowEngine::kSandCellDip;
        const float widthDip =
            static_cast<float>(sandCols) * DreamySnowEngine::kSandCellDip;
        const float dune =
            0.72f + 0.14f * std::sin(xDip * 0.055f + 0.7f) +
            0.09f * std::cos(xDip * 0.122f - 0.4f) +
            0.05f * std::sin(xDip * 0.240f + 1.3f);
        const float edgeDistDip = std::min(xDip, std::max(0.0f, widthDip - xDip));
        const float edgeTaper   = smoothstep01(edgeDistDip / 22.0f);
        const float eff         = static_cast<float>(maxBottomRows) *
                                  std::clamp(dune, 0.48f, 0.98f) *
                                  (0.55f + 0.45f * edgeTaper);
        return std::max(1U, static_cast<std::uint32_t>(std::lround(eff)));
    }

    [[nodiscard]] float bottomBandOriginY() const noexcept
    {
        return floorY -
               static_cast<float>(sandRows) * DreamySnowEngine::kSandCellDip;
    }

    [[nodiscard]] std::uint32_t bottomStackHeight(std::uint32_t gx) const noexcept
    {
        if (gx >= sandCols)
            return 0U;
        for (std::uint32_t gy = topUsedRow; gy < sandRows; ++gy)
        {
            if (bottomSand[static_cast<std::size_t>(gy) * sandCols + gx] != 0U)
                return sandRows - gy;
        }
        return 0U;
    }

    [[nodiscard]] float bottomSurfaceYAtColumn(std::uint32_t gx) const noexcept
    {
        if (gx >= sandCols)
            return floorY;
        const std::uint32_t h = bottomStackHeight(gx);
        return floorY - static_cast<float>(h) * DreamySnowEngine::kSandCellDip;
    }
};

[[nodiscard]] bool isValidDisplay(const DisplaySnapshot &d) noexcept
{
    return d.id.value != 0U && std::isfinite(d.logicalSize.width) &&
           std::isfinite(d.logicalSize.height) && d.logicalSize.width >= 32.0f &&
           d.logicalSize.height >= 32.0f;
}

[[nodiscard]] float computeFloorY(const DisplaySnapshot &display,
                                  const TrackedScene    &scene) noexcept
{
    float bestFloor = display.logicalSize.height;
    for (const CarrierSurface &carrier : scene.carriers)
    {
        if (!(carrier.displayId == display.id) || !carrier.canCarrySnow ||
            carrier.ownerWindowId.value != 0U || !isFinite(carrier.bounds) ||
            carrier.bounds.empty())
        {
            continue;
        }
        const float h = display.logicalSize.height;
        if (carrier.bounds.top < h - 1.5f &&
            carrier.bounds.top >= h - 96.0f &&
            carrier.bounds.bottom >= h - 4.0f &&
            carrier.bounds.width() >= display.logicalSize.width * 0.35f)
        {
            bestFloor = std::min(bestFloor, carrier.bounds.top);
        }
    }
    return bestFloor;
}

[[nodiscard]] float windowInteriorFade(const std::vector<Rect> &overhangs,
                                       float x, float y) noexcept
{
    constexpr float kTitlebarClearZoneDip = 18.0f;
    constexpr float kEdgeFeatherDip = 24.0f;
    float bestFade = 0.0f;
    for (const Rect &r : overhangs)
    {
        const float top = r.top + kTitlebarClearZoneDip;
        if (r.right - r.left <= 8.0f || r.bottom - top <= 8.0f ||
            x <= r.left || x >= r.right || y <= top || y >= r.bottom)
        {
            continue;
        }

        const float fx = smoothstep01(std::min(x - r.left, r.right - x) /
                                      kEdgeFeatherDip);
        const float fy = smoothstep01(std::min(y - top, r.bottom - y) /
                                      kEdgeFeatherDip);
        bestFade = std::max(bestFade, fx * fy);
        if (bestFade == 1.0f)
            break;
    }
    return bestFade;
}

[[nodiscard]] bool isMaskedByOtherWindow(
    const std::vector<WindowOverhangRect> &overhangs,
    WindowId windowId,
    float x,
    float y) noexcept
{
    for (const WindowOverhangRect &ov : overhangs)
    {
        if (ov.windowId != windowId && x >= ov.bounds.left &&
            x < ov.bounds.right && y >= ov.bounds.top && y < ov.bounds.bottom)
        {
            return true;
        }
    }
    return false;
}

[[nodiscard]] bool columnShadowedBelow(const std::vector<Rect> &overhangs,
                                       float                    x,
                                       float                    y) noexcept
{
    for (const Rect &r : overhangs)
    {
        if (x >= r.left + kWindowCornerInsetDip &&
            x < r.right - kWindowCornerInsetDip && y >= r.top)
        {
            return true;
        }
    }
    return false;
}

}  // namespace

struct DreamySnowEngine::Impl
{
    DreamySnowConfig          config{};
    std::uint32_t             seed = DreamySnowEngine::kDefaultSeed;
    DeterministicRng          rng{DreamySnowEngine::kDefaultSeed};
    std::vector<DisplayWorld> worlds;
    // Keep revisions distinct when a recreated surface reuses its display or window ID.
    std::uint64_t             layerRevision = 0;
    std::uint64_t             tickCount = 0;

    [[nodiscard]] std::uint32_t maxBottomRows() const noexcept
    {
        const auto rows = static_cast<std::uint32_t>(
            std::lround(config.maxPileHeightDip / kSandCellDip));
        return std::clamp(rows, 4U, kBottomBandRows - 4U);
    }

    [[nodiscard]] std::uint32_t maxRoofRows() const noexcept
    {
        const auto rows = static_cast<std::uint32_t>(
            std::lround((config.maxPileHeightDip * 0.38f) / kSandCellDip));
        return std::clamp(rows, 2U, 7U); // ~4..14 DIP delicate continuous titlebar snow cap
    }

    [[nodiscard]] DisplayWorld *findWorld(DisplayId id) noexcept
    {
        for (DisplayWorld &w : worlds)
        {
            if (w.display.id == id)
                return &w;
        }
        return nullptr;
    }

    [[nodiscard]] const DisplayWorld *findWorld(DisplayId id) const noexcept
    {
        for (const DisplayWorld &w : worlds)
        {
            if (w.display.id == id)
                return &w;
        }
        return nullptr;
    }

    [[nodiscard]] bool isTwilightMode() const noexcept
    {
        return config.palette == DreamyPalette::twilightSnowscape;
    }

    [[nodiscard]] bool isSakuraMode() const noexcept
    {
        return config.palette == DreamyPalette::sakuraBlossom;
    }

    [[nodiscard]] float currentTimeSeconds() const noexcept
    {
        return static_cast<float>(tickCount) * DreamySnowEngine::kFixedStepSeconds;
    }

    [[nodiscard]] float targetTwilightFlockRatio() const noexcept
    {
        // 34% organic medium snow flocks at <=100% density, ramping up to 46% at
        // 250% max density so heavy snow feels lush & full like the other palettes!
        return std::clamp(
            0.34f + std::max(0.0f, config.densityScale - 1.0f) * 0.08f,
            0.34f,
            0.46f);
    }

    enum class SpawnPlacement : std::uint8_t
    {
        topEdgeRespawn = 0,
        skyColumnEntry = 1,
    };

    [[nodiscard]] static float bokehTopClear(float radius) noexcept
    {
        return radius * 1.30f + 2.0f;
    }

    [[nodiscard]] static float fluffTopClear(DreamyPalette palette,
                                             float         radius) noexcept
    {
        return (palette == DreamyPalette::twilightSnowscape ? radius * 2.80f
                                                            : radius * 1.20f) +
               2.5f;
    }

    [[nodiscard]] static float crystalTopClear(DreamyPalette palette,
                                               float         radius) noexcept
    {
        return (palette == DreamyPalette::twilightSnowscape ? radius * 1.70f
                                                            : radius * 1.15f) +
               3.0f;
    }

    [[nodiscard]] static float wrapHorizontal(float x,
                                              float xMin,
                                              float xSpan) noexcept
    {
        if (xSpan <= 1.0f)
            return x;
        while (x < xMin)
            x += xSpan;
        while (x > xMin + xSpan)
            x -= xSpan;
        return x;
    }

    void spawnBokeh(BokehParticle &b, const DisplayWorld &w, SpawnPlacement placement)
    {
        b.vel         = {};
        b.aeroFactor  = rng.uniform(0.80f, 1.24f);
        b.retireAlpha = 1.0f;
        b.retireRate  = rng.uniform(0.75f, 1.30f);
        b.aspectX     = 1.0f;
        b.aspectY     = 1.0f;
        b.retiring    = false;
        const float tSec = currentTimeSeconds();

        if (isTwilightMode())
        {
            // Near-camera fast out-of-focus milky snow puffs (true foreground parallax, zero soap-bubble rim!)
            b.isNearLensPuff = true;
            b.radius         = rng.uniform(8.2f, 16.8f);
            b.pos.x          = rng.uniform(-b.radius * 2.0f,
                                           w.display.logicalSize.width + b.radius * 2.0f);
            const float topClear = bokehTopClear(b.radius);
            switch (placement)
            {
            case SpawnPlacement::skyColumnEntry:
                b.pos.y = rng.uniform(
                    -(w.display.logicalSize.height + b.radius * 3.0f +
                      12.0f + topClear),
                    -topClear);
                break;
            case SpawnPlacement::topEdgeRespawn:
            default:
                b.pos.y = rng.uniform(-topClear - b.radius * 1.4f - 18.0f,
                                      -topClear);
                break;
            }
            b.speedY  = 68.0f + b.radius * 2.8f + rng.uniform(0.0f, 18.0f);
            b.driftX  = rng.uniform(-5.0f, 5.0f);
            const WindSample w0 =
                sampleSpatialWind(b.pos.x, b.pos.y, tSec, config.windStrength);
            b.lastVx     = w0.vx * 1.28f * b.aeroFactor + b.driftX;
            b.opacity    = rng.uniform(0.34f, 0.58f);
            b.phase      = rng.uniform(0.0f, kTwoPi);
            b.colorIndex = 0;
            return;
        }

        // Sakura Blossom: near-camera fast out-of-focus foreground petal sweeps
        b.isNearLensPuff = true;
        b.radius         = rng.uniform(15.0f, 23.0f);
        b.aspectX        = 1.18f;
        b.aspectY        = 0.86f;
        b.pos.x          = rng.uniform(-b.radius * 2.0f,
                                       w.display.logicalSize.width + b.radius * 2.0f);
        const float topClear = bokehTopClear(b.radius);
        switch (placement)
        {
        case SpawnPlacement::skyColumnEntry:
            b.pos.y = rng.uniform(
                -(w.display.logicalSize.height + b.radius * 3.0f +
                  12.0f + topClear),
                -topClear);
            break;
        case SpawnPlacement::topEdgeRespawn:
        default:
            b.pos.y = rng.uniform(-topClear - b.radius * 1.5f - 20.0f,
                                  -topClear);
            break;
        }
        b.speedY  = rng.uniform(62.0f, 90.0f);
        b.driftX  = rng.uniform(-12.0f, 12.0f);
        const WindSample w0 =
            sampleSpatialWind(b.pos.x, b.pos.y, tSec, config.windStrength);
        b.lastVx     = w0.vx * 1.20f * b.aeroFactor + b.driftX;
        b.opacity    = rng.uniform(0.28f, 0.42f);
        b.phase      = rng.uniform(0.0f, kTwoPi);
        b.colorIndex = 0;
    }

    void spawnFluff(FluffParticle &f, const DisplayWorld &w, SpawnPlacement placement)
    {
        f.vel          = {};
        f.aeroFactor   = rng.uniform(0.76f, 1.28f);
        f.settleAlpha  = 1.0f;
        f.settleLimitY = 0.0f;
        f.retireAlpha  = 1.0f;
        f.retireRate   = rng.uniform(0.70f, 1.35f);
        f.glideAmp     = 0.0f;
        f.rollPhase    = rng.uniform(0.0f, kTwoPi);
        f.settling     = false;
        f.retiring     = false;
        f.phase        = rng.uniform(0.0f, kTwoPi);
        f.flutterPhase = rng.uniform(0.0f, kTwoPi);

        if (isTwilightMode())
        {
            if (rng.uniform(0.0f, 1.0f) >= w.nextFlockProb)
            {
                // Layer 1: Deep 3D Starry Snow Dust (crisp visibility floor + smooth parallax)
                f.isStarDust   = true;
                f.depth        = std::pow(rng.uniform(0.0f, 1.0f), 1.22f);
                f.radius       = 1.05f + f.depth * 1.75f;
                f.baseSpeedY   = 15.0f + f.depth * 25.0f;
                f.baseOpacity  = 0.36f + f.depth * 0.60f;
                f.swayFreq     = 0.70f + f.depth * 0.95f;
                f.flutterSpeed = rng.uniform(1.4f, 3.2f);
                f.stretchX     = 1.0f;
                f.hasGlint     = (f.depth > 0.50f) && (rng.uniform(0.0f, 1.0f) < 0.38f);
                f.variant      = 0U;
            }
            else
            {
                // Layer 2: Mid Organic Irregular Snow Flocks + Transient Grazing-Light Shimmer
                f.isStarDust   = false;
                f.depth        = 1.0f;
                f.radius       = 3.1f + std::pow(rng.uniform(0.0f, 1.0f), 1.2f) * 4.2f;
                f.baseSpeedY   = 34.0f + f.radius * 4.5f + rng.uniform(0.0f, 10.0f);
                f.baseOpacity  = rng.uniform(0.78f, 0.98f);
                f.swayFreq     = rng.uniform(0.95f, 1.85f);
                f.flutterSpeed = rng.uniform(1.4f, 2.7f);
                f.stretchX     = rng.uniform(1.08f, 1.42f);
                f.hasGlint     = true;
                f.variant      = static_cast<std::uint8_t>(
                    static_cast<int>(rng.uniform(0.0f, 2.99f)));
            }
        }
        else
        {
            // Sakura Blossom: 100% pure 3-layer cherry blossom petals (zero dot specks!)
            // 42% far soft-focus petals + 58% mid crisp fluttering petals across Poses 0/1/2
            const bool isFarPetal = rng.uniform(0.0f, 1.0f) < 0.42f;
            f.isStarDust   = isFarPetal;
            f.depth        = isFarPetal ? rng.uniform(0.45f, 0.95f) : 1.0f;
            f.radius       = isFarPetal ? (6.2f + f.depth * 2.8f)
                                        : rng.uniform(9.6f, 14.2f);
            f.baseSpeedY   = isFarPetal ? (18.0f + f.depth * 10.0f)
                                        : rng.uniform(23.0f, 35.0f);
            f.baseOpacity  = isFarPetal ? (0.62f + f.depth * 0.20f)
                                        : rng.uniform(0.88f, 0.98f);
            f.swayFreq     = isFarPetal ? rng.uniform(0.95f, 1.45f)
                                        : rng.uniform(1.05f, 1.60f);
            f.flutterSpeed = isFarPetal ? rng.uniform(1.05f, 1.65f)
                                        : rng.uniform(1.15f, 1.75f);
            f.glideAmp     = isFarPetal ? rng.uniform(12.0f, 22.0f)
                                        : rng.uniform(22.0f, 40.0f);
            f.stretchX     = 1.0f;
            f.hasGlint     = false;
            f.variant      = static_cast<std::uint8_t>(
                static_cast<int>(rng.uniform(0.0f, 2.99f)));
        }

        const float topClear = fluffTopClear(config.palette, f.radius);
        float spawnY = 0.0f;
        switch (placement)
        {
        case SpawnPlacement::skyColumnEntry:
            spawnY = rng.uniform(
                -(w.display.logicalSize.height + 26.0f + topClear),
                -topClear);
            break;
        case SpawnPlacement::topEdgeRespawn:
        default:
            spawnY = rng.uniform(-topClear - 24.0f, -topClear);
            break;
        }
        f.pos = {rng.uniform(-kSpawnMarginDip,
                             w.display.logicalSize.width + kSpawnMarginDip),
                 spawnY};
        f.prevPos = f.pos;
        const float depthMul = f.isStarDust ? (0.45f + 0.55f * f.depth) : 1.0f;
        const WindSample w0  = sampleSpatialWind(
            f.pos.x, f.pos.y, currentTimeSeconds(), config.windStrength);
        f.lastVx = w0.vx * depthMul * f.aeroFactor;
    }

    void spawnCrystal(CrystalParticle &c, const DisplayWorld &w, SpawnPlacement placement)
    {
        c.vel          = {};
        c.settleAlpha  = 1.0f;
        c.settleLimitY = 0.0f;
        c.retireAlpha  = 1.0f;
        c.retireRate   = rng.uniform(0.75f, 1.25f);
        c.glideAmp     = 0.0f;
        c.rollPhase    = rng.uniform(0.0f, kTwoPi);
        c.settling     = false;
        c.retiring     = false;
        c.autorotate   = false;

        if (isTwilightMode())
        {
            c.radius       = rng.uniform(9.2f, 14.0f);
            c.baseSpeedY   = 21.0f + (c.radius - 8.0f) * 2.2f + rng.uniform(-2.0f, 4.0f);
            c.aeroFactor   = rng.uniform(0.82f, 1.20f);
            c.angle        = rng.uniform(0.0f, kTwoPi);
            c.spinSpeed    = rng.uniform(-0.75f, 0.75f);
            c.flutterPhase = rng.uniform(0.0f, kTwoPi);
            c.flutterSpeed = rng.uniform(1.55f, 2.65f);
            c.variant      = static_cast<std::uint8_t>(
                static_cast<int>(rng.uniform(0.0f, 1.99f)));
        }
        else
        {
            // Sakura Blossom Layer 3: Large close-up sculpted foreground Somei-Yoshino hero petals
            c.radius       = rng.uniform(14.5f, 20.5f);
            c.baseSpeedY   = rng.uniform(26.0f, 38.0f);
            c.aeroFactor   = rng.uniform(0.85f, 1.25f);
            c.autorotate   = rng.uniform(0.0f, 1.0f) < 0.22f;
            c.angle        = rng.uniform(0.0f, kTwoPi);
            c.spinSpeed    = c.autorotate
                                 ? rng.uniform(1.2f, 2.1f) *
                                       (rng.uniform(0.0f, 1.0f) < 0.5f ? 1.0f : -1.0f)
                                 : rng.uniform(-0.28f, 0.28f);
            c.flutterPhase = rng.uniform(0.0f, kTwoPi);
            c.flutterSpeed = rng.uniform(1.15f, 1.70f);
            c.glideAmp     = rng.uniform(28.0f, 48.0f);
            c.variant      = static_cast<std::uint8_t>(
                static_cast<int>(rng.uniform(0.0f, 2.99f)));
        }

        const float topClear = crystalTopClear(config.palette, c.radius);
        float spawnY = 0.0f;
        switch (placement)
        {
        case SpawnPlacement::skyColumnEntry:
            spawnY = rng.uniform(
                -(w.display.logicalSize.height + 28.0f + topClear),
                -topClear);
            break;
        case SpawnPlacement::topEdgeRespawn:
        default:
            spawnY = rng.uniform(-topClear - c.radius * 1.4f - 10.0f,
                                 -topClear);
            break;
        }
        c.pos = {rng.uniform(-kSpawnMarginDip,
                             w.display.logicalSize.width + kSpawnMarginDip),
                 spawnY};
        c.prevPos = c.pos;
        const WindSample w0 = sampleSpatialWind(
            c.pos.x, c.pos.y, currentTimeSeconds(), config.windStrength);
        c.lastVx = w0.vx * 0.92f * c.aeroFactor;
    }

    template <typename Particle, typename SpawnFn>
    void reconcileParticleQuota(std::vector<Particle> &vec,
                                std::size_t            target,
                                float                 &spawnBudget,
                                SpawnPlacement         placement,
                                float                  dt,
                                float                  trickleSeconds,
                                SpawnFn              &&spawnOne)
    {
        if (placement != SpawnPlacement::topEdgeRespawn)
        {
            spawnBudget = 0.0f;
            if (vec.size() > target)
                vec.resize(target);
            while (vec.size() < target)
            {
                Particle p;
                spawnOne(p, placement);
                vec.push_back(p);
            }
            return;
        }

        std::size_t activeCount = 0U;
        for (const Particle &p : vec)
        {
            if (!p.retiring)
                ++activeCount;
        }

        if (activeCount > target)
        {
            // Smooth density reduction: mark excess flakes across the screen as retiring
            // so they gently fade out while continuing to fall (never pop-vanish!).
            spawnBudget           = 0.0f;
            std::size_t toRetire  = activeCount - target;
            const auto  n         = vec.size();
            const auto  startIdx  = n > 0U
                                        ? (static_cast<std::size_t>(
                                               rng.uniform(0.0f, static_cast<float>(n))) %
                                           n)
                                        : 0U;
            for (std::size_t step = 0U; step < n && toRetire > 0U; ++step)
            {
                Particle &p = vec[(startIdx + step * 97U) % n];
                if (!p.retiring)
                {
                    p.retiring = true;
                    --toRetire;
                }
            }
            return;
        }

        if (activeCount < target)
        {
            // First gently un-retire any flakes that only just started retiring
            std::size_t need = target - activeCount;
            for (Particle &p : vec)
            {
                if (need == 0U)
                    break;
                if (p.retiring && p.retireAlpha > 0.35f)
                {
                    p.retiring = false;
                    --need;
                }
            }
            if (need == 0U)
            {
                spawnBudget = 0.0f;
                return;
            }

            // Scheme B: Trickle new snowflakes continuously from the top edge over ~6.5s
            // so snowfall intensifies naturally from above without a horizontal curtain wall!
            if (dt > 0.0f)
            {
                const float ratePerSec = std::max(
                    static_cast<float>(need) / trickleSeconds,
                    std::max(1.8f, static_cast<float>(target) * 0.14f));
                spawnBudget += ratePerSec * dt;
                const auto toSpawn = std::min<std::size_t>(
                    need,
                    static_cast<std::size_t>(std::floor(spawnBudget)));
                spawnBudget -= static_cast<float>(toSpawn);
                for (std::size_t i = 0U; i < toSpawn; ++i)
                {
                    Particle p;
                    spawnOne(p, SpawnPlacement::topEdgeRespawn);
                    vec.push_back(p);
                }
            }
        }
        else
        {
            spawnBudget = 0.0f;
        }
    }

    void syncAirborneQuotas(DisplayWorld &w, SpawnPlacement placement, float dt)
    {
        const float areaScale = std::clamp(
            (w.display.logicalSize.width * w.display.logicalSize.height) /
                (1920.0f * 1080.0f),
            0.25f,
            4.5f);

        const float density    = config.densityScale;
        std::size_t targetBokeh    = 0U;
        std::size_t targetFluffs   = 0U;
        std::size_t targetCrystals = 0U;

        const float desiredFlockRatio = targetTwilightFlockRatio();
        if (placement != SpawnPlacement::topEdgeRespawn || w.fluffs.empty())
        {
            w.nextFlockProb = desiredFlockRatio;
        }
        else if (isTwilightMode())
        {
            std::size_t activeFluffs = 0U;
            std::size_t activeFlocks = 0U;
            for (const FluffParticle &f : w.fluffs)
            {
                if (!f.retiring)
                {
                    ++activeFluffs;
                    if (!f.isStarDust)
                        ++activeFlocks;
                }
            }
            const float currentRatio =
                activeFluffs > 0U
                    ? (static_cast<float>(activeFlocks) /
                       static_cast<float>(activeFluffs))
                    : desiredFlockRatio;
            w.nextFlockProb = std::clamp(
                desiredFlockRatio + (desiredFlockRatio - currentRatio) * 1.4f,
                0.18f,
                0.68f);
        }

        if (density > 0.001f)
        {
            const float crystalAreaMul =
                std::clamp(std::sqrt(areaScale), 0.70f, 1.50f);
            const float crystalDensMul =
                std::clamp(0.40f + 0.60f * density, 0.45f, 1.95f);

            if (isTwilightMode())
            {
                // Default Twilight Snowscape: scales smoothly all the way to 250% heavy blizzard
                // with rich medium-large organic snow flocks + unlocked near-lens milky snow puffs!
                const float heavyBoost =
                    1.0f + std::max(0.0f, density - 1.0f) * 0.14f;
                targetBokeh = static_cast<std::size_t>(std::lround(
                    15.0f * std::clamp(std::sqrt(areaScale), 0.6f, 1.85f) *
                    std::clamp(density, 0.25f, 2.6f)));
                targetFluffs = static_cast<std::size_t>(
                    std::lround(560.0f * areaScale * density * heavyBoost));
                if (config.crystalCount > 0U)
                {
                    targetCrystals = std::max<std::size_t>(
                        1U,
                        static_cast<std::size_t>(std::lround(
                            static_cast<float>(config.crystalCount) *
                            crystalAreaMul * crystalDensMul)));
                }
            }
            else
            {
                // Sakura Blossom: 100% pure 3-layer cherry blossom petal rain (zero dot specks!)
                targetBokeh = static_cast<std::size_t>(std::lround(
                    6.0f * std::clamp(std::sqrt(areaScale), 0.65f, 1.75f) *
                    std::clamp(density, 0.30f, 2.2f)));
                targetFluffs = static_cast<std::size_t>(
                    std::lround(205.0f * areaScale * density));
                if (config.crystalCount > 0U)
                {
                    targetCrystals = std::max<std::size_t>(
                        1U,
                        static_cast<std::size_t>(std::lround(
                            static_cast<float>(config.crystalCount) * 3.0f *
                            crystalAreaMul * crystalDensMul)));
                }
            }
        }

        w.targetBokeh    = targetBokeh;
        w.targetFluffs   = targetFluffs;
        w.targetCrystals = targetCrystals;

        reconcileParticleQuota(
            w.bokeh,
            targetBokeh,
            w.bokehSpawnBudget,
            placement,
            dt,
            5.5f,
            [&](BokehParticle &b, SpawnPlacement mode) { spawnBokeh(b, w, mode); });
        reconcileParticleQuota(
            w.fluffs,
            targetFluffs,
            w.fluffSpawnBudget,
            placement,
            dt,
            6.5f,
            [&](FluffParticle &f, SpawnPlacement mode) { spawnFluff(f, w, mode); });
        reconcileParticleQuota(
            w.crystals,
            targetCrystals,
            w.crystalSpawnBudget,
            placement,
            dt,
            6.0f,
            [&](CrystalParticle &c, SpawnPlacement mode) { spawnCrystal(c, w, mode); });
    }

    struct InheritedProgressSample
    {
        float x      = 0.0f;
        float deltaY = 0.0f;
    };

    struct InheritedPoolStats
    {
        float minSkyDeltaY      = -24.0f;
        float maxOnScreenDeltaY = 0.0f;
    };

    [[nodiscard]] static InheritedPoolStats computeInheritedPoolStats(
        const std::vector<InheritedProgressSample> &pool) noexcept
    {
        InheritedPoolStats stats{};
        bool               hasSky = false;
        for (const InheritedProgressSample &s : pool)
        {
            if (s.deltaY <= 0.0f)
            {
                stats.minSkyDeltaY =
                    hasSky ? std::min(stats.minSkyDeltaY, s.deltaY) : s.deltaY;
                hasSky = true;
            }
            else
            {
                stats.maxOnScreenDeltaY =
                    std::max(stats.maxOnScreenDeltaY, s.deltaY);
            }
        }
        return stats;
    }

    void transitionPaletteWithInheritedProgress(DisplayWorld &w,
                                                DreamyPalette previousPalette)
    {
        std::vector<InheritedProgressSample> mainDonors;
        mainDonors.reserve(w.fluffs.size() + w.crystals.size());
        for (const FluffParticle &f : w.fluffs)
        {
            if (!f.retiring && !f.settling)
            {
                mainDonors.push_back(
                    {f.pos.x, f.pos.y + fluffTopClear(previousPalette, f.radius)});
            }
        }
        for (const CrystalParticle &c : w.crystals)
        {
            if (!c.retiring && !c.settling)
            {
                mainDonors.push_back(
                    {c.pos.x, c.pos.y + crystalTopClear(previousPalette, c.radius)});
            }
        }
        if (mainDonors.empty())
        {
            for (const FluffParticle &f : w.fluffs)
            {
                mainDonors.push_back(
                    {f.pos.x, f.pos.y + fluffTopClear(previousPalette, f.radius)});
            }
            for (const CrystalParticle &c : w.crystals)
            {
                mainDonors.push_back(
                    {c.pos.x, c.pos.y + crystalTopClear(previousPalette, c.radius)});
            }
        }

        std::vector<InheritedProgressSample> bokehDonors;
        bokehDonors.reserve(w.bokeh.size());
        for (const BokehParticle &b : w.bokeh)
        {
            if (!b.retiring)
                bokehDonors.push_back({b.pos.x, b.pos.y + bokehTopClear(b.radius)});
        }
        if (bokehDonors.empty())
        {
            for (const BokehParticle &b : w.bokeh)
                bokehDonors.push_back({b.pos.x, b.pos.y + bokehTopClear(b.radius)});
        }

        w.bokeh.clear();
        w.fluffs.clear();
        w.crystals.clear();
        syncAirborneQuotas(w, SpawnPlacement::skyColumnEntry, 0.0f);

        if (mainDonors.empty() && bokehDonors.empty())
            return;

        const auto &mainPool = !mainDonors.empty() ? mainDonors : bokehDonors;
        const auto &bokehPool = !bokehDonors.empty() ? bokehDonors : mainDonors;
        const InheritedPoolStats mainStats  = computeInheritedPoolStats(mainPool);
        const InheritedPoolStats bokehStats = computeInheritedPoolStats(bokehPool);

        const float width = w.display.logicalSize.width;
        const float tSec  = currentTimeSeconds();

        const auto pickDeltaY =
            [&](const InheritedProgressSample &donor,
                const InheritedPoolStats      &stats) -> float {
            if (donor.deltaY <= 0.0f)
            {
                return std::clamp(donor.deltaY + rng.uniform(-16.0f, 16.0f),
                                  stats.minSkyDeltaY,
                                  0.0f);
            }
            const float minOnScreen = std::min(2.0f, stats.maxOnScreenDeltaY);
            return std::clamp(donor.deltaY + rng.uniform(-14.0f, 14.0f),
                              minOnScreen,
                              stats.maxOnScreenDeltaY);
        };

        const auto clampAboveSnowbank = [&](float xDip,
                                            float radiusDip,
                                            float yDip) noexcept -> float {
            if (yDip > 0.0f && xDip >= 0.0f && xDip < width && w.sandCols > 0U)
            {
                const auto gx = static_cast<std::uint32_t>(std::clamp(
                    static_cast<int>(std::floor(xDip / kSandCellDip)),
                    0,
                    static_cast<int>(w.sandCols) - 1));
                const float maxAirY =
                    w.bottomSurfaceYAtColumn(gx) - radiusDip * 0.35f - 2.0f;
                if (maxAirY > 2.0f)
                    return std::min(yDip, maxAirY);
            }
            return yDip;
        };

        if (!w.bokeh.empty())
        {
            const std::size_t n      = bokehPool.size();
            const std::size_t target = w.bokeh.size();
            const std::size_t offset =
                static_cast<std::size_t>(rng.uniform(0.0f, static_cast<float>(n))) %
                n;
            const float windFactor = isTwilightMode() ? 1.28f : 1.20f;
            for (std::size_t i = 0U; i < target; ++i)
            {
                BokehParticle &b = w.bokeh[i];
                const std::size_t donorIdx =
                    (offset +
                     static_cast<std::size_t>(
                         (static_cast<std::uint64_t>(i) * n) / target)) %
                    n;
                const InheritedProgressSample &donor = bokehPool[donorIdx];
                const float xMin  = -b.radius * 2.0f;
                const float xSpan = width + b.radius * 4.0f;
                b.pos.x =
                    wrapHorizontal(donor.x + rng.uniform(-42.0f, 42.0f), xMin, xSpan);
                b.pos.y =
                    -bokehTopClear(b.radius) + pickDeltaY(donor, bokehStats);
                b.retireAlpha = rng.uniform(0.08f, 0.18f);
                const WindSample windSample =
                    sampleSpatialWind(b.pos.x, b.pos.y, tSec, config.windStrength);
                b.lastVx = windSample.vx * windFactor * b.aeroFactor + b.driftX;
            }
        }

        if (!w.fluffs.empty())
        {
            const std::size_t n      = mainPool.size();
            const std::size_t target = w.fluffs.size();
            const std::size_t offset =
                static_cast<std::size_t>(rng.uniform(0.0f, static_cast<float>(n))) %
                n;
            const float xMin  = -kSpawnMarginDip;
            const float xSpan = width + kSpawnMarginDip * 2.0f;
            for (std::size_t i = 0U; i < target; ++i)
            {
                FluffParticle &f = w.fluffs[i];
                const std::size_t donorIdx =
                    (offset +
                     static_cast<std::size_t>(
                         (static_cast<std::uint64_t>(i) * n) / target)) %
                    n;
                const InheritedProgressSample &donor = mainPool[donorIdx];
                f.pos.x =
                    wrapHorizontal(donor.x + rng.uniform(-42.0f, 42.0f), xMin, xSpan);
                const float rawY = -fluffTopClear(config.palette, f.radius) +
                                   pickDeltaY(donor, mainStats);
                f.pos.y       = clampAboveSnowbank(f.pos.x, f.radius, rawY);
                f.prevPos     = f.pos;
                f.retireAlpha = rng.uniform(0.08f, 0.18f);
                const float depthMul =
                    f.isStarDust ? (0.45f + 0.55f * f.depth) : 1.0f;
                const WindSample windSample =
                    sampleSpatialWind(f.pos.x, f.pos.y, tSec, config.windStrength);
                f.lastVx = windSample.vx * depthMul * f.aeroFactor;
            }
        }

        if (!w.crystals.empty())
        {
            const std::size_t n      = mainPool.size();
            const std::size_t target = w.crystals.size();
            const std::size_t offset =
                static_cast<std::size_t>(rng.uniform(0.0f, static_cast<float>(n))) %
                n;
            const float xMin  = -kSpawnMarginDip;
            const float xSpan = width + kSpawnMarginDip * 2.0f;
            for (std::size_t i = 0U; i < target; ++i)
            {
                CrystalParticle &c = w.crystals[i];
                const std::size_t donorIdx =
                    (offset +
                     static_cast<std::size_t>(
                         (static_cast<std::uint64_t>(i) * n) / target)) %
                    n;
                const InheritedProgressSample &donor = mainPool[donorIdx];
                c.pos.x =
                    wrapHorizontal(donor.x + rng.uniform(-42.0f, 42.0f), xMin, xSpan);
                const float rawY = -crystalTopClear(config.palette, c.radius) +
                                   pickDeltaY(donor, mainStats);
                c.pos.y       = clampAboveSnowbank(c.pos.x, c.radius, rawY);
                c.prevPos     = c.pos;
                c.retireAlpha = rng.uniform(0.08f, 0.18f);
                const WindSample windSample =
                    sampleSpatialWind(c.pos.x, c.pos.y, tSec, config.windStrength);
                c.lastVx = windSample.vx * 0.92f * c.aeroFactor;
            }
        }
    }

    void updateOverhangs(DisplayWorld &w, const TrackedScene &scene)
    {
        w.overhangs.clear();
        w.overhangRecords.clear();
        for (const WindowOverhangRect &ov : scene.windowOverhangs)
        {
            if (ov.displayId == w.display.id && isFinite(ov.bounds) &&
                !ov.bounds.empty())
            {
                w.overhangs.push_back(ov.bounds);
                w.overhangRecords.push_back(ov);
            }
        }
    }

    void pushAvalanche(DisplayWorld &w, const AvalancheParticle &p)
    {
        if (w.avalanche.size() < kMaxAvalanchePerDisplay)
            w.avalanche.push_back(p);
    }

    void releaseBottomBandAsAvalanche(DisplayWorld &w)
    {
        const float originY = w.bottomBandOriginY();
        bool any = false;
        for (std::uint32_t gy = w.topUsedRow; gy < w.sandRows; ++gy)
        {
            for (std::uint32_t gx = 0; gx < w.sandCols; ++gx)
            {
                const std::size_t idx =
                    static_cast<std::size_t>(gy) * w.sandCols + gx;
                const std::uint8_t shade = w.bottomSand[idx];
                if (shade == 0U)
                    continue;
                w.bottomSand[idx] = 0U;
                any = true;
                AvalancheParticle ap;
                ap.pos = {(static_cast<float>(gx) + 0.5f) * kSandCellDip,
                          originY + (static_cast<float>(gy) + 0.5f) * kSandCellDip};
                ap.vel   = {rng.uniform(-28.0f, 28.0f), rng.uniform(35.0f, 80.0f)};
                ap.delay = rng.uniform(0.0f, 0.03f);
                ap.shade = shade;
                pushAvalanche(w, ap);
            }
        }
        w.topUsedRow = w.sandRows;
        if (any)
            w.bottomRevision = ++layerRevision;
    }

    void releaseRoofAsAvalanche(DisplayWorld      &w,
                                const RoofSurface &roof,
                                float              inheritVx,
                                float              inheritVy)
    {
        const float originY =
            roof.topDip - static_cast<float>(roof.rows) * kSandCellDip;
        for (std::uint32_t gy = roof.topUsedRow; gy < roof.rows; ++gy)
        {
            for (std::uint32_t gx = 0; gx < roof.cols; ++gx)
            {
                const std::size_t idx =
                    static_cast<std::size_t>(gy) * roof.cols + gx;
                const std::uint8_t shade = roof.cells[idx];
                if (shade == 0U)
                    continue;

                const std::uint32_t edgeDist =
                    std::min(gx, roof.cols > 0U ? (roof.cols - 1U - gx) : 0U);
                const float peelDelay =
                    std::min(0.065f, static_cast<float>(edgeDist) * 0.0014f);

                AvalancheParticle ap;
                ap.pos = {roof.leftDip + (static_cast<float>(gx) + 0.5f) * kSandCellDip,
                          originY + (static_cast<float>(gy) + 0.5f) * kSandCellDip};
                ap.vel = {std::clamp(inheritVx * 0.28f, -240.0f, 240.0f) +
                              rng.uniform(-52.0f, 52.0f),
                          rng.uniform(42.0f, 98.0f) +
                              std::max(0.0f, inheritVy * 0.20f)};
                ap.delay = peelDelay;
                ap.shade = shade;
                pushAvalanche(w, ap);

                const bool isTopCell =
                    gy == 0U ||
                    roof.cells[static_cast<std::size_t>(gy - 1U) * roof.cols + gx] == 0U;
                if (isTopCell && rng.uniform(0.0f, 1.0f) < 0.26f)
                {
                    AvalancheParticle mist;
                    mist.pos    = ap.pos;
                    mist.vel    = {ap.vel.x * 0.5f + rng.uniform(-25.0f, 25.0f),
                                   rng.uniform(12.0f, 40.0f)};
                    mist.delay  = peelDelay;
                    mist.isMist = true;
                    mist.life   = 1.0f;
                    mist.radius = rng.uniform(6.0f, 11.5f);
                    pushAvalanche(w, mist);
                }
            }
        }
    }

    void depositOnBottomSand(DisplayWorld &w,
                             float         xDip,
                             float         yHintDip,
                             std::uint8_t  shade)
    {
        if (!config.accumulationEnabled || w.sandCols == 0U || w.sandRows == 0U)
            return;
        int colInt = static_cast<int>(std::floor(xDip / kSandCellDip));
        if (colInt < 0 || colInt >= static_cast<int>(w.sandCols))
            return;

        const std::uint32_t capRows = maxBottomRows();

        // Mode A: Rolling snowbank dune ceiling per column; if full, roll grain sideways down slope!
        auto gx       = static_cast<std::uint32_t>(colInt);
        auto localCap = w.bottomAllowedRowsAtColumn(gx, capRows);
        if (w.bottomStackHeight(gx) >= localCap)
        {
            const int dir   = rng.uniform(0.0f, 1.0f) < 0.5f ? 1 : -1;
            bool      found = false;
            for (int radius = 1; radius <= 18 && !found; ++radius)
            {
                for (int sign : {dir, -dir})
                {
                    const int cand = colInt + sign * radius;
                    if (cand >= 0 && cand < static_cast<int>(w.sandCols))
                    {
                        const auto candU = static_cast<std::uint32_t>(cand);
                        const auto cCap  = w.bottomAllowedRowsAtColumn(candU, capRows);
                        if (w.bottomStackHeight(candU) < cCap)
                        {
                            gx       = candU;
                            localCap = cCap;
                            found    = true;
                            break;
                        }
                    }
                }
            }
            if (!found)
                return;
        }

        const std::uint32_t minAllowedRow =
            w.sandRows > localCap ? (w.sandRows - localCap) : 1U;
        const float originY = w.bottomBandOriginY();
        int gyInt = static_cast<int>(std::floor((yHintDip - originY) / kSandCellDip));
        gyInt = std::clamp(gyInt,
                           static_cast<int>(minAllowedRow),
                           static_cast<int>(w.sandRows) - 1);
        while (gyInt > static_cast<int>(minAllowedRow) &&
               w.bottomSand[static_cast<std::size_t>(gyInt) * w.sandCols + gx] != 0U)
        {
            --gyInt;
        }
        const auto gy = static_cast<std::uint32_t>(gyInt);
        if (w.bottomSand[static_cast<std::size_t>(gy) * w.sandCols + gx] != 0U)
            return;

        w.bottomSand[static_cast<std::size_t>(gy) * w.sandCols + gx] =
            shade != 0U ? shade : makeGrainShade(rng);
        w.topUsedRow = std::min(w.topUsedRow, gy);
        w.bottomRevision = ++layerRevision;
    }

    [[nodiscard]] bool depositOnRoof(RoofSurface &roof,
                                     float        xDip,
                                     std::uint8_t shade)
    {
        if (!config.accumulationEnabled || roof.cols == 0U || roof.rows == 0U)
            return false;
        const int colInt =
            static_cast<int>(std::floor((xDip - roof.leftDip) / kSandCellDip));
        if (colInt < 0 || colInt >= static_cast<int>(roof.cols))
            return false;
        const auto gx = static_cast<std::uint32_t>(colInt);

        const std::uint32_t allowed =
            roof.allowedRowsAtColumn(gx, maxRoofRows());
        if (allowed == 0U || roof.columnStackHeight(gx) >= allowed)
            return false;

        const std::uint32_t minRow = roof.rows - allowed;
        int gyInt = static_cast<int>(roof.rows) - 1;
        while (gyInt > static_cast<int>(minRow) &&
               roof.cells[static_cast<std::size_t>(gyInt) * roof.cols + gx] != 0U)
        {
            --gyInt;
        }
        const auto gy = static_cast<std::uint32_t>(gyInt);
        if (roof.cells[static_cast<std::size_t>(gy) * roof.cols + gx] != 0U)
            return false;

        roof.cells[static_cast<std::size_t>(gy) * roof.cols + gx] =
            shade != 0U ? shade : makeGrainShade(rng);
        roof.topUsedRow = std::min(roof.topUsedRow, gy);
        roof.revision = ++layerRevision;
        return true;
    }

    void trimToConfiguredCaps(DisplayWorld &w)
    {
        const std::uint32_t bCap = maxBottomRows();
        if (w.topUsedRow < w.sandRows)
        {
            bool bTrimmed = false;
            std::uint32_t newTopUsed = w.sandRows;
            for (std::uint32_t gx = 0; gx < w.sandCols; ++gx)
            {
                const std::uint32_t allowed =
                    w.bottomAllowedRowsAtColumn(gx, bCap);
                const std::uint32_t minRow =
                    allowed < w.sandRows ? (w.sandRows - allowed) : 1U;
                for (std::uint32_t gy = w.topUsedRow; gy < minRow; ++gy)
                {
                    const std::size_t idx =
                        static_cast<std::size_t>(gy) * w.sandCols + gx;
                    if (w.bottomSand[idx] != 0U)
                    {
                        w.bottomSand[idx] = 0U;
                        bTrimmed          = true;
                    }
                }
                for (std::uint32_t gy = minRow; gy < w.sandRows; ++gy)
                {
                    if (w.bottomSand[static_cast<std::size_t>(gy) * w.sandCols + gx] !=
                        0U)
                    {
                        newTopUsed = std::min(newTopUsed, gy);
                        break;
                    }
                }
            }
            if (bTrimmed)
            {
                w.topUsedRow = newTopUsed;
                w.bottomRevision = ++layerRevision;
            }
        }

        const std::uint32_t rCap = maxRoofRows();
        for (RoofSurface &roof : w.roofs)
        {
            if (roof.topUsedRow >= roof.rows)
                continue;
            bool trimmed = false;
            for (std::uint32_t gx = 0; gx < roof.cols; ++gx)
            {
                const std::uint32_t allowed =
                    roof.allowedRowsAtColumn(gx, rCap);
                const std::uint32_t minRow =
                    allowed < roof.rows ? (roof.rows - allowed) : roof.rows;
                for (std::uint32_t gy = roof.topUsedRow; gy < minRow; ++gy)
                {
                    const std::size_t idx =
                        static_cast<std::size_t>(gy) * roof.cols + gx;
                    if (roof.cells[idx] != 0U)
                    {
                        roof.cells[idx] = 0U;
                        trimmed         = true;
                    }
                }
            }
            if (trimmed)
                roof.revision = ++layerRevision;
        }
    }

    void reconcileRoofs(DisplayWorld &w, const TrackedScene &scene, float dt)
    {
        for (RoofSurface &r : w.roofs)
            r.seenInStep = false;
        for (WindowMotionState &m : w.windowMotions)
        {
            m.cooldownSec = std::max(0.0f, m.cooldownSec - dt);
            m.seenInStep  = false;
        }

        for (const WindowSnowSupportSnapshot &sup : scene.windowSnowSupports)
        {
            if (!(sup.displayId == w.display.id) || sup.windowId.value == 0U)
                continue;

            auto it = std::find_if(
                w.roofs.begin(), w.roofs.end(), [&](const RoofSurface &r) {
                    return r.windowId == sup.windowId;
                });
            auto mIt = std::find_if(
                w.windowMotions.begin(),
                w.windowMotions.end(),
                [&](const WindowMotionState &m) {
                    return m.windowId == sup.windowId;
                });

            const float obsLeft =
                std::isfinite(sup.physicalHorizontal.begin)
                    ? (sup.physicalHorizontal.begin + kWindowCornerInsetDip)
                    : 0.0f;
            const float obsRight =
                std::isfinite(sup.physicalHorizontal.end)
                    ? (sup.physicalHorizontal.end - kWindowCornerInsetDip)
                    : 0.0f;
            const float obsTop = sup.physicalTop;

            if (mIt == w.windowMotions.end())
            {
                WindowMotionState freshM;
                freshM.windowId   = sup.windowId;
                freshM.leftDip    = obsLeft;
                freshM.rightDip   = obsRight;
                freshM.topDip     = obsTop;
                freshM.seenInStep = true;
                if (sup.motionActive)
                    freshM.cooldownSec = 0.24f;
                w.windowMotions.push_back(freshM);
                mIt = std::prev(w.windowMotions.end());
            }
            else
            {
                mIt->seenInStep = true;
                if (std::isfinite(obsTop) && std::isfinite(mIt->topDip) &&
                    (std::fabs(obsTop - mIt->topDip) > 1.8f ||
                     std::fabs(obsLeft - mIt->leftDip) > 2.2f ||
                     std::fabs(obsRight - mIt->rightDip) > 2.2f))
                {
                    mIt->vx          = (obsLeft - mIt->leftDip) / std::max(dt, 0.008f);
                    mIt->vy          = (obsTop - mIt->topDip) / std::max(dt, 0.008f);
                    mIt->leftDip     = obsLeft;
                    mIt->rightDip    = obsRight;
                    mIt->topDip      = obsTop;
                    mIt->cooldownSec = 0.24f; // Custom-titlebar SetWindowPos drag!
                }
                else if (sup.motionActive)
                {
                    mIt->cooldownSec = 0.24f;
                }
            }

            const bool liveOwner = std::any_of(
                scene.windowStates.begin(),
                scene.windowStates.end(),
                [&](const WindowStateSnapshot &ws) {
                    return ws.id == sup.windowId &&
                           ws.presence != WindowPresence::retired;
                });

            if (!liveOwner || sup.motionActive || mIt->cooldownSec > 0.0f ||
                sup.state == WindowSnowSupportState::ineligible)
            {
                if (it != w.roofs.end())
                {
                    releaseRoofAsAvalanche(w, *it, mIt->vx, mIt->vy);
                    w.roofs.erase(it);
                }
                continue;
            }

            if (sup.state == WindowSnowSupportState::eligibleOccluded ||
                sup.state == WindowSnowSupportState::eligibleSuppressed)
            {
                if (it != w.roofs.end())
                {
                    it->dormant    = true;
                    it->seenInStep = true;
                    it->visibleSpans.clear();
                    it->visibleSpanHeights.clear();
                    it->mergedVisibleSpans.clear();
                }
                continue;
            }

            struct RawSpanWithHeight
            {
                Range horizontal;
                float heightLimit = 1.0e6f;
            };
            std::vector<RawSpanWithHeight> rawSpans;
            float fallbackLeft  = w.display.logicalSize.width;
            float fallbackRight = 0.0f;
            float carrierTop    = sup.physicalTop;
            for (const CarrierSurface &c : scene.carriers)
            {
                if (c.displayId == w.display.id &&
                    c.ownerWindowId == sup.windowId && c.canCarrySnow &&
                    isFinite(c.bounds) && !c.bounds.empty())
                {
                    const float hLim =
                        (std::isfinite(c.visibleHeightLimit) &&
                         c.visibleHeightLimit >= 0.0f)
                            ? c.visibleHeightLimit
                            : 1.0e6f;
                    rawSpans.push_back({{c.bounds.left, c.bounds.right}, hLim});
                    fallbackLeft  = std::min(fallbackLeft, c.bounds.left);
                    fallbackRight = std::max(fallbackRight, c.bounds.right);
                    if (!std::isfinite(carrierTop))
                        carrierTop = c.bounds.top;
                }
            }
            if (rawSpans.empty() || !std::isfinite(carrierTop))
                continue;

            const float rawPhysLeft =
                !sup.physicalHorizontal.empty() && isFinite(sup.physicalHorizontal)
                    ? sup.physicalHorizontal.begin
                    : fallbackLeft;
            const float rawPhysRight =
                !sup.physicalHorizontal.empty() && isFinite(sup.physicalHorizontal)
                    ? sup.physicalHorizontal.end
                    : fallbackRight;

            // Inset away from Win11 rounded corners so snow never hangs out in empty air!
            const float insetLeft  = rawPhysLeft + kWindowCornerInsetDip;
            const float insetRight = rawPhysRight - kWindowCornerInsetDip;
            if (insetRight - insetLeft < 16.0f)
                continue;

            std::vector<RawSpanWithHeight> clippedSpans;
            clippedSpans.reserve(rawSpans.size());
            for (const RawSpanWithHeight &s : rawSpans)
            {
                const float b = std::max(s.horizontal.begin, insetLeft);
                const float e = std::min(s.horizontal.end, insetRight);
                if (e > b && s.heightLimit > 0.25f)
                    clippedSpans.push_back({{b, e}, s.heightLimit});
            }
            std::sort(clippedSpans.begin(),
                      clippedSpans.end(),
                      [](const RawSpanWithHeight &lhs,
                         const RawSpanWithHeight &rhs) {
                          return lhs.horizontal.begin < rhs.horizontal.begin;
                      });

            std::vector<Range> mergedSpans;
            mergedSpans.reserve(clippedSpans.size());
            for (const RawSpanWithHeight &s : clippedSpans)
            {
                if (!mergedSpans.empty() &&
                    s.horizontal.begin <= mergedSpans.back().end + 0.05f)
                {
                    mergedSpans.back().end =
                        std::max(mergedSpans.back().end, s.horizontal.end);
                }
                else
                {
                    mergedSpans.push_back(s.horizontal);
                }
            }
            std::erase_if(mergedSpans, [](const Range &m) {
                return m.end - m.begin < 4.0f;
            });
            if (mergedSpans.empty())
                continue;

            std::vector<Range> spans;
            std::vector<float> spanHeights;
            spans.reserve(clippedSpans.size());
            spanHeights.reserve(clippedSpans.size());
            for (const RawSpanWithHeight &s : clippedSpans)
            {
                const bool inKeptMerged = std::any_of(
                    mergedSpans.begin(),
                    mergedSpans.end(),
                    [&s](const Range &m) {
                        return s.horizontal.end > m.begin &&
                               s.horizontal.begin < m.end;
                    });
                if (inKeptMerged)
                {
                    spans.push_back(s.horizontal);
                    spanHeights.push_back(s.heightLimit);
                }
            }
            if (spans.empty())
                continue;

            if (it != w.roofs.end())
            {
                if (std::fabs(carrierTop - it->topDip) > 2.0f ||
                    std::fabs(insetLeft - it->leftDip) > 2.5f ||
                    std::fabs(insetRight - it->rightDip) > 2.5f)
                {
                    const float vx = (insetLeft - it->leftDip) / std::max(dt, 0.008f);
                    const float vy = (carrierTop - it->topDip) / std::max(dt, 0.008f);
                    releaseRoofAsAvalanche(w, *it, vx, vy);
                    w.roofs.erase(it);
                    mIt->cooldownSec = 0.24f;
                    continue;
                }
            }

            if (it == w.roofs.end())
            {
                RoofSurface fresh;
                fresh.windowId = sup.windowId;
                fresh.leftDip  = insetLeft;
                fresh.rightDip = insetRight;
                fresh.topDip   = carrierTop;
                fresh.cols     = std::max(
                    2U,
                    static_cast<std::uint32_t>(
                        std::ceil((insetRight - insetLeft) / kSandCellDip)));
                fresh.rows         = DreamySnowEngine::kRoofBandRows;
                fresh.revision     = ++layerRevision;
                fresh.topUsedRow   = fresh.rows;
                fresh.cells.assign(static_cast<std::size_t>(fresh.cols) * fresh.rows,
                                   0U);
                fresh.visibleSpans       = std::move(spans);
                fresh.visibleSpanHeights = std::move(spanHeights);
                fresh.mergedVisibleSpans = std::move(mergedSpans);
                fresh.seenInStep         = true;
                w.roofs.push_back(std::move(fresh));
            }
            else
            {
                it->dormant            = false;
                it->seenInStep         = true;
                it->visibleSpans       = std::move(spans);
                it->visibleSpanHeights = std::move(spanHeights);
                it->mergedVisibleSpans = std::move(mergedSpans);
            }
        }

        if (scene.windowObservationValid)
        {
            for (auto it = w.roofs.begin(); it != w.roofs.end();)
            {
                if (!it->seenInStep)
                {
                    releaseRoofAsAvalanche(w, *it, 0.0f, 40.0f);
                    it = w.roofs.erase(it);
                }
                else
                {
                    ++it;
                }
            }
            w.windowMotions.erase(
                std::remove_if(w.windowMotions.begin(),
                               w.windowMotions.end(),
                               [](const WindowMotionState &m) {
                                   return !m.seenInStep;
                               }),
                w.windowMotions.end());
        }

        std::sort(w.roofs.begin(),
                  w.roofs.end(),
                  [](const RoofSurface &a, const RoofSurface &b) {
                      return a.topDip < b.topDip;
                  });
    }

    [[nodiscard]] bool stepSandGrid(std::vector<std::uint8_t> &grid,
                                    std::uint32_t              cols,
                                    std::uint32_t              rows,
                                    std::uint32_t             &topUsedRow,
                                    std::uint32_t              paritySeed,
                                    DisplayWorld              *spillWorld,
                                    const RoofSurface         *spillRoof)
    {
        if (cols == 0U || rows < 2U || topUsedRow >= rows)
            return false;

        bool changed = false;
        const std::uint32_t startRow = topUsedRow > 0U ? topUsedRow - 1U : 0U;
        const std::uint32_t rCap     = maxRoofRows();

        for (std::uint32_t iter = 0; iter < 2U; ++iter)
        {
            for (int gyInt = static_cast<int>(rows) - 2;
                 gyInt >= static_cast<int>(startRow);
                 --gyInt)
            {
                const auto gy = static_cast<std::uint32_t>(gyInt);
                const bool leftToRight = ((gy + paritySeed + iter) & 1U) == 0U;
                for (std::uint32_t stepIdx = 0; stepIdx < cols; ++stepIdx)
                {
                    const std::uint32_t gx =
                        leftToRight ? stepIdx : (cols - 1U - stepIdx);
                    const std::size_t idx =
                        static_cast<std::size_t>(gy) * cols + gx;
                    const std::uint8_t val = grid[idx];
                    if (val == 0U)
                        continue;

                    const std::size_t belowIdx =
                        static_cast<std::size_t>(gy + 1U) * cols + gx;
                    if (grid[belowIdx] == 0U)
                    {
                        grid[belowIdx] = val;
                        grid[idx]      = 0U;
                        changed        = true;
                        continue;
                    }

                    // If on a roof eave taper where current height exceeds tapered limit, roll inward or spill off!
                    if (spillWorld != nullptr && spillRoof != nullptr)
                    {
                        const std::uint32_t allowed =
                            spillRoof->allowedRowsAtColumn(gx, rCap);
                        const std::uint32_t rowFromBottom = rows - gy;
                        if (rowFromBottom > allowed)
                        {
                            grid[idx] = 0U;
                            changed   = true;
                            const float dir = gx < cols / 2U ? -1.0f : 1.0f;
                            AvalancheParticle spill;
                            spill.pos = {
                                spillRoof->leftDip +
                                    (static_cast<float>(gx) + 0.5f) * kSandCellDip,
                                spillRoof->topDip -
                                    static_cast<float>(rowFromBottom) * kSandCellDip};
                            spill.vel   = {dir * rng.uniform(12.0f, 28.0f),
                                           rng.uniform(18.0f, 42.0f)};
                            spill.shade = val;
                            pushAvalanche(*spillWorld, spill);
                            continue;
                        }
                    }

                    const int firstDir =
                        (mixHash(gx * 73U + gy * 19U + paritySeed + iter) & 1U) != 0U
                            ? 1
                            : -1;
                    const int dirs[2] = {firstDir, -firstDir};

                    bool slid = false;
                    for (int d : dirs)
                    {
                        const int nx = static_cast<int>(gx) + d;
                        if (nx >= 0 && nx < static_cast<int>(cols))
                        {
                            const std::size_t diagIdx =
                                static_cast<std::size_t>(gy + 1U) * cols +
                                static_cast<std::uint32_t>(nx);
                            if (grid[diagIdx] == 0U)
                            {
                                grid[diagIdx] = val;
                                grid[idx]     = 0U;
                                changed       = true;
                                slid          = true;
                                break;
                            }
                        }
                    }

                    // Natural ~30 deg beach-sand slope
                    if (!slid &&
                        ((mixHash(gx * 31U + gy * 11U + paritySeed) & 3U) != 0U))
                    {
                        for (int d : dirs)
                        {
                            const int nx1 = static_cast<int>(gx) + d;
                            const int nx2 = static_cast<int>(gx) + d * 2;
                            if (nx2 >= 0 && nx2 < static_cast<int>(cols))
                            {
                                const std::size_t sideIdx =
                                    static_cast<std::size_t>(gy) * cols +
                                    static_cast<std::uint32_t>(nx1);
                                const std::size_t farDiagIdx =
                                    static_cast<std::size_t>(gy + 1U) * cols +
                                    static_cast<std::uint32_t>(nx2);
                                if (grid[sideIdx] == 0U && grid[farDiagIdx] == 0U)
                                {
                                    grid[farDiagIdx] = val;
                                    grid[idx]        = 0U;
                                    changed          = true;
                                    slid             = true;
                                    break;
                                }
                            }
                        }
                    }

                    // Eliminate isolated 1-cell sawtooth spikes (castle-tooth smoothing)
                    if (!slid && gx > 0U && gx + 1U < cols)
                    {
                        const bool isTop =
                            gy == 0U ||
                            grid[static_cast<std::size_t>(gy - 1U) * cols + gx] == 0U;
                        if (isTop &&
                            grid[static_cast<std::size_t>(gy) * cols + gx - 1U] == 0U &&
                            grid[static_cast<std::size_t>(gy) * cols + gx + 1U] == 0U)
                        {
                            // Isolated 1-cell tooth: settle into adjacent pocket if 1 row below has room, or flatten
                            const int d = dirs[0];
                            const auto nx =
                                static_cast<std::uint32_t>(static_cast<int>(gx) + d);
                            const std::size_t diagIdx =
                                static_cast<std::size_t>(gy + 1U) * cols + nx;
                            if (grid[diagIdx] == 0U)
                            {
                                grid[diagIdx] = val;
                                grid[idx]     = 0U;
                                changed       = true;
                            }
                        }
                    }
                }
            }
        }

        while (topUsedRow < rows)
        {
            bool rowHasAny = false;
            const std::size_t rowOff = static_cast<std::size_t>(topUsedRow) * cols;
            for (std::uint32_t gx = 0; gx < cols; ++gx)
            {
                if (grid[rowOff + gx] != 0U)
                {
                    rowHasAny = true;
                    break;
                }
            }
            if (rowHasAny)
                break;
            ++topUsedRow;
        }
        return changed;
    }

    void applyBottomMelt(DisplayWorld &w)
    {
        if (!config.bottomMeltEnabled || w.topUsedRow >= w.sandRows ||
            w.sandCols == 0U)
        {
            w.meltStepAccumSec = 0.0f;
            return;
        }

        constexpr float meltIntervalSec = 0.25f;
        w.meltStepAccumSec += kFixedStepSeconds;
        if (w.meltStepAccumSec < meltIntervalSec)
            return;
        w.meltStepAccumSec -= meltIntervalSec;
        const std::uint32_t maxHeightRows = w.sandRows - w.topUsedRow;
        const std::uint32_t capRows       = maxBottomRows();
        float               grainsPerSec  = 14.0f;
        if (maxHeightRows + 2U >= capRows)
            grainsPerSec = 55.0f;
        w.meltBudget += grainsPerSec * meltIntervalSec;
        bool meltedAny = false;
        while (w.meltBudget >= 1.0f)
        {
            w.meltBudget -= 1.0f;
            const auto gx = static_cast<std::uint32_t>(
                std::clamp(static_cast<int>(
                               rng.uniform(0.0f, static_cast<float>(w.sandCols))),
                           0,
                           static_cast<int>(w.sandCols) - 1));
            const std::size_t bottomIdx =
                static_cast<std::size_t>(w.sandRows - 1U) * w.sandCols + gx;
            if (w.bottomSand[bottomIdx] != 0U)
            {
                w.bottomSand[bottomIdx] = 0U;
                meltedAny               = true;
            }
        }
        if (meltedAny)
            w.bottomRevision = ++layerRevision;
    }

    void applyPointerBrush(DisplayWorld &w, const PointerState &pointer)
    {
        if (!config.pointerInteractionEnabled || !pointer.valid ||
            !(pointer.displayId == w.display.id))
        {
            return;
        }
        const float speed = std::hypot(pointer.velocityPerSecond.x,
                                       pointer.velocityPerSecond.y);
        if (speed < 110.0f)
            return;

        const float originY = w.bottomBandOriginY();
        if (pointer.position.y >= originY - kPointerBrushRadius &&
            pointer.position.y <= w.floorY + kPointerBrushRadius &&
            w.topUsedRow < w.sandRows)
        {
            const int gx0 = std::max(
                0,
                static_cast<int>(std::floor(
                    (pointer.position.x - kPointerBrushRadius) / kSandCellDip)));
            const int gx1 = std::min(
                static_cast<int>(w.sandCols) - 1,
                static_cast<int>(std::ceil(
                    (pointer.position.x + kPointerBrushRadius) / kSandCellDip)));
            const int gy0 = std::max(
                static_cast<int>(w.topUsedRow),
                static_cast<int>(std::floor(
                    (pointer.position.y - originY - kPointerBrushRadius) /
                    kSandCellDip)));
            const int gy1 = std::min(
                static_cast<int>(w.sandRows) - 1,
                static_cast<int>(std::ceil(
                    (pointer.position.y - originY + kPointerBrushRadius) /
                    kSandCellDip)));

            int  kicked  = 0;
            bool changed = false;
            for (int gy = gy0; gy <= gy1 && kicked < 18; ++gy)
            {
                for (int gx = gx0; gx <= gx1 && kicked < 18; ++gx)
                {
                    const std::size_t idx =
                        static_cast<std::size_t>(gy) * w.sandCols +
                        static_cast<std::uint32_t>(gx);
                    if (w.bottomSand[idx] == 0U)
                        continue;
                    const bool isSurface =
                        gy == 0 ||
                        w.bottomSand[static_cast<std::size_t>(gy - 1) * w.sandCols +
                                     static_cast<std::uint32_t>(gx)] == 0U;
                    if (!isSurface)
                        continue;

                    AvalancheParticle kickedGrain;
                    kickedGrain.pos = {
                        (static_cast<float>(gx) + 0.5f) * kSandCellDip,
                        originY + (static_cast<float>(gy) + 0.5f) * kSandCellDip};
                    kickedGrain.vel = {
                        std::clamp(pointer.velocityPerSecond.x * 0.25f,
                                   -220.0f,
                                   220.0f) +
                            rng.uniform(-65.0f, 65.0f),
                        std::min(-38.0f, pointer.velocityPerSecond.y * 0.18f) -
                            rng.uniform(25.0f, 85.0f)};
                    kickedGrain.shade = w.bottomSand[idx];
                    w.bottomSand[idx] = 0U;
                    pushAvalanche(w, kickedGrain);
                    changed = true;
                    ++kicked;
                }
            }
            if (changed)
                w.bottomRevision = ++layerRevision;
        }

        for (RoofSurface &roof : w.roofs)
        {
            if (roof.dormant || roof.topUsedRow >= roof.rows)
                continue;
            const float roofOriginY =
                roof.topDip - static_cast<float>(roof.rows) * kSandCellDip;
            if (pointer.position.y < roofOriginY - kPointerBrushRadius ||
                pointer.position.y > roof.topDip + kPointerBrushRadius ||
                pointer.position.x < roof.leftDip - kPointerBrushRadius ||
                pointer.position.x > roof.rightDip + kPointerBrushRadius)
            {
                continue;
            }
            const int gx0 = std::max(
                0,
                static_cast<int>(std::floor(
                    (pointer.position.x - roof.leftDip - kPointerBrushRadius) /
                    kSandCellDip)));
            const int gx1 = std::min(
                static_cast<int>(roof.cols) - 1,
                static_cast<int>(std::ceil(
                    (pointer.position.x - roof.leftDip + kPointerBrushRadius) /
                    kSandCellDip)));
            int  kicked  = 0;
            bool changed = false;
            for (int gx = gx0; gx <= gx1 && kicked < 14; ++gx)
            {
                for (std::uint32_t gy = roof.topUsedRow; gy < roof.rows; ++gy)
                {
                    const std::size_t idx =
                        static_cast<std::size_t>(gy) * roof.cols +
                        static_cast<std::uint32_t>(gx);
                    if (roof.cells[idx] != 0U)
                    {
                        AvalancheParticle kickedGrain;
                        kickedGrain.pos = {
                            roof.leftDip +
                                (static_cast<float>(gx) + 0.5f) * kSandCellDip,
                            roofOriginY +
                                (static_cast<float>(gy) + 0.5f) * kSandCellDip};
                        kickedGrain.vel = {
                            std::clamp(pointer.velocityPerSecond.x * 0.25f,
                                       -220.0f,
                                       220.0f) +
                                rng.uniform(-55.0f, 55.0f),
                            -rng.uniform(35.0f, 95.0f)};
                        kickedGrain.shade = roof.cells[idx];
                        roof.cells[idx]   = 0U;
                        pushAvalanche(w, kickedGrain);
                        changed = true;
                        ++kicked;
                        break;
                    }
                }
            }
            if (changed)
                roof.revision = ++layerRevision;
        }
    }

    void stepDisplayWorld(DisplayWorld &w, const TrackedScene &scene, float timeSec)
    {
        ++w.stepParity;
        const float dt     = kFixedStepSeconds;
        const float width  = w.display.logicalSize.width;
        const float height = w.display.logicalSize.height;

        const float nextFloor = computeFloorY(w.display, scene);
        if (nextFloor > w.floorY + 2.0f)
        {
            releaseBottomBandAsAvalanche(w);
            w.floorY = nextFloor;
        }
        else if (std::fabs(nextFloor - w.floorY) > 0.5f)
        {
            w.floorY = nextFloor;
            w.bottomRevision = ++layerRevision;
        }

        updateOverhangs(w, scene);
        reconcileRoofs(w, scene, dt);
        trimToConfiguredCaps(w);
        syncAirborneQuotas(w, SpawnPlacement::topEdgeRespawn, dt);

        const bool pointerValidOnDisplay =
            config.pointerInteractionEnabled && scene.pointer.valid &&
            scene.pointer.displayId == w.display.id;
        const Vec2 curPtr  = scene.pointer.position;
        const Vec2 prevPtr = (pointerValidOnDisplay && w.hasPrevPointer)
                                 ? w.prevPointerPos
                                 : curPtr;
        const Vec2 ptrVel  = pointerValidOnDisplay
                                 ? scene.pointer.velocityPerSecond
                                 : Vec2{};
        if (pointerValidOnDisplay)
        {
            w.prevPointerPos = curPtr;
            w.hasPrevPointer = true;
        }
        else
        {
            w.hasPrevPointer = false;
        }

        const std::uint32_t rCap        = maxRoofRows();
        const float         windInertia = std::min(1.0f, 2.2f * dt);

        // 1. Near-Camera Fast Out-of-Focus Sweeps (Milky Snow Puffs in Twilight, Soft Petal Sweeps in Sakura)
        std::size_t bokehWrite = 0U;
        for (std::size_t i = 0U; i < w.bokeh.size(); ++i)
        {
            BokehParticle b = w.bokeh[i];
            if (b.retiring)
            {
                b.retireAlpha -= b.retireRate * dt;
                if (b.retireAlpha <= 0.02f)
                    continue;
            }
            else if (b.retireAlpha < 1.0f)
            {
                b.retireAlpha = std::min(1.0f, b.retireAlpha + 2.05f * dt);
            }

            const WindSample wind =
                sampleSpatialWind(b.pos.x, b.pos.y, timeSec, config.windStrength);
            if (pointerValidOnDisplay)
            {
                applyMouseAirWake(
                    prevPtr, curPtr, ptrVel, dt, 1.15f, b.pos, b.vel);
            }
            b.vel.x *= 0.94f;
            b.vel.y *= 0.93f;
            b.phase += 0.75f * dt;
            const float desiredVx =
                wind.vx * 1.28f * b.aeroFactor + b.driftX * 0.35f +
                std::sin(b.phase) * 1.8f;
            b.lastVx += (desiredVx - b.lastVx) * windInertia;
            b.pos.x += (b.lastVx + b.vel.x) * dt;
            b.pos.y += std::max(
                12.0f,
                b.speedY * config.fallSpeedScale + wind.vy * 1.1f + b.vel.y) *
                       dt;
            if (b.pos.x < -b.radius * 2.0f)
                b.pos.x += width + b.radius * 4.0f;
            else if (b.pos.x > width + b.radius * 2.0f)
                b.pos.x -= width + b.radius * 4.0f;

            if (b.pos.y - b.radius * 2.0f > height)
            {
                if (b.retiring)
                    continue;
                spawnBokeh(b, w, SpawnPlacement::topEdgeRespawn);
            }
            w.bokeh[bokehWrite++] = b;
        }
        w.bokeh.resize(bokehWrite);

        // 2. Deep + Mid Layer (Twilight Starry Snow Dust & Organic Flocks OR Sakura Far & Mid Gliding Petals)
        std::size_t fluffWrite = 0U;
        for (std::size_t i = 0U; i < w.fluffs.size(); ++i)
        {
            FluffParticle f = w.fluffs[i];
            f.prevPos       = f.pos;
            if (f.retiring)
            {
                f.retireAlpha -= f.retireRate * dt;
                if (f.retireAlpha <= 0.02f)
                    continue;
            }
            else if (f.retireAlpha < 1.0f)
            {
                f.retireAlpha = std::min(1.0f, f.retireAlpha + 2.05f * dt);
            }

            if (f.settling)
            {
                f.pos.y       = std::min(f.settleLimitY, f.pos.y + 3.5f * dt);
                f.settleAlpha -= 3.2f * dt;
                if (f.settleAlpha <= 0.04f)
                {
                    if (f.retiring)
                        continue;
                    spawnFluff(f, w, SpawnPlacement::topEdgeRespawn);
                }
                w.fluffs[fluffWrite++] = f;
                continue;
            }

            const float depthMul =
                f.isStarDust ? (0.45f + 0.55f * f.depth) : 1.0f;
            if (pointerValidOnDisplay)
            {
                applyMouseAirWake(
                    prevPtr, curPtr, ptrVel, dt, depthMul, f.pos, f.vel);
            }
            f.vel.x *= 0.952f;
            f.vel.y *= 0.942f;
            f.phase += f.swayFreq * dt;
            if (f.phase >= kTwoPi)
                f.phase -= kTwoPi;
            f.flutterPhase += f.flutterSpeed * dt;
            if (f.flutterPhase >= kTwoPi * 4.0f)
                f.flutterPhase -= kTwoPi * 4.0f;
            f.rollPhase += 1.55f * dt;

            const WindSample wind = sampleSpatialWind(
                f.pos.x, f.pos.y, timeSec, config.windStrength);
            float desiredVx = 0.0f;
            float moveVy    = 0.0f;
            if (isSakuraMode())
            {
                const float cosG    = std::cos(f.flutterPhase);
                const float fallMod = f.isStarDust
                                          ? (0.65f + 0.45f * std::fabs(cosG))
                                          : (0.45f + 0.68f * std::fabs(cosG));
                desiredVx = wind.vx * depthMul * f.aeroFactor + cosG * f.glideAmp;
                moveVy    = std::max(6.0f,
                                     f.baseSpeedY * fallMod * config.fallSpeedScale +
                                         wind.vy * depthMul + f.vel.y);
            }
            else
            {
                const float microTremor =
                    std::sin(f.phase) * (f.isStarDust ? 0.55f : 1.05f);
                desiredVx = wind.vx * depthMul * f.aeroFactor + microTremor;
                moveVy    = std::max(5.0f,
                                     f.baseSpeedY * config.fallSpeedScale +
                                         wind.vy * depthMul + f.vel.y);
            }
            f.lastVx += (desiredVx - f.lastVx) * windInertia;
            f.pos.x += (f.lastVx + f.vel.x) * dt;
            f.pos.y += moveVy * dt;

            if (f.pos.x < -kSpawnMarginDip)
                f.pos.x += width + kSpawnMarginDip * 2.0f;
            else if (f.pos.x > width + kSpawnMarginDip)
                f.pos.x -= width + kSpawnMarginDip * 2.0f;

            // Check visible spans on stationary window roofs.
            for (RoofSurface &roof : w.roofs)
            {
                if (roof.dormant || !roof.spanContainsX(f.pos.x))
                    continue;
                const auto gx = static_cast<std::uint32_t>(std::clamp(
                    static_cast<int>(
                        std::floor((f.pos.x - roof.leftDip) / kSandCellDip)),
                    0,
                    static_cast<int>(roof.cols) - 1));
                const float surfY = roof.surfaceYAtColumn(gx);
                if (f.prevPos.y <= surfY + 4.0f &&
                    f.pos.y + f.radius * 0.25f >= surfY)
                {
                    if (!config.snowInFrontOfWindows &&
                        isMaskedByOtherWindow(w.overhangRecords, roof.windowId,
                                              f.pos.x, surfY - 1.0f))
                    {
                        continue;
                    }

                    const std::uint32_t allowed =
                        roof.allowedRowsAtColumn(gx, rCap);
                    if (config.accumulationEnabled && allowed > 0U &&
                        roof.columnStackHeight(gx) < allowed)
                    {
                        const int grainCount =
                            isSakuraMode()
                                ? (f.isStarDust ? 2 : 3)
                                : (f.isStarDust
                                       ? (f.depth > 0.45f ? 1 : 0)
                                       : std::clamp(
                                             static_cast<int>(
                                                 std::lround(f.radius * 1.25f)),
                                             2,
                                             5));
                        for (int g = 0; g < grainCount; ++g)
                        {
                            const float jitterX =
                                rng.uniform(-f.radius * 0.8f, f.radius * 0.8f);
                            (void)depositOnRoof(
                                roof,
                                f.pos.x + jitterX,
                                makeGrainShade(rng, f.hasGlint && g == 0));
                        }
                        const float updatedSurfY = roof.surfaceYAtColumn(gx);
                        f.pos.y        = updatedSurfY - f.radius * 0.22f;
                        f.settleLimitY = roof.topDip - 0.6f;
                        f.vel          = {};
                        f.settling     = true;
                    }
                    else
                    {
                        f.pos.y        = surfY - f.radius * 0.22f;
                        f.settleLimitY = surfY;
                        f.vel          = {};
                        f.settling     = true;
                        if (!f.isStarDust && config.accumulationEnabled &&
                            rng.uniform(0.0f, 1.0f) < 0.18f)
                        {
                            AvalancheParticle spindrift;
                            spindrift.pos    = {f.pos.x, surfY - 1.0f};
                            spindrift.vel    = {wind.vx * 0.85f +
                                                    rng.uniform(-12.0f, 12.0f),
                                                rng.uniform(-8.0f, 16.0f)};
                            spindrift.isMist = true;
                            spindrift.life   = 0.85f;
                            spindrift.radius = rng.uniform(3.2f, 5.8f);
                            pushAvalanche(w, spindrift);
                        }
                    }
                    break;
                }
            }
            if (f.settling)
            {
                w.fluffs[fluffWrite++] = f;
                continue;
            }

            // Bottom sandpile landing
            if (f.pos.x >= 0.0f && f.pos.x < width)
            {
                const auto gx = static_cast<std::uint32_t>(std::clamp(
                    static_cast<int>(std::floor(f.pos.x / kSandCellDip)),
                    0,
                    static_cast<int>(w.sandCols) - 1));
                const float surfY = w.bottomSurfaceYAtColumn(gx);
                if (f.pos.y >= surfY)
                {
                    if (config.snowInFrontOfWindows ||
                        !columnShadowedBelow(w.overhangs, f.pos.x, surfY - 6.0f))
                    {
                        const int grainCount =
                            isSakuraMode()
                                ? (f.isStarDust ? 2 : 4)
                                : (f.isStarDust
                                       ? (f.depth > 0.35f ? 2 : 1)
                                       : std::clamp(
                                             static_cast<int>(
                                                 std::lround(f.radius * 1.45f)),
                                             3,
                                             7));
                        for (int g = 0; g < grainCount; ++g)
                        {
                            const float jitterX =
                                rng.uniform(-f.radius, f.radius);
                            depositOnBottomSand(
                                w,
                                f.pos.x + jitterX,
                                surfY,
                                makeGrainShade(rng, f.hasGlint && g == 0));
                        }
                    }
                    f.pos.y        = surfY - f.radius * 0.2f;
                    f.settleLimitY = surfY;
                    f.vel          = {};
                    f.settling     = true;
                    w.fluffs[fluffWrite++] = f;
                    continue;
                }
            }
            if (f.pos.y > height + 12.0f)
            {
                if (f.retiring)
                    continue;
                spawnFluff(f, w, SpawnPlacement::topEdgeRespawn);
            }
            w.fluffs[fluffWrite++] = f;
        }
        w.fluffs.resize(fluffWrite);

        // 3. Near Hero Layer (Pearlescent Blossom Crystals in Twilight OR Large Foreground Sakura Petals)
        std::size_t crystalWrite = 0U;
        for (std::size_t i = 0U; i < w.crystals.size(); ++i)
        {
            CrystalParticle c = w.crystals[i];
            c.prevPos         = c.pos;
            if (c.retiring)
            {
                c.retireAlpha -= c.retireRate * dt;
                if (c.retireAlpha <= 0.02f)
                    continue;
            }
            else if (c.retireAlpha < 1.0f)
            {
                c.retireAlpha = std::min(1.0f, c.retireAlpha + 2.05f * dt);
            }

            if (pointerValidOnDisplay && !c.settling)
            {
                applyMouseAirWake(
                    prevPtr, curPtr, ptrVel, dt, 1.08f, c.pos, c.vel);
            }
            c.vel.x *= 0.955f;
            c.vel.y *= 0.945f;
            c.angle += (c.settling ? c.spinSpeed * 0.15f : c.spinSpeed) * dt;
            c.flutterPhase += c.flutterSpeed * dt;
            c.rollPhase += 1.55f * dt;

            if (c.settling)
            {
                c.pos.y       = std::min(c.settleLimitY, c.pos.y + 3.0f * dt);
                c.settleAlpha -= 2.4f * dt;
                if (c.settleAlpha <= 0.04f)
                {
                    if (c.retiring)
                        continue;
                    spawnCrystal(c, w, SpawnPlacement::topEdgeRespawn);
                }
                w.crystals[crystalWrite++] = c;
                continue;
            }

            const WindSample wind =
                sampleSpatialWind(c.pos.x, c.pos.y, timeSec, config.windStrength);
            float desiredVx = 0.0f;
            float moveVy    = 0.0f;
            if (isSakuraMode())
            {
                const float cosG = std::cos(c.flutterPhase);
                if (c.autorotate)
                {
                    desiredVx = wind.vx * c.aeroFactor + cosG * 14.0f;
                    moveVy    = std::max(6.0f,
                                         c.baseSpeedY * 0.90f * config.fallSpeedScale +
                                             wind.vy * 0.85f + c.vel.y);
                }
                else
                {
                    desiredVx = wind.vx * 1.05f * c.aeroFactor + cosG * c.glideAmp;
                    const float fallMod = 0.42f + 0.72f * std::fabs(cosG);
                    moveVy = std::max(6.0f,
                                      c.baseSpeedY * fallMod * config.fallSpeedScale +
                                          wind.vy * 0.85f + c.vel.y);
                }
            }
            else
            {
                const float microFlutter = std::sin(c.flutterPhase * 0.55f) * 1.4f;
                desiredVx = wind.vx * 0.92f * c.aeroFactor + microFlutter;
                moveVy    = std::max(8.0f,
                                     c.baseSpeedY * config.fallSpeedScale +
                                         wind.vy * 0.85f + c.vel.y);
            }
            c.lastVx += (desiredVx - c.lastVx) * windInertia;
            c.pos.x += (c.lastVx + c.vel.x) * dt;
            c.pos.y += moveVy * dt;

            if (c.pos.x < -kSpawnMarginDip)
                c.pos.x += width + kSpawnMarginDip * 2.0f;
            else if (c.pos.x > width + kSpawnMarginDip)
                c.pos.x -= width + kSpawnMarginDip * 2.0f;

            for (RoofSurface &roof : w.roofs)
            {
                if (roof.dormant || !roof.spanContainsX(c.pos.x))
                    continue;
                const auto gx = static_cast<std::uint32_t>(std::clamp(
                    static_cast<int>(
                        std::floor((c.pos.x - roof.leftDip) / kSandCellDip)),
                    0,
                    static_cast<int>(roof.cols) - 1));
                const float surfY = roof.surfaceYAtColumn(gx);
                if (c.prevPos.y <= surfY + 5.5f &&
                    c.pos.y + c.radius * 0.22f >= surfY)
                {
                    if (!config.snowInFrontOfWindows &&
                        isMaskedByOtherWindow(w.overhangRecords, roof.windowId,
                                              c.pos.x, surfY - 1.0f))
                    {
                        continue;
                    }

                    const std::uint32_t allowed =
                        roof.allowedRowsAtColumn(gx, rCap);
                    if (config.accumulationEnabled && allowed > 0U &&
                        roof.columnStackHeight(gx) < allowed)
                    {
                        for (int g = 0; g < 5; ++g)
                        {
                            (void)depositOnRoof(
                                roof,
                                c.pos.x +
                                    rng.uniform(-c.radius * 0.5f, c.radius * 0.5f),
                                makeGrainShade(rng, g < 2));
                        }
                    }
                    const float updatedSurfY = roof.surfaceYAtColumn(gx);
                    c.pos.y        = updatedSurfY - c.radius * 0.28f;
                    c.settleLimitY = std::min(updatedSurfY, roof.topDip - 1.2f);
                    c.vel          = {};
                    c.settling     = true;
                    break;
                }
            }
            if (c.settling)
            {
                w.crystals[crystalWrite++] = c;
                continue;
            }

            if (c.pos.x >= 0.0f && c.pos.x < width)
            {
                const auto gx = static_cast<std::uint32_t>(std::clamp(
                    static_cast<int>(std::floor(c.pos.x / kSandCellDip)),
                    0,
                    static_cast<int>(w.sandCols) - 1));
                const float surfY = w.bottomSurfaceYAtColumn(gx);
                if (c.pos.y + c.radius * 0.2f >= surfY)
                {
                    if (config.snowInFrontOfWindows ||
                        !columnShadowedBelow(w.overhangs, c.pos.x, surfY - 6.0f))
                    {
                        for (int g = 0; g < 6; ++g)
                        {
                            depositOnBottomSand(
                                w,
                                c.pos.x + rng.uniform(-c.radius * 0.55f,
                                                      c.radius * 0.55f),
                                surfY,
                                makeGrainShade(rng, g < 2));
                        }
                    }
                    c.pos.y        = surfY - c.radius * 0.25f;
                    c.settleLimitY = surfY;
                    c.vel          = {};
                    c.settling     = true;
                    w.crystals[crystalWrite++] = c;
                    continue;
                }
            }
            if (c.pos.y > height + 24.0f)
            {
                if (c.retiring)
                    continue;
                spawnCrystal(c, w, SpawnPlacement::topEdgeRespawn);
            }
            w.crystals[crystalWrite++] = c;
        }
        w.crystals.resize(crystalWrite);

        // 4. High-Gravity Avalanche Grains ("哗"地前景倾泻!) & Spindrift Mist
        std::size_t writeIdx = 0;
        for (std::size_t i = 0; i < w.avalanche.size(); ++i)
        {
            AvalancheParticle a = w.avalanche[i];
            if (a.delay > 0.0f)
            {
                a.delay -= dt;
                w.avalanche[writeIdx++] = a;
                continue;
            }
            if (a.isMist)
            {
                a.life -= 1.85f * dt;
                if (a.life > 0.02f)
                {
                    const WindSample mistWind = sampleSpatialWind(
                        a.pos.x, a.pos.y, timeSec, config.windStrength);
                    a.pos.x += (a.vel.x + mistWind.vx * 0.45f) * dt;
                    a.pos.y += (a.vel.y + mistWind.vy * 0.35f) * dt;
                    a.radius += 5.0f * dt;
                    w.avalanche[writeIdx++] = a;
                }
                continue;
            }

            const Vec2 prev = a.pos;
            a.vel.y = std::min(kAvalancheMaxSpeedY, a.vel.y + kAvalancheGravity * dt);
            a.vel.x *= 0.992f;
            a.pos.x += a.vel.x * dt;
            a.pos.y += a.vel.y * dt;

            if (a.pos.x < 0.0f || a.pos.x >= width || a.pos.y > height + 8.0f)
                continue;

            bool landedOnRoof = false;
            if (a.vel.y > 0.0f)
            {
                for (RoofSurface &roof : w.roofs)
                {
                    if (roof.dormant || !roof.spanContainsX(a.pos.x))
                        continue;
                    const auto gx = static_cast<std::uint32_t>(std::clamp(
                        static_cast<int>(
                            std::floor((a.pos.x - roof.leftDip) / kSandCellDip)),
                        0,
                        static_cast<int>(roof.cols) - 1));
                    const float surfY = roof.surfaceYAtColumn(gx);
                    if (prev.y <= surfY + 3.0f && a.pos.y >= surfY)
                    {
                        if (roof.columnStackHeight(gx) <
                            roof.allowedRowsAtColumn(gx, rCap))
                        {
                            landedOnRoof = depositOnRoof(roof, a.pos.x, a.shade);
                        }
                        break;
                    }
                }
            }
            if (landedOnRoof)
                continue;

            const auto gx = static_cast<std::uint32_t>(std::clamp(
                static_cast<int>(std::floor(a.pos.x / kSandCellDip)),
                0,
                static_cast<int>(w.sandCols) - 1));
            const float surfY = w.bottomSurfaceYAtColumn(gx);
            if (a.pos.y >= surfY)
            {
                depositOnBottomSand(w, a.pos.x, surfY, a.shade);
                continue;
            }

            w.avalanche[writeIdx++] = a;
        }
        w.avalanche.resize(writeIdx);

        // 5. Pointer surface sand brushing + cellular sandpile sliding + melt
        applyPointerBrush(w, scene.pointer);

        for (RoofSurface &roof : w.roofs)
        {
            if (roof.dormant)
                continue;
            if (stepSandGrid(roof.cells,
                             roof.cols,
                             roof.rows,
                             roof.topUsedRow,
                             w.stepParity,
                             &w,
                             &roof))
            {
                roof.revision = ++layerRevision;
            }
        }

        if (stepSandGrid(w.bottomSand,
                         w.sandCols,
                         w.sandRows,
                         w.topUsedRow,
                         w.stepParity,
                         nullptr,
                         nullptr))
        {
            w.bottomRevision = ++layerRevision;
        }

        applyBottomMelt(w);
    }
};

DreamySnowEngine::DreamySnowEngine(std::uint32_t seed)
    : impl_(std::make_unique<Impl>())
{
    impl_->seed = seed;
    impl_->rng.seed(seed);
}

DreamySnowEngine::~DreamySnowEngine() = default;
DreamySnowEngine::DreamySnowEngine(DreamySnowEngine &&) noexcept = default;
DreamySnowEngine &DreamySnowEngine::operator=(DreamySnowEngine &&) noexcept = default;

void DreamySnowEngine::setSeed(std::uint32_t seed) noexcept
{
    impl_->seed = seed;
    impl_->rng.seed(seed);
}

std::uint32_t DreamySnowEngine::seed() const noexcept
{
    return impl_->seed;
}

void DreamySnowEngine::setConfig(const DreamySnowConfig &config)
{
    const DreamySnowConfig normalized      = normalizeDreamySnowConfig(config);
    const DreamyPalette    previousPalette = impl_->config.palette;
    const bool             accumulationTurnedOff =
        impl_->config.accumulationEnabled && !normalized.accumulationEnabled;
    const bool modeSwitched = (previousPalette != normalized.palette);
    impl_->config           = normalized;
    if (accumulationTurnedOff)
        clearAccumulatedSnow();
    for (DisplayWorld &w : impl_->worlds)
    {
        impl_->trimToConfiguredCaps(w);
        if (modeSwitched)
        {
            impl_->transitionPaletteWithInheritedProgress(w, previousPalette);
        }
        else
        {
            // Mark retiring excess immediately if lowered, while density increases
            // trickle smoothly from the top during 60Hz simulation steps (dt > 0).
            impl_->syncAirborneQuotas(w, Impl::SpawnPlacement::topEdgeRespawn, 0.0f);
        }
    }
}

const DreamySnowConfig &DreamySnowEngine::config() const noexcept
{
    return impl_->config;
}

void DreamySnowEngine::clearAccumulatedSnow()
{
    for (DisplayWorld &w : impl_->worlds)
    {
        std::fill(w.bottomSand.begin(), w.bottomSand.end(), std::uint8_t{0});
        w.topUsedRow = w.sandRows;
        w.bottomRevision = ++impl_->layerRevision;
        for (RoofSurface &r : w.roofs)
        {
            std::fill(r.cells.begin(), r.cells.end(), std::uint8_t{0});
            r.topUsedRow = r.rows;
            r.revision = ++impl_->layerRevision;
        }
        w.avalanche.clear();
    }
}

void DreamySnowEngine::reset(const TrackedScene &scene)
{
    impl_->rng.seed(impl_->seed);
    impl_->worlds.clear();
    impl_->tickCount = 0;
    reconcileDisplayTopology(scene);
}

void DreamySnowEngine::reconcileDisplayTopology(const TrackedScene &scene)
{
    std::vector<DisplayWorld> nextWorlds;
    nextWorlds.reserve(scene.displays.size());

    for (const DisplaySnapshot &disp : scene.displays)
    {
        if (!isValidDisplay(disp))
            continue;

        DisplayWorld *existing = impl_->findWorld(disp.id);
        const auto neededCols = static_cast<std::uint32_t>(
            std::ceil(disp.logicalSize.width / kSandCellDip));
        if (existing != nullptr && existing->sandCols == neededCols &&
            std::fabs(existing->display.logicalSize.height -
                      disp.logicalSize.height) < 1.0f)
        {
            existing->display = disp;
            nextWorlds.push_back(std::move(*existing));
            continue;
        }

        DisplayWorld fresh;
        fresh.display    = disp;
        fresh.floorY     = computeFloorY(disp, scene);
        fresh.sandCols   = neededCols;
        fresh.sandRows   = kBottomBandRows;
        fresh.topUsedRow = fresh.sandRows;
        fresh.bottomRevision = ++impl_->layerRevision;
        fresh.bottomSand.assign(
            static_cast<std::size_t>(fresh.sandCols) * fresh.sandRows, 0U);
        impl_->updateOverhangs(fresh, scene);
        impl_->syncAirborneQuotas(fresh, Impl::SpawnPlacement::skyColumnEntry, 0.0f);
        nextWorlds.push_back(std::move(fresh));
    }

    impl_->worlds = std::move(nextWorlds);
}

void DreamySnowEngine::step(const TrackedScene &scene)
{
    reconcileDisplayTopology(scene);
    const float timeSec = static_cast<float>(impl_->tickCount) * kFixedStepSeconds;
    for (DisplayWorld &w : impl_->worlds)
        impl_->stepDisplayWorld(w, scene, timeSec);
    ++impl_->tickCount;
}

void DreamySnowEngine::buildRenderFrame(DisplayId          displayId,
                                        DreamyRenderFrame &frame) const
{
    const bool displayChanged = frame.displayId != displayId;
    frame.displayId      = displayId;
    frame.palette        = impl_->config.palette;
    frame.useLightBackdropContrast =
        (impl_->config.backdropMode == DreamyBackdropMode::lightBackdrop);
    frame.simulationTick = impl_->tickCount;
    frame.bokeh.clear();
    frame.fluffs.clear();
    frame.crystals.clear();
    frame.avalanche.clear();
    frame.windowMasks.clear();

    const DisplayWorld *w = impl_->findWorld(displayId);
    if (w == nullptr)
    {
        frame.logicalSize                = {};
        frame.pixelSize                  = {};
        frame.devicePixelsPerLogicalUnit = {1.0f, 1.0f};
        frame.bottomSand.gridWidth       = 0;
        frame.bottomSand.gridHeight      = 0;
        frame.bottomSand.cells.clear();
        frame.bottomSand.isEmpty = true;
        frame.roofPiles.clear();
        return;
    }

    frame.logicalSize                = w->display.logicalSize;
    frame.pixelSize                  = w->display.pixelSize;
    frame.devicePixelsPerLogicalUnit = w->display.devicePixelsPerLogicalUnit;
    if (!impl_->config.snowInFrontOfWindows)
        frame.windowMasks = w->overhangs;

    const bool softenAirborne = impl_->config.snowInFrontOfWindows &&
                                !w->overhangs.empty();
    const bool twilight = impl_->isTwilightMode();
    const bool sakura   = impl_->isSakuraMode();
    const float nowSec  = static_cast<float>(impl_->tickCount) * kFixedStepSeconds;

    frame.bokeh.reserve(w->bokeh.size());
    for (const BokehParticle &b : w->bokeh)
    {
        const float angle =
            std::atan2(b.speedY * impl_->config.fallSpeedScale, b.lastVx);
        const float fade = softenAirborne
                               ? windowInteriorFade(w->overhangs, b.pos.x, b.pos.y)
                               : 0.0f;
        const float fadeFactor =
            sakura ? (1.0f - 0.76f * fade) : (1.0f - 0.74f * fade);
        frame.bokeh.push_back({b.pos,
                               b.radius,
                               b.opacity * b.retireAlpha * fadeFactor,
                               angle,
                               b.colorIndex,
                               b.isNearLensPuff,
                               b.aspectX,
                               b.aspectY});
    }

    frame.fluffs.reserve(w->fluffs.size());
    for (const FluffParticle &f : w->fluffs)
    {
        float glint     = 0.0f;
        float opacity   = f.baseOpacity * f.settleAlpha * f.retireAlpha;
        float angleRad  = 0.0f;
        float stretchX  = f.stretchX;
        float squashY   = 1.0f;
        const float effRadius =
            f.settling ? f.radius * (0.52f + 0.48f * f.settleAlpha) : f.radius;

        if (twilight)
        {
            if (f.isStarDust)
            {
                if (f.hasGlint && !f.settling)
                {
                    const float flash = std::pow(
                        std::max(0.0f, std::cos(f.flutterPhase)), 14.0f);
                    opacity = std::min(1.0f,
                                       (f.baseOpacity + flash * 0.45f) *
                                           f.settleAlpha * f.retireAlpha);
                }
            }
            else
            {
                constexpr float kHalfPi = 1.57079632679f;
                const float     vy =
                    std::max(5.0f, f.baseSpeedY * impl_->config.fallSpeedScale);
                const float flightAngle = std::atan2(vy, f.lastVx) - kHalfPi;
                angleRad = flightAngle * 0.55f + std::sin(f.phase) * 0.20f;
                squashY  = 0.68f + 0.32f * std::fabs(std::cos(f.flutterPhase * 0.65f));
                if (f.hasGlint && !f.settling)
                {
                    glint = std::pow(
                                std::max(0.0f, std::cos(f.flutterPhase * 1.25f)),
                                14.0f) *
                            f.retireAlpha;
                }
            }
        }
        else if (sakura)
        {
            const float cosG = std::cos(f.flutterPhase);
            const float sinG = std::sin(f.flutterPhase);
            const WindSample wNow = sampleSpatialWind(
                f.pos.x, f.pos.y, nowSec, impl_->config.windStrength);
            angleRad = std::atan2(cosG * f.glideAmp + wNow.vx * 0.5f, 46.0f) *
                           0.68f +
                       std::sin(f.rollPhase * 0.5f) * 0.18f;
            stretchX = 0.58f + 0.42f * std::fabs(sinG);
            squashY  = 0.70f + 0.30f * std::fabs(std::cos(f.rollPhase));
        }

        const float fade = softenAirborne
                               ? windowInteriorFade(w->overhangs, f.pos.x, f.pos.y)
                               : 0.0f;
        const float fadeFactor =
            sakura ? (1.0f - (f.isStarDust ? 0.68f : 0.70f) * fade)
                   : (1.0f - 0.62f * fade);
        frame.fluffs.push_back({f.pos,
                                effRadius,
                                opacity * fadeFactor,
                                glint * (1.0f - 0.88f * fade),
                                angleRad,
                                stretchX,
                                squashY,
                                f.variant,
                                f.isStarDust});
    }

    frame.crystals.reserve(w->crystals.size());
    for (const CrystalParticle &c : w->crystals)
    {
        float tiltX    = 0.58f + 0.42f * std::fabs(std::cos(c.flutterPhase * 0.5f));
        float tiltY    = 1.0f;
        float effAngle = c.angle;
        const float effRadius =
            c.settling ? c.radius * (0.58f + 0.42f * c.settleAlpha) : c.radius;
        float shimmer = 0.0f;
        float opacity = c.settleAlpha * c.retireAlpha;

        if (twilight)
        {
            opacity *= 0.90f;
            if (!c.settling)
            {
                shimmer = std::pow(
                              std::max(0.0f, std::cos(c.flutterPhase * 1.35f)),
                              10.0f) *
                          c.retireAlpha;
            }
        }
        else
        {
            // Sakura foreground close-up petal poses (vivid & readable glide-stall-tumble)
            if (c.autorotate)
            {
                tiltX = 0.56f + 0.44f * std::fabs(std::cos(c.rollPhase));
                tiltY = 0.78f + 0.22f * std::sin(c.flutterPhase);
            }
            else
            {
                const float cosG = std::cos(c.flutterPhase);
                const float sinG = std::sin(c.flutterPhase);
                const WindSample wNow = sampleSpatialWind(
                    c.pos.x, c.pos.y, nowSec, impl_->config.windStrength);
                effAngle = std::atan2(cosG * c.glideAmp + wNow.vx * 0.5f, 48.0f) *
                               0.72f +
                           std::sin(c.rollPhase * 0.5f) * 0.16f;
                tiltX = 0.56f + 0.44f * std::fabs(sinG);
                tiltY = 0.68f + 0.32f * std::fabs(std::cos(c.rollPhase));
            }
            opacity *= 0.96f;
        }

        const float fade = softenAirborne
                               ? windowInteriorFade(w->overhangs, c.pos.x, c.pos.y)
                               : 0.0f;
        const float fadeFactor =
            sakura ? (1.0f - 0.78f * fade) : (1.0f - 0.74f * fade);
        frame.crystals.push_back(
            {c.pos,
             effRadius,
             effAngle,
             tiltX,
             opacity * fadeFactor,
             shimmer * (1.0f - 0.90f * fade),
             c.variant,
             tiltY});
    }

    frame.avalanche.reserve(w->avalanche.size());
    for (const AvalancheParticle &a : w->avalanche)
    {
        if (a.delay > 0.0f)
            continue;
        frame.avalanche.push_back(
            {a.pos, a.radius, a.isMist ? a.life * 0.48f : 1.0f, a.shade, a.isMist});
    }

    if (displayChanged || frame.bottomSand.revision != w->bottomRevision ||
        frame.bottomSand.gridWidth != w->sandCols ||
        frame.bottomSand.gridHeight != w->sandRows ||
        frame.bottomSand.cells.size() != w->bottomSand.size())
    {
        frame.bottomSand.cells = w->bottomSand;
    }
    frame.bottomSand.originY    = w->bottomBandOriginY();
    frame.bottomSand.cellDip    = kSandCellDip;
    frame.bottomSand.gridWidth  = w->sandCols;
    frame.bottomSand.gridHeight = w->sandRows;
    frame.bottomSand.revision   = w->bottomRevision;
    frame.bottomSand.isEmpty    = w->topUsedRow >= w->sandRows;

    std::size_t roofCount = 0;
    for (const RoofSurface &r : w->roofs)
    {
        if (r.dormant || r.topUsedRow >= r.rows)
            continue;
        if (roofCount == frame.roofPiles.size())
            frame.roofPiles.emplace_back();
        DreamyRoofPile &pile = frame.roofPiles[roofCount++];
        if (displayChanged || pile.windowId != r.windowId ||
            pile.revision != r.revision || pile.cells.size() != r.cells.size())
        {
            pile.cells = r.cells;
        }
        pile.windowId     = r.windowId;
        pile.leftDip      = r.leftDip;
        pile.baseYDip     = r.topDip;
        pile.cellDip      = kSandCellDip;
        pile.gridWidth    = r.cols;
        pile.gridHeight   = r.rows;
        pile.revision           = r.revision;
        pile.visibleSpans       = r.visibleSpans;
        pile.visibleSpanHeights = r.visibleSpanHeights;
    }
    frame.roofPiles.resize(roofCount);
}

DreamyEngineStats DreamySnowEngine::stats() const noexcept
{
    DreamyEngineStats s;
    s.displayCount = impl_->worlds.size();
    s.tickCount    = impl_->tickCount;
    for (const DisplayWorld &w : impl_->worlds)
    {
        s.airborneFlakeCount +=
            w.bokeh.size() + w.fluffs.size() + w.crystals.size();
        s.avalancheCount += w.avalanche.size();
        for (std::uint32_t gy = w.topUsedRow; gy < w.sandRows; ++gy)
        {
            const std::size_t off = static_cast<std::size_t>(gy) * w.sandCols;
            for (std::uint32_t gx = 0; gx < w.sandCols; ++gx)
            {
                if (w.bottomSand[off + gx] != 0U)
                    ++s.sandGrainCount;
            }
        }
        for (const RoofSurface &r : w.roofs)
        {
            for (std::uint32_t gy = r.topUsedRow; gy < r.rows; ++gy)
            {
                const std::size_t off = static_cast<std::size_t>(gy) * r.cols;
                for (std::uint32_t gx = 0; gx < r.cols; ++gx)
                {
                    if (r.cells[off + gx] != 0U)
                        ++s.roofGrainCount;
                }
            }
        }
    }
    return s;
}

}  // namespace yuki
