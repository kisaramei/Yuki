#include "yuki/config/SnowConfig.h"
#include "yuki/geometry/Types.h"
#include "yuki/render/RenderFrame.h"
#include "yuki/scene/SceneTracker.h"
#include "yuki/simulation/DeterministicRng.h"
#include "yuki/simulation/FixedStepScheduler.h"
#include "yuki/simulation/SnowSimulation.h"

#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string_view>

namespace
{
class TestContext
{
  public:
    void check(bool condition, std::string_view message)
    {
        ++checks_;
        if (!condition)
        {
            ++failures_;
            std::cerr << "FAIL: " << message << '\n';
        }
    }

    [[nodiscard]] int finish() const
    {
        if (failures_ == 0)
        {
            std::cout << "PASS: " << checks_ << " core checks\n";
            return 0;
        }

        std::cerr << "FAILED: " << failures_ << " of " << checks_
                  << " core checks\n";
        return 1;
    }

  private:
    int checks_   = 0;
    int failures_ = 0;
};

[[nodiscard]] bool near(float lhs, float rhs, float tolerance = 0.0001f)
{
    return std::fabs(lhs - rhs) <= tolerance;
}

[[nodiscard]] yuki::TrackedScene makeScene(float width = 800.0f,
                                           float height = 600.0f)
{
    yuki::TrackedScene scene;
    scene.revision             = 1;
    scene.timestampNanoseconds = 1'000'000'000;
    yuki::DisplaySnapshot display;
    display.id          = {1};
    display.logicalSize = {width, height};
    scene.displays.push_back(display);
    return scene;
}

[[nodiscard]] bool framesEqual(const yuki::RenderFrame &lhs,
                               const yuki::RenderFrame &rhs)
{
    if (!(lhs.displayId == rhs.displayId) ||
        !(lhs.logicalSize == rhs.logicalSize) ||
        lhs.simulationTick != rhs.simulationTick ||
        lhs.particles.size() != rhs.particles.size())
        return false;

    for (std::size_t index = 0; index < lhs.particles.size(); ++index)
    {
        const auto &left  = lhs.particles[index];
        const auto &right = rhs.particles[index];
        if (!(left.center == right.center) || left.radius != right.radius ||
            left.opacity != right.opacity ||
            left.visualVariant != right.visualVariant)
            return false;
    }
    return true;
}

void testGeometryAndConfig(TestContext &test)
{
    const yuki::Range range{1.0f, 3.0f};
    test.check(range.contains(1.0f), "half-open range contains its start");
    test.check(range.contains(2.999f), "half-open range contains its interior");
    test.check(!range.contains(3.0f), "half-open range excludes its end");
    test.check(yuki::intersection(range, {2.0f, 4.0f}) ==
                   yuki::Range{2.0f, 3.0f},
               "range intersection is exact");

    const yuki::Rect rect{10.0f, 20.0f, 30.0f, 40.0f};
    test.check(rect.contains({10.0f, 20.0f}),
               "half-open rect contains top-left");
    test.check(!rect.contains({30.0f, 20.0f}),
               "half-open rect excludes right edge");
    test.check(!rect.contains({10.0f, 40.0f}),
               "half-open rect excludes bottom edge");
    test.check(rect.size() == yuki::Size{20.0f, 20.0f},
               "rect reports its size");

    yuki::SnowConfig invalid;
    invalid.flakeCount     = 6000;
    invalid.fallSpeedScale = std::numeric_limits<float>::infinity();
    invalid.windStrength   = -100.0f;
    const yuki::SnowConfig normalized = yuki::normalizeSnowConfig(invalid);
    test.check(normalized.flakeCount == yuki::kMaximumFlakeCount,
               "particle count is bounded");
    test.check(normalized.fallSpeedScale == 1.0f,
               "non-finite fall speed returns to default");
    test.check(normalized.windStrength == yuki::kMinimumWindStrength,
               "wind is clamped to its documented range");
    test.check(yuki::isValidSnowConfig(normalized),
               "normalized config is valid");
}

void testDeterministicRng(TestContext &test)
{
    yuki::DeterministicRng raw(5489U);
    constexpr std::uint32_t expected[] = {
        3499211612U, 581869302U, 3890346734U, 3586334585U, 545404204U};
    for (const std::uint32_t value : expected)
        test.check(raw.nextU32() == value, "MT raw golden sequence matches");

    yuki::DeterministicRng mapped(5489U);
    const float firstUnit = mapped.uniform01();
    test.check(std::bit_cast<std::uint32_t>(firstUnit) == 0x3F5091BBU,
               "integer-to-float mapping has a fixed golden value");
    test.check(firstUnit >= 0.0f && firstUnit < 1.0f,
               "uniform mapping remains half-open");

    yuki::DeterministicRng extreme(7U);
    const float extremeValue = extreme.uniform(
        -std::numeric_limits<float>::max(),
        std::numeric_limits<float>::max());
    test.check(std::isfinite(extremeValue),
               "finite extreme uniform bounds cannot overflow the result");

    yuki::DeterministicRng normalGolden(yuki::SnowSimulation::kDefaultSeed);
    constexpr std::uint32_t expectedNormalBits[] = {
        0x4008FA00U, 0x40FB6E34U, 0x408714BCU};
    for (const std::uint32_t bits : expectedNormalBits)
    {
        test.check(std::bit_cast<std::uint32_t>(
                       normalGolden.normal(5.0f, 2.0f)) == bits,
                   "fixed twelve-sample normal algorithm matches golden bits");
    }

    yuki::DeterministicRng left(20260812U);
    yuki::DeterministicRng right(20260812U);
    for (int index = 0; index < 32; ++index)
    {
        test.check(left.uniform(-5.0f, 9.0f) == right.uniform(-5.0f, 9.0f),
                   "uniform replay is exact");
        test.check(left.normal(3.0f, 2.0f) == right.normal(3.0f, 2.0f),
                   "fixed normal sampler replay is exact");
    }
}

void testFixedStepScheduler(TestContext &test)
{
    using namespace std::chrono_literals;
    yuki::FixedStepScheduler scheduler;

    const auto half = scheduler.consume(8'333'333ns);
    test.check(half.steps == 0 && half.droppedSteps == 0,
               "sub-step time is accumulated");
    test.check(half.interpolationAlpha > 0.49 &&
                   half.interpolationAlpha < 0.51,
               "sub-step alpha is reported");

    const auto completed = scheduler.consume(8'333'334ns);
    test.check(completed.steps == 1,
               "two half intervals produce one exact fixed step");

    const auto pause = scheduler.consume(1s);
    test.check(pause.steps == yuki::FixedStepScheduler::kMaximumCatchUpSteps,
               "catch-up is capped at four steps");
    test.check(pause.droppedSteps == 56,
               "excess one-second pause work is dropped");
    test.check(scheduler.totalDroppedSteps() == 56,
               "dropped fixed steps are observable");

    scheduler.reset();
    const auto resetPlan = scheduler.consume(0ns);
    test.check(resetPlan.steps == 0 && scheduler.totalDroppedSteps() == 0,
               "scheduler reset clears pause debt");
}

void testPointerHistory(TestContext &test)
{
    yuki::SceneTracker tracker;
    yuki::DesktopSnapshot snapshot;
    snapshot.revision             = 1;
    snapshot.timestampNanoseconds = 1'000'000'000;
    snapshot.pointer.valid        = true;
    snapshot.pointer.position     = {10.0f, 20.0f};

    auto scene = tracker.reconcile(snapshot);
    test.check(scene.pointer.valid && !scene.pointer.moving,
               "first pointer sample establishes a baseline only");

    snapshot.revision             = 2;
    snapshot.timestampNanoseconds = 2'000'000'000;
    snapshot.pointer.position     = {20.0f, 20.0f};
    scene = tracker.reconcile(snapshot);
    test.check(scene.pointer.moving,
               "later pointer displacement is detected");
    test.check(near(scene.pointer.velocityPerSecond.x, 10.0f) &&
                   near(scene.pointer.velocityPerSecond.y, 0.0f),
               "pointer velocity uses monotonic sample time");

    snapshot.revision             = 3;
    snapshot.timestampNanoseconds = 3'000'000'000;
    scene = tracker.reconcile(snapshot);
    test.check(!scene.pointer.moving,
               "stationary sample advances pointer history");

    snapshot.pointer.valid = false;
    tracker.reconcile(snapshot);
    snapshot.pointer.valid        = true;
    snapshot.timestampNanoseconds = 4'000'000'000;
    snapshot.pointer.position     = {100.0f, 100.0f};
    scene = tracker.reconcile(snapshot);
    test.check(!scene.pointer.moving,
               "first valid sample after loss rebuilds the baseline");
}

void testCountsValidityAndHeadlessFrames(TestContext &test)
{
    const auto scene = makeScene();
    yuki::SnowConfig config;
    yuki::SnowSimulation simulation;
    simulation.reset(1234U, scene, config);

    auto stats = simulation.stats();
    test.check(stats.particleCount == 1000 &&
                   stats.invalidParticleCount == 0,
               "default headless simulation starts with 1000 valid particles");
    auto frame = simulation.buildRenderFrame({1});
    test.check(frame.particles.size() == 1000,
               "headless simulation produces a complete RenderFrame");

    config.flakeCount = 0;
    simulation.setConfig(config);
    test.check(simulation.stats().particleCount == 0,
               "particle count can change to zero");

    config.flakeCount = 5000;
    simulation.setConfig(config);
    test.check(simulation.stats().particleCount == 5000,
               "particle count can grow from zero to 5000");
    frame = simulation.buildRenderFrame({1});
    bool usesRespawnBand = frame.particles.size() == 5000;
    for (const auto &particle : frame.particles)
    {
        usesRespawnBand = usesRespawnBand && particle.center.y >= -50.0f &&
                          particle.center.y < -10.0f;
    }
    test.check(usesRespawnBand,
               "runtime zero-to-5000 growth uses the top respawn band");
    bool everyStepValid = true;
    for (int step = 0; step < 180; ++step)
    {
        simulation.step(scene);
        everyStepValid = everyStepValid &&
                         simulation.stats().invalidParticleCount == 0;
    }
    test.check(everyStepValid,
               "all 5000 particles remain valid after every fixed step");
    stats = simulation.stats();
    test.check(stats.particleCount == 5000 &&
                   stats.invalidParticleCount == 0,
               "5000 particles remain finite through complete simulation");
    frame = simulation.buildRenderFrame({1});
    bool finite = frame.particles.size() == 5000;
    for (const auto &particle : frame.particles)
    {
        finite = finite && yuki::isFinite(particle.center) &&
                 std::isfinite(particle.radius) && particle.radius > 0.0f &&
                 std::isfinite(particle.opacity) && particle.opacity >= 0.0f &&
                 particle.opacity <= 1.0f;
    }
    test.check(finite, "RenderFrame contains no NaN or infinity");
}

void testForces(TestContext &test)
{
    const auto scene = makeScene();
    yuki::SnowConfig baseConfig;
    baseConfig.flakeCount = 1;

    yuki::SnowSimulation base;
    yuki::SnowSimulation fast;
    base.reset(77U, scene, baseConfig);
    auto fastConfig = baseConfig;
    fastConfig.fallSpeedScale = 2.0f;
    fast.reset(77U, scene, fastConfig);
    base.step(scene);
    fast.step(scene);
    const auto baseAfter = base.buildRenderFrame({1});
    const auto fastAfter = fast.buildRenderFrame({1});
    test.check(fastAfter.particles[0].center.y >
                   baseAfter.particles[0].center.y,
               "fall speed scale changes gravity-directed motion");

    yuki::SnowSimulation calm;
    yuki::SnowSimulation windy;
    calm.reset(91U, scene, baseConfig);
    auto windConfig = baseConfig;
    windConfig.windStrength = 1.0f;
    windy.reset(91U, scene, windConfig);
    calm.step(scene);
    windy.step(scene);
    test.check(windy.buildRenderFrame({1}).particles[0].center.x >
                   calm.buildRenderFrame({1}).particles[0].center.x,
               "positive wind adds positive horizontal motion");

    yuki::SnowSimulation pointerOff;
    yuki::SnowSimulation pointerOn;
    auto pointerConfig = baseConfig;
    pointerConfig.pointerInteractionEnabled = true;
    pointerOff.reset(101U, scene, baseConfig);
    pointerOn.reset(101U, scene, pointerConfig);
    yuki::TrackedScene movingPointerScene = scene;
    const auto initial = pointerOn.buildRenderFrame({1}).particles[0].center;
    movingPointerScene.pointer.valid    = true;
    movingPointerScene.pointer.moving   = true;
    movingPointerScene.pointer.position = {initial.x - 20.0f, initial.y};
    pointerOff.step(movingPointerScene);
    pointerOn.step(movingPointerScene);
    const float oneStepPointerDelta =
        pointerOn.buildRenderFrame({1}).particles[0].center.x -
        pointerOff.buildRenderFrame({1}).particles[0].center.x;
    test.check(oneStepPointerDelta > 0.0f,
               "moving pointer applies deterministic radial repulsion");
    for (int step = 0; step < 3; ++step)
    {
        pointerOff.step(movingPointerScene);
        pointerOn.step(movingPointerScene);
    }
    const float fourStepPointerDelta =
        pointerOn.buildRenderFrame({1}).particles[0].center.x -
        pointerOff.buildRenderFrame({1}).particles[0].center.x;
    test.check(fourStepPointerDelta > oneStepPointerDelta,
               "one moving pointer sample remains active across four substeps");
}

void testCollisionLifecycleAndRespawn(TestContext &test)
{
    auto scene = makeScene(300.0f, 200.0f);
    yuki::CarrierSurface carrier;
    carrier.id           = {10};
    carrier.displayId    = {1};
    carrier.bounds       = {-400.0f, 25.0f, 700.0f, 100.0f};
    carrier.canCarrySnow = true;
    scene.carriers.push_back(carrier);

    yuki::SnowConfig config;
    config.flakeCount = 128;
    yuki::SnowSimulation simulation;
    simulation.reset(404U, scene, config);

    bool sawLanding = false;
    bool sawMelt    = false;
    for (int step = 0; step < 700; ++step)
    {
        simulation.step(scene);
        if (simulation.stats().landedCount != 0)
        {
            sawLanding = true;
            const auto frame = simulation.buildRenderFrame({1});
            for (const auto &particle : frame.particles)
                sawMelt = sawMelt || particle.opacity < 0.799f;
        }
        if (sawLanding && sawMelt)
            break;
    }
    test.check(sawLanding, "simple CarrierSurface catches falling particles");
    test.check(sawMelt, "landed particle lifecycle fades over fixed time");

    auto unsupportedScene = scene;
    unsupportedScene.carriers.clear();
    simulation.step(unsupportedScene);
    test.check(simulation.stats().landedCount == 0,
               "removing support returns landed particles to flight");

    auto backOnlyScene = makeScene(300.0f, 200.0f);
    yuki::CarrierSurface backCarrier;
    backCarrier.id           = {12};
    backCarrier.displayId    = {1};
    backCarrier.bounds       = {-400.0f, 25.0f, 700.0f, 100.0f};
    backCarrier.canCarrySnow = true;
    backOnlyScene.carriers.push_back(backCarrier);

    auto occludedScene = backOnlyScene;
    occludedScene.carriers.clear();
    yuki::CarrierSurface frontBlocker;
    frontBlocker.id           = {11};
    frontBlocker.displayId    = {1};
    frontBlocker.bounds       = {-400.0f, 0.0f, 700.0f, 100.0f};
    frontBlocker.canCarrySnow = false;
    occludedScene.carriers.push_back(frontBlocker);
    occludedScene.carriers.push_back(backCarrier);

    yuki::SnowConfig occlusionConfig;
    occlusionConfig.flakeCount = 64;
    yuki::SnowSimulation visibleBack;
    yuki::SnowSimulation hiddenBack;
    visibleBack.reset(606U, backOnlyScene, occlusionConfig);
    hiddenBack.reset(606U, occludedScene, occlusionConfig);
    bool backSurfaceReceivedSnow = false;
    for (int step = 0; step < 600; ++step)
    {
        visibleBack.step(backOnlyScene);
        hiddenBack.step(occludedScene);
        if (visibleBack.stats().landedCount != 0)
        {
            backSurfaceReceivedSnow = true;
            break;
        }
    }
    test.check(backSurfaceReceivedSnow,
               "unoccluded back CarrierSurface receives a collision");
    test.check(hiddenBack.stats().landedCount == 0,
               "front-to-back non-carrying rectangle occludes later landing");

    auto tinyScene = makeScene(100.0f, 1.0f);
    config.flakeCount = 1;
    yuki::SnowSimulation respawn;
    respawn.reset(505U, tinyScene, config);
    float previousY = respawn.buildRenderFrame({1}).particles[0].center.y;
    bool crossedBoundaryAndRespawned = false;
    for (int step = 0; step < 120; ++step)
    {
        respawn.step(tinyScene);
        const float currentY =
            respawn.buildRenderFrame({1}).particles[0].center.y;
        if (currentY < previousY - 5.0f)
        {
            crossedBoundaryAndRespawned = true;
            break;
        }
        previousY = currentY;
    }
    test.check(crossedBoundaryAndRespawned,
               "bottom boundary deterministically respawns a particle");
    test.check(respawn.stats().invalidParticleCount == 0,
               "respawn preserves all particle invariants");
}

void testReplay(TestContext &test)
{
    auto scene = makeScene();
    scene.pointer.valid             = true;
    scene.pointer.moving            = true;
    scene.pointer.position          = {400.0f, 200.0f};
    scene.pointer.velocityPerSecond = {30.0f, 0.0f};

    yuki::SnowConfig config;
    config.flakeCount               = 1000;
    config.windStrength             = -0.75f;
    config.fallSpeedScale           = 1.4f;
    config.pointerInteractionEnabled = true;

    yuki::SnowSimulation first;
    yuki::SnowSimulation second;
    first.reset(20260812U, scene, config);
    second.reset(20260812U, scene, config);
    for (int step = 0; step < 240; ++step)
    {
        first.step(scene);
        second.step(scene);
    }
    test.check(framesEqual(first.buildRenderFrame({1}),
                           second.buildRenderFrame({1})),
               "same seed and same input reproduce an identical RenderFrame");

    yuki::SnowSimulation different;
    different.reset(20260813U, scene, config);
    test.check(!framesEqual(first.buildRenderFrame({1}),
                            different.buildRenderFrame({1})),
               "different seed changes deterministic replay");
}
}  // namespace

int main()
{
    TestContext test;
    testGeometryAndConfig(test);
    testDeterministicRng(test);
    testFixedStepScheduler(test);
    testPointerHistory(test);
    testCountsValidityAndHeadlessFrames(test);
    testForces(test);
    testCollisionLifecycleAndRespawn(test);
    testReplay(test);
    return test.finish();
}
