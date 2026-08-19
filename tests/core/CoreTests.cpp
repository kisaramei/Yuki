#include "yuki/config/SnowConfig.h"
#include "yuki/geometry/Types.h"
#include "yuki/render/RenderFrame.h"
#include "yuki/scene/SceneTracker.h"
#include "yuki/scene/WindowScene.h"
#include "yuki/simulation/DeterministicRng.h"
#include "yuki/simulation/FixedStepScheduler.h"
#include "yuki/simulation/SnowSimulation.h"

#include <algorithm>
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

constexpr float kExpectedLandedRenderCenterInsetRatio = 0.20f;

[[nodiscard]] float physicalBottomFromLandedRenderInstance(
    const yuki::ParticleInstance &particle) noexcept
{
    return particle.center.y +
           particle.radius *
               (1.0f - kExpectedLandedRenderCenterInsetRatio);
}

[[nodiscard]] float landedVisualOverlap(
    const yuki::ParticleInstance &particle,
    float                         carrierTop) noexcept
{
    return particle.center.y + particle.radius - carrierTop;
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

[[nodiscard]] yuki::DisplaySnapshot makeDisplay(std::uint64_t id,
                                                float width,
                                                float height,
                                                float scale = 1.0f)
{
    return {{id},
            {width, height},
            {width * scale, height * scale},
            {scale, scale}};
}

[[nodiscard]] yuki::WindowSceneInput makeWindowSceneInput(
    std::uint64_t id,
    yuki::Rect frameLocal,
    std::uint32_t zOrder,
    yuki::DisplayId displayId = {1})
{
    yuki::WindowSceneInput window;
    window.id                 = {id};
    window.displayId          = displayId;
    window.frameLocal         = frameLocal;
    window.coverageLocal      = frameLocal;
    window.hasPhysicalTopEdge = true;
    window.ownerTopRange01    = {0.0f, 1.0f};
    window.zOrder             = zOrder;
    window.role               = yuki::WindowRole::application;
    return window;
}

[[nodiscard]] const yuki::DisplayWindowScene *findWindowDisplay(
    const yuki::WindowSceneSnapshot &snapshot,
    yuki::DisplayId displayId)
{
    const auto found = std::find_if(
        snapshot.displays.begin(),
        snapshot.displays.end(),
        [displayId](const yuki::DisplayWindowScene &display) {
            return display.id == displayId;
        });
    return found == snapshot.displays.end() ? nullptr : &*found;
}

[[nodiscard]] const yuki::WindowFragment *findWindowFragment(
    const yuki::DisplayWindowScene &display,
    yuki::WindowId windowId)
{
    const auto found = std::find_if(
        display.fragments.begin(),
        display.fragments.end(),
        [windowId](const yuki::WindowFragment &fragment) {
            return fragment.id == windowId;
        });
    return found == display.fragments.end() ? nullptr : &*found;
}

[[nodiscard]] bool framesEqual(const yuki::RenderFrame &lhs,
                               const yuki::RenderFrame &rhs)
{
    if (!(lhs.displayId == rhs.displayId) ||
        !(lhs.logicalSize == rhs.logicalSize) ||
        !(lhs.pixelSize == rhs.pixelSize) ||
        !(lhs.devicePixelsPerLogicalUnit ==
          rhs.devicePixelsPerLogicalUnit) ||
        lhs.simulationTick != rhs.simulationTick ||
        lhs.showDisplayDebugOverlay != rhs.showDisplayDebugOverlay ||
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

[[nodiscard]] bool frameMetadataEqual(const yuki::RenderFrame &lhs,
                                      const yuki::RenderFrame &rhs)
{
    return lhs.displayId == rhs.displayId &&
           lhs.logicalSize == rhs.logicalSize &&
           lhs.pixelSize == rhs.pixelSize &&
           lhs.devicePixelsPerLogicalUnit ==
               rhs.devicePixelsPerLogicalUnit &&
           lhs.simulationTick == rhs.simulationTick &&
           lhs.showDisplayDebugOverlay == rhs.showDisplayDebugOverlay &&
           lhs.particles.size() == rhs.particles.size();
}

[[nodiscard]] bool particlePrefixEqual(const yuki::RenderFrame &lhs,
                                       const yuki::RenderFrame &rhs,
                                       std::size_t count)
{
    if (lhs.particles.size() < count || rhs.particles.size() < count)
        return false;
    for (std::size_t index = 0; index < count; ++index)
    {
        const auto &left = lhs.particles[index];
        const auto &right = rhs.particles[index];
        if (!(left.center == right.center) || left.radius != right.radius ||
            left.opacity != right.opacity ||
            left.visualVariant != right.visualVariant)
        {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool particlePayloadsEqual(const yuki::RenderFrame &lhs,
                                         const yuki::RenderFrame &rhs)
{
    if (lhs.particles.size() != rhs.particles.size())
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
    snapshot.displays.push_back(
        {{1}, {800.0f, 600.0f}, {800.0f, 600.0f}, {1.0f, 1.0f}});
    snapshot.displays.push_back(
        {{2}, {1024.0f, 768.0f}, {1024.0f, 768.0f}, {1.0f, 1.0f}});
    snapshot.revision             = 1;
    snapshot.timestampNanoseconds = 1'000'000'000;
    snapshot.pointer.valid        = true;
    snapshot.pointer.displayId    = {1};
    snapshot.pointer.position     = {10.0f, 20.0f};

    auto scene = tracker.reconcile(snapshot);
    test.check(scene.pointer.valid && !scene.pointer.moving,
               "first pointer sample establishes a baseline only");
    test.check(scene.pointer.displayId == yuki::DisplayId{1},
               "pointer display identity is propagated into tracked state");

    snapshot.revision             = 2;
    snapshot.timestampNanoseconds = 2'000'000'000;
    snapshot.pointer.position     = {20.0f, 20.0f};
    scene = tracker.reconcile(snapshot);
    test.check(scene.pointer.moving,
               "later pointer displacement is detected");
    test.check(near(scene.pointer.velocityPerSecond.x, 10.0f) &&
                   near(scene.pointer.velocityPerSecond.y, 0.0f),
               "pointer velocity uses monotonic sample time");
    tracker.consumePointerMovement();

    snapshot.revision             = 3;
    snapshot.timestampNanoseconds = 3'000'000'000;
    scene = tracker.reconcile(snapshot);
    test.check(!scene.pointer.moving,
               "stationary sample advances pointer history");

    snapshot.revision             = 4;
    snapshot.timestampNanoseconds = 4'000'000'000;
    snapshot.pointer.displayId    = {2};
    snapshot.pointer.position     = {-200.0f, 50.0f};
    scene = tracker.reconcile(snapshot);
    test.check(scene.pointer.valid &&
                   scene.pointer.displayId == yuki::DisplayId{2} &&
                   !scene.pointer.moving &&
                   scene.pointer.velocityPerSecond == yuki::Vec2{},
               "first sample after a display switch only rebuilds baseline");

    snapshot.pointer.valid = false;
    tracker.reconcile(snapshot);
    snapshot.pointer.valid        = true;
    snapshot.timestampNanoseconds = 5'000'000'000;
    snapshot.pointer.position     = {100.0f, 100.0f};
    scene = tracker.reconcile(snapshot);
    test.check(scene.pointer.valid &&
                   scene.pointer.displayId == yuki::DisplayId{2} &&
                   !scene.pointer.moving &&
                   scene.pointer.velocityPerSecond == yuki::Vec2{},
               "first valid sample after loss rebuilds the baseline");

    // A movement sampled during a render frame with no fixed step remains
    // visible to the next step, even when the next raw sample is stationary.
    yuki::SceneTracker latchTracker;
    yuki::FixedStepScheduler latchScheduler;
    yuki::DesktopSnapshot latchSnapshot;
    latchSnapshot.displays.push_back(
        {{1}, {800.0f, 600.0f}, {800.0f, 600.0f}, {1.0f, 1.0f}});

    yuki::SnowConfig latchConfig;
    latchConfig.flakeCount = 1;
    latchConfig.pointerInteractionEnabled = true;
    yuki::SnowSimulation latchedMovement;
    yuki::SnowSimulation noMovement;
    latchedMovement.reset(808U, makeScene(), latchConfig);
    auto noMovementConfig = latchConfig;
    noMovementConfig.pointerInteractionEnabled = false;
    noMovement.reset(808U, makeScene(), noMovementConfig);
    const yuki::Vec2 latchParticle =
        latchedMovement.buildRenderFrame({1}).particles[0].center;

    latchSnapshot.pointer.valid        = true;
    latchSnapshot.pointer.displayId    = {1};
    latchSnapshot.pointer.position     = {latchParticle.x - 30.0f,
                                          latchParticle.y};
    latchSnapshot.timestampNanoseconds = 10'000'000'000;
    latchTracker.reconcile(latchSnapshot);

    latchSnapshot.pointer.position = {latchParticle.x - 20.0f,
                                      latchParticle.y};
    latchSnapshot.timestampNanoseconds += 8'333'333;
    scene = latchTracker.reconcile(latchSnapshot);
    const auto zeroStepPlan =
        latchScheduler.consume(std::chrono::nanoseconds{8'333'333});
    test.check(zeroStepPlan.steps == 0 && scene.pointer.moving,
               "movement can arrive during a zero-step render frame");

    latchSnapshot.timestampNanoseconds += 8'333'334;
    scene = latchTracker.reconcile(latchSnapshot);
    const auto consumingPlan =
        latchScheduler.consume(std::chrono::nanoseconds{8'333'334});
    test.check(consumingPlan.steps == 1 && scene.pointer.moving &&
                   scene.pointer.position == latchSnapshot.pointer.position,
               "pending movement survives until a fixed step can observe it");
    latchedMovement.step(scene);
    noMovement.step(makeScene());
    const float consumedMovementDelta =
        latchedMovement.buildRenderFrame({1}).particles[0].center.x -
        noMovement.buildRenderFrame({1}).particles[0].center.x;
    test.check(consumedMovementDelta > 0.0f,
               "the first available fixed step consumes latched repulsion");
    latchTracker.consumePointerMovement();

    latchSnapshot.timestampNanoseconds += 16'666'667;
    scene = latchTracker.reconcile(latchSnapshot);
    test.check(!scene.pointer.moving,
               "consumed movement does not remain active indefinitely");
    latchedMovement.step(scene);
    noMovement.step(makeScene());
    const float stationaryDelta =
        latchedMovement.buildRenderFrame({1}).particles[0].center.x -
        noMovement.buildRenderFrame({1}).particles[0].center.x;
    test.check(near(stationaryDelta, consumedMovementDelta),
               "stationary step does not replay consumed pointer movement");

    latchSnapshot.pointer.position = {30.0f, 10.0f};
    latchSnapshot.timestampNanoseconds += 1;
    scene = latchTracker.reconcile(latchSnapshot);
    test.check(scene.pointer.moving,
               "a later movement can establish a new pending input");

    latchSnapshot.displays.push_back(
        {{2}, {1024.0f, 768.0f}, {1024.0f, 768.0f}, {1.0f, 1.0f}});
    latchSnapshot.pointer.displayId = {2};
    latchSnapshot.pointer.position = {500.0f, 500.0f};
    latchSnapshot.timestampNanoseconds += 16'666'667;
    scene = latchTracker.reconcile(latchSnapshot);
    test.check(scene.pointer.valid && !scene.pointer.moving &&
                   scene.pointer.displayId == yuki::DisplayId{2} &&
                   scene.pointer.velocityPerSecond == yuki::Vec2{},
               "display switch clears pending movement and rebuilds baseline");

    latchSnapshot.pointer.valid = false;
    scene = latchTracker.reconcile(latchSnapshot);
    test.check(!scene.pointer.valid && !scene.pointer.moving &&
                   scene.pointer.displayId == yuki::DisplayId{} &&
                   scene.pointer.position == yuki::Vec2{},
               "invalid pointer clears pending display and coordinates");

    latchSnapshot.pointer.valid = true;
    latchSnapshot.pointer.position = {600.0f, 600.0f};
    latchSnapshot.timestampNanoseconds += 16'666'667;
    scene = latchTracker.reconcile(latchSnapshot);
    test.check(!scene.pointer.moving &&
                   scene.pointer.displayId == yuki::DisplayId{2},
               "valid input after loss starts a new display baseline");

    latchSnapshot.pointer.displayId = {99};
    latchSnapshot.pointer.position = {1.0f, 1.0f};
    latchSnapshot.timestampNanoseconds += 16'666'667;
    scene = latchTracker.reconcile(latchSnapshot);
    test.check(!scene.pointer.valid && !scene.pointer.moving &&
                   scene.pointer.displayId == yuki::DisplayId{} &&
                   scene.pointer.position == yuki::Vec2{},
               "pointer on an unknown display is invalid and clears history");

    latchSnapshot.pointer.displayId = {1};
    latchSnapshot.pointer.position = {10.0f, 10.0f};
    latchSnapshot.timestampNanoseconds += 16'666'667;
    scene = latchTracker.reconcile(latchSnapshot);
    test.check(scene.pointer.valid && !scene.pointer.moving,
               "known display after unknown input starts a new baseline");
}

void testIneligiblePointerMovementIsNotReplayed(TestContext &test)
{
    auto runCase = [&test](bool interactionEnabled,
                           std::uint32_t initialCount,
                           std::string_view description) {
        yuki::SceneTracker tracker;
        yuki::DesktopSnapshot snapshot;
        snapshot.displays.push_back(
            {{1}, {800.0f, 600.0f}, {800.0f, 600.0f}, {1.0f, 1.0f}});
        snapshot.pointer.valid = true;
        snapshot.pointer.displayId = {1};
        snapshot.pointer.position = {10.0f, 10.0f};
        snapshot.timestampNanoseconds = 1'000'000'000;
        tracker.reconcile(snapshot);

        snapshot.pointer.position = {20.0f, 10.0f};
        snapshot.timestampNanoseconds += 8'333'333;
        yuki::TrackedScene scene = tracker.reconcile(snapshot);
        test.check(scene.pointer.moving, description);

        yuki::SnowConfig config;
        config.flakeCount = initialCount;
        config.pointerInteractionEnabled = interactionEnabled;
        if (!config.pointerInteractionEnabled || config.flakeCount == 0)
            tracker.consumePointerMovement();

        snapshot.timestampNanoseconds += 8'333'334;
        scene = tracker.reconcile(snapshot);
        test.check(!scene.pointer.moving,
                   "ineligible zero-step movement is discarded");

        config.flakeCount = 1;
        config.pointerInteractionEnabled = true;
        yuki::SnowSimulation observed;
        yuki::SnowSimulation reference;
        observed.reset(909U, makeScene(), config);
        reference.reset(909U, makeScene(), config);
        observed.step(scene);
        reference.step(makeScene());
        test.check(framesEqual(observed.buildRenderFrame({1}),
                               reference.buildRenderFrame({1})),
                   "discarded movement is not replayed after eligibility returns");
    };

    runCase(false, 1, "disabled interaction still advances pointer history");
    runCase(true, 0, "zero particles still advance pointer history");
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

void testMultiDisplayQuotasAndFrames(TestContext &test)
{
    yuki::TrackedScene scene;
    scene.displays = {makeDisplay(30, 300.0f, 100.0f, 2.0f),
                      makeDisplay(10, 100.0f, 100.0f, 1.25f),
                      makeDisplay(20, 200.0f, 100.0f, 1.5f)};

    yuki::SnowConfig config;
    config.flakeCount = 1000;
    yuki::SnowSimulation simulation;
    simulation.reset(7001U, scene, config);

    const auto first = simulation.buildRenderFrame({10});
    const auto second = simulation.buildRenderFrame({20});
    const auto third = simulation.buildRenderFrame({30});
    test.check(first.particles.size() == 167 &&
                   second.particles.size() == 333 &&
                   third.particles.size() == 500,
               "largest-remainder quotas use logical display area");
    test.check(first.particles.size() + second.particles.size() +
                       third.particles.size() ==
                   1000 &&
                   simulation.stats().particleCount == 1000,
               "1000 is an exact global count rather than a per-screen count");
    test.check(third.logicalSize == yuki::Size{300.0f, 100.0f} &&
                   third.pixelSize == yuki::Size{600.0f, 200.0f} &&
                   third.devicePixelsPerLogicalUnit ==
                       yuki::Vec2{2.0f, 2.0f},
               "each RenderFrame carries its display-local size and scale");

    config.flakeCount = 0;
    simulation.setConfig(config);
    test.check(simulation.buildRenderFrame({10}).particles.empty() &&
                   simulation.buildRenderFrame({20}).particles.empty() &&
                   simulation.buildRenderFrame({30}).particles.empty() &&
                   simulation.stats().particleCount == 0,
               "zero remains an exact global count across all displays");

    config.flakeCount = 5000;
    simulation.setConfig(config);
    const auto maximumFirst = simulation.buildRenderFrame({10});
    const auto maximumSecond = simulation.buildRenderFrame({20});
    const auto maximumThird = simulation.buildRenderFrame({30});
    test.check(maximumFirst.particles.size() == 833 &&
                   maximumSecond.particles.size() == 1667 &&
                   maximumThird.particles.size() == 2500 &&
                   simulation.stats().particleCount == 5000,
               "5000 is split by largest remainder with an exact total");
    test.check(simulation.buildRenderFrame({99}).particles.empty() &&
                   simulation.buildRenderFrame({99}).logicalSize ==
                       yuki::Size{},
               "an unknown DisplayId never receives another screen's particles");

    auto mirrored = scene;
    mirrored.displays.push_back(makeDisplay(20, 200.0f, 100.0f, 1.5f));
    yuki::SnowSimulation mirrorSimulation;
    mirrorSimulation.reset(7001U, mirrored, config);
    test.check(mirrorSimulation.stats().particleCount == 5000 &&
                   mirrorSimulation.buildRenderFrame({20}).particles.size() ==
                       1667,
               "duplicate logical display identities do not duplicate quota");
}

void testTopologyReconciliation(TestContext &test)
{
    yuki::TrackedScene twoDisplays;
    twoDisplays.displays = {makeDisplay(2, 100.0f, 100.0f),
                            makeDisplay(1, 100.0f, 100.0f)};
    yuki::SnowConfig config;
    config.flakeCount = 8;

    yuki::SnowSimulation changed;
    yuki::SnowSimulation unchanged;
    changed.reset(811U, twoDisplays, config);
    unchanged.reset(811U, twoDisplays, config);

    auto threeDisplays = twoDisplays;
    threeDisplays.displays.push_back(makeDisplay(3, 100.0f, 100.0f));
    const std::uint64_t tickBeforeTopology = changed.stats().tickCount;
    changed.reconcileDisplayTopology(threeDisplays);
    test.check(changed.stats().tickCount == tickBeforeTopology,
               "topology reconciliation does not advance fixed-step time");
    changed.step(threeDisplays);
    unchanged.step(twoDisplays);
    const auto changedFirst = changed.buildRenderFrame({1});
    const auto changedSecond = changed.buildRenderFrame({2});
    const auto unchangedFirst = unchanged.buildRenderFrame({1});
    const auto unchangedSecond = unchanged.buildRenderFrame({2});
    test.check(changedFirst.particles.size() == 4 &&
                   changedSecond.particles.size() == 4 &&
                   changed.buildRenderFrame({3}).particles.empty() &&
                   changed.stats().particleCount == 8,
               "a small topology rebalance does not front-load its moves");
    test.check(particlePrefixEqual(changedFirst, unchangedFirst, 4) &&
                   particlePrefixEqual(changedSecond, unchangedSecond, 4),
               "topology rebalance preserves existing particles instead of cloning them");

    for (int step = 1; step < 14; ++step)
        changed.step(threeDisplays);
    test.check(changed.buildRenderFrame({1}).particles.size() == 4 &&
                   changed.buildRenderFrame({2}).particles.size() == 4 &&
                   changed.buildRenderFrame({3}).particles.empty(),
               "small topology quotas remain spread over the half-second window");

    changed.step(threeDisplays);
    test.check(changed.buildRenderFrame({1}).particles.size() == 3 &&
                   changed.buildRenderFrame({2}).particles.size() == 4 &&
                   changed.buildRenderFrame({3}).particles.size() == 1,
               "the first of two quota moves occurs at the half-window point");

    for (int step = 15; step < 29; ++step)
        changed.step(threeDisplays);
    test.check(changed.buildRenderFrame({1}).particles.size() == 3 &&
                   changed.buildRenderFrame({2}).particles.size() == 4 &&
                   changed.buildRenderFrame({3}).particles.size() == 1,
               "the final quota move is not completed before step thirty");

    changed.step(threeDisplays);
    test.check(changed.buildRenderFrame({1}).particles.size() == 3 &&
                   changed.buildRenderFrame({2}).particles.size() == 3 &&
                   changed.buildRenderFrame({3}).particles.size() == 2 &&
                   changed.stats().particleCount == 8,
               "topology quota converges exactly on the thirtieth fixed step");

    for (int step = 0; step < 3; ++step)
        changed.step(threeDisplays);
    test.check(changed.buildRenderFrame({1}).particles.size() == 3 &&
                   changed.buildRenderFrame({2}).particles.size() == 3 &&
                   changed.buildRenderFrame({3}).particles.size() == 2 &&
                   changed.stats().particleCount == 8,
               "converged topology quotas remain stable");

    yuki::TrackedScene oneDisplay;
    oneDisplay.displays = {makeDisplay(1, 100.0f, 100.0f)};
    changed.step(oneDisplay);
    test.check(changed.buildRenderFrame({1}).particles.size() == 8 &&
                   changed.buildRenderFrame({2}).particles.empty() &&
                   changed.buildRenderFrame({3}).particles.empty() &&
                   changed.stats().particleCount == 8 &&
                   changed.stats().invalidParticleCount == 0,
               "display removal recycles ownership into the surviving display");

    yuki::TrackedScene landscape;
    landscape.displays = {makeDisplay(1, 200.0f, 100.0f)};
    config.flakeCount = 32;
    yuki::SnowSimulation rotated;
    rotated.reset(812U, landscape, config);
    const auto before = rotated.buildRenderFrame({1});
    yuki::TrackedScene portrait;
    portrait.displays = {makeDisplay(1, 100.0f, 200.0f, 1.5f)};
    rotated.step(portrait);
    const auto after = rotated.buildRenderFrame({1});
    bool positionsRescaled = after.particles.size() == before.particles.size();
    for (std::size_t index = 0; index < before.particles.size(); ++index)
    {
        positionsRescaled = positionsRescaled &&
            std::fabs(after.particles[index].center.x -
                      before.particles[index].center.x * 0.5f) < 0.3f &&
            after.particles[index].center.y >
                before.particles[index].center.y * 2.0f;
    }
    test.check(positionsRescaled &&
                   after.logicalSize == yuki::Size{100.0f, 200.0f} &&
                   after.pixelSize == yuki::Size{150.0f, 300.0f},
               "rotation rescales existing local positions and frame metadata");

    yuki::SnowSimulation canonicalFirst;
    yuki::SnowSimulation canonicalSecond;
    auto reversed = twoDisplays;
    std::reverse(reversed.displays.begin(), reversed.displays.end());
    canonicalFirst.reset(813U, twoDisplays, config);
    canonicalSecond.reset(813U, reversed, config);
    test.check(framesEqual(canonicalFirst.buildRenderFrame({1}),
                           canonicalSecond.buildRenderFrame({1})) &&
                   framesEqual(canonicalFirst.buildRenderFrame({2}),
                               canonicalSecond.buildRenderFrame({2})),
               "display enumeration order cannot change deterministic replay");
}

void testDisplaySeamsAndExteriorEdges(TestContext &test)
{
    yuki::TrackedScene scene;
    scene.displays = {makeDisplay(1, 100.0f, 1.0f),
                      makeDisplay(2, 100.0f, 1.0f)};
    yuki::SnowConfig config;
    config.flakeCount = 1;
    yuki::SnowSimulation transition;
    transition.reset(9001U, scene, config);
    const float initialX =
        transition.buildRenderFrame({1}).particles.front().center.x;
    scene.displayTransitions.push_back({{1},
                                        {2},
                                        yuki::DisplayEdge::bottom,
                                        {0.0f, initialX + 10.0f},
                                        yuki::DisplayEdge::top,
                                        {0.0f, initialX + 10.0f},
                                        {{1.0f, 1.0f}, {0.0f, -1.0f}}});
    bool crossedSeam = false;
    for (int step = 0; step < 30; ++step)
    {
        transition.step(scene);
        if (!transition.buildRenderFrame({2}).particles.empty())
        {
            crossedSeam = true;
            break;
        }
    }
    if (crossedSeam)
        transition.step(scene);
    test.check(crossedSeam && transition.buildRenderFrame({1}).particles.empty() &&
                   transition.buildRenderFrame({2}).particles.size() == 1 &&
                   transition.stats().particleCount == 1,
               "a partial L-shaped seam transfers one particle without copying");

    yuki::SnowSimulation gap;
    yuki::TrackedScene noTransition = scene;
    noTransition.displayTransitions.clear();
    gap.reset(9001U, noTransition, config);
    bool recycledAtGap = false;
    float previousY = gap.buildRenderFrame({1}).particles.front().center.y;
    for (int step = 0; step < 30; ++step)
    {
        gap.step(noTransition);
        const auto frame = gap.buildRenderFrame({1});
        const float currentY = frame.particles.front().center.y;
        recycledAtGap = recycledAtGap || currentY < previousY - 1.0f;
        previousY = currentY;
    }
    test.check(recycledAtGap && gap.buildRenderFrame({2}).particles.empty() &&
                   gap.stats().particleCount == 1,
               "a physical gap or exterior boundary respawns without copying");

    yuki::SnowSimulation malformed;
    auto invalidTransition = noTransition;
    invalidTransition.displayTransitions.push_back(
        {{1},
         {2},
         yuki::DisplayEdge::bottom,
         {0.0f, initialX + 10.0f},
         yuki::DisplayEdge::top,
         {0.0f, initialX + 10.0f},
         {{1.0f, 1.0f}, {0.0f, 0.0f}}});
    malformed.reset(9001U, invalidTransition, config);
    for (int step = 0; step < 30; ++step)
        malformed.step(invalidTransition);
    test.check(malformed.buildRenderFrame({2}).particles.empty() &&
                   malformed.stats().particleCount == 1,
               "a transition whose transform misses the target edge is rejected");

    yuki::TrackedScene veryShort;
    veryShort.displays = {makeDisplay(1, 10.0f, 0.01f)};
    yuki::SnowSimulation exterior;
    exterior.reset(9002U, veryShort, config);
    bool stayedInSpawnOrDisplayBounds = true;
    for (int step = 0; step < 30; ++step)
    {
        exterior.step(veryShort);
        const float y = exterior.buildRenderFrame({1}).particles.front().center.y;
        stayedInSpawnOrDisplayBounds =
            stayedInSpawnOrDisplayBounds && y < veryShort.displays[0].logicalSize.height;
    }
    test.check(stayedInSpawnOrDisplayBounds,
               "a particle crossing an entire short display in one step respawns immediately");
}

void testTopologyTransitionReplay(TestContext &test)
{
    yuki::TrackedScene scene;
    scene.displays = {makeDisplay(1, 100.0f, 1.0f),
                      makeDisplay(2, 100.0f, 1.0f)};
    yuki::SnowConfig config;
    config.flakeCount = 1;

    yuki::SnowSimulation first;
    yuki::SnowSimulation second;
    first.reset(9010U, scene, config);
    second.reset(9010U, scene, config);
    const float initialX = first.buildRenderFrame({1}).particles.front().center.x;
    scene.displayTransitions.push_back({{1},
                                        {2},
                                        yuki::DisplayEdge::bottom,
                                        {0.0f, initialX + 10.0f},
                                        yuki::DisplayEdge::top,
                                        {0.0f, initialX + 10.0f},
                                        {{1.0f, 1.0f}, {0.0f, -1.0f}}});

    bool replayEqual = true;
    const auto compareAllFrames = [&]() {
        replayEqual = replayEqual &&
            framesEqual(first.buildRenderFrame({1}),
                        second.buildRenderFrame({1})) &&
            framesEqual(first.buildRenderFrame({2}),
                        second.buildRenderFrame({2})) &&
            framesEqual(first.buildRenderFrame({3}),
                        second.buildRenderFrame({3})) &&
            first.stats().particleCount == second.stats().particleCount &&
            first.stats().invalidParticleCount ==
                second.stats().invalidParticleCount &&
            first.stats().tickCount == second.stats().tickCount;
    };

    bool crossedSeam = false;
    for (int step = 0; step < 30 && !crossedSeam; ++step)
    {
        first.step(scene);
        second.step(scene);
        compareAllFrames();
        crossedSeam = !first.buildRenderFrame({2}).particles.empty();
    }

    scene.displayTransitions.clear();
    bool respawnedAtGap = false;
    float previousY = first.buildRenderFrame({2}).particles.front().center.y;
    for (int step = 0; step < 30 && !respawnedAtGap; ++step)
    {
        first.step(scene);
        second.step(scene);
        compareAllFrames();
        const float currentY = first.buildRenderFrame({2}).particles.front().center.y;
        respawnedAtGap = currentY < previousY - 1.0f;
        previousY = currentY;
    }

    scene.displays.push_back(makeDisplay(3, 100.0f, 1.0f));
    for (int step = 0; step < 30; ++step)
    {
        first.step(scene);
        second.step(scene);
        compareAllFrames();
    }

    test.check(crossedSeam && respawnedAtGap &&
                   first.buildRenderFrame({1}).particles.size() == 1 &&
                   first.buildRenderFrame({2}).particles.empty() &&
                   first.buildRenderFrame({3}).particles.empty(),
               "replay fixture exercises seam transfer, gap respawn, and topology rebalance");
    test.check(replayEqual && first.stats().invalidParticleCount == 0 &&
                   second.stats().invalidParticleCount == 0,
               "same seed reproduces every frame across topology, seam, and gap paths");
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
    movingPointerScene.pointer.displayId = {1};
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

    yuki::SnowSimulation noPointerReference;
    yuki::SnowSimulation otherDisplayPointer;
    noPointerReference.reset(303U, scene, pointerConfig);
    otherDisplayPointer.reset(303U, scene, pointerConfig);
    yuki::TrackedScene otherDisplayScene = scene;
    const auto otherInitial =
        otherDisplayPointer.buildRenderFrame({1}).particles[0].center;
    otherDisplayScene.pointer.valid     = true;
    otherDisplayScene.pointer.moving    = true;
    otherDisplayScene.pointer.displayId = {2};
    otherDisplayScene.pointer.position  = {otherInitial.x - 20.0f,
                                           otherInitial.y};
    noPointerReference.step(scene);
    otherDisplayPointer.step(otherDisplayScene);
    test.check(framesEqual(noPointerReference.buildRenderFrame({1}),
                           otherDisplayPointer.buildRenderFrame({1})),
               "pointer on another display cannot affect local particles");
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
               "ordinary support removal returns landed particles to flight immediately");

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

void testCarrierTangentGeometry(TestContext &test)
{
    constexpr float carrierTop = 25.0f;
    auto scene = makeScene(300.0f, 200.0f);
    scene.carriers.push_back({{20},
                              {1},
                              {0.0f, carrierTop, 300.0f, 100.0f},
                              true});

    yuki::SnowConfig config;
    config.flakeCount = 1;
    config.fallSpeedScale = 3.0f;

    constexpr std::size_t seedCount = 2;
    constexpr std::uint32_t seeds[seedCount] = {701U, 1701U};
    float landedRadii[2] = {};
    bool allLanded = true;
    bool allLandingTangents = true;
    bool allMeltTangents = true;
    bool allReplayFramesEqual = true;
    bool allMelted = true;
    bool ordinarySupportLossDetaches = true;
    bool falseSupportDetaches = true;
    bool thinFrontPreservesBackSupport = true;
    bool movedSupportFollowsStableIdentity = true;

    for (std::size_t seedIndex = 0; seedIndex < seedCount;
         ++seedIndex)
    {
        yuki::SnowSimulation simulation;
        yuki::SnowSimulation replay;
        simulation.reset(seeds[seedIndex], scene, config);
        replay.reset(seeds[seedIndex], scene, config);

        yuki::RenderFrame landedFrame;
        bool landed = false;
        for (int step = 0; step < 600; ++step)
        {
            simulation.step(scene);
            replay.step(scene);
            const yuki::RenderFrame frame = simulation.buildRenderFrame({1});
            allReplayFramesEqual = allReplayFramesEqual &&
                                   framesEqual(frame,
                                               replay.buildRenderFrame({1}));
            if (simulation.stats().landedCount == 1)
            {
                landedFrame = frame;
                landed = true;
                break;
            }
        }

        allLanded = allLanded && landed;
        if (!landed || landedFrame.particles.size() != 1)
        {
            allLandingTangents = false;
            allMeltTangents = false;
            allMelted = false;
            ordinarySupportLossDetaches = false;
            falseSupportDetaches = false;
            continue;
        }

        const auto &landedParticle = landedFrame.particles[0];
        landedRadii[seedIndex] = landedParticle.radius;
        allLandingTangents = allLandingTangents &&
            near(physicalBottomFromLandedRenderInstance(landedParticle),
                 carrierTop) &&
            near(landedVisualOverlap(landedParticle, carrierTop),
                 landedParticle.radius *
                     kExpectedLandedRenderCenterInsetRatio);

        yuki::SnowSimulation withoutSupport = simulation;
        auto unsupportedScene = scene;
        unsupportedScene.carriers.clear();
        withoutSupport.step(unsupportedScene);
        const yuki::RenderFrame unsupportedFrame =
            withoutSupport.buildRenderFrame({1});
        ordinarySupportLossDetaches = ordinarySupportLossDetaches &&
            withoutSupport.stats().landedCount == 0 &&
            unsupportedFrame.particles.size() == 1 &&
            near(unsupportedFrame.particles[0].center.y,
                 carrierTop - landedParticle.radius + 2.0f);

        yuki::SnowSimulation withFalseSupport = simulation;
        auto falseSupportScene = scene;
        falseSupportScene.carriers[0].canCarrySnow = false;
        withFalseSupport.step(falseSupportScene);
        const yuki::RenderFrame falseSupportFrame =
            withFalseSupport.buildRenderFrame({1});
        falseSupportDetaches = falseSupportDetaches &&
            withFalseSupport.stats().landedCount == 0 &&
            falseSupportFrame.particles.size() == 1 &&
            near(falseSupportFrame.particles[0].center.y,
                 carrierTop - landedParticle.radius + 2.0f);

        yuki::SnowSimulation withThinFront = simulation;
        auto thinFrontScene = scene;
        thinFrontScene.carriers.insert(
            thinFrontScene.carriers.begin(),
            {{22},
             {1},
             {0.0f,
              carrierTop - 5.0f,
              300.0f,
              carrierTop - 1.0f},
             false});
        withThinFront.step(thinFrontScene);
        const yuki::RenderFrame thinFrontFrame =
            withThinFront.buildRenderFrame({1});
        thinFrontPreservesBackSupport = thinFrontPreservesBackSupport &&
            withThinFront.stats().landedCount == 1 &&
            thinFrontFrame.particles.size() == 1 &&
            near(physicalBottomFromLandedRenderInstance(
                     thinFrontFrame.particles[0]),
                 carrierTop);

        yuki::SnowSimulation withLoweredSupport = simulation;
        auto loweredSupportScene = scene;
        loweredSupportScene.carriers[0].bounds.top += 5.0f;
        withLoweredSupport.step(loweredSupportScene);
        const yuki::RenderFrame loweredSupportFrame =
            withLoweredSupport.buildRenderFrame({1});
        movedSupportFollowsStableIdentity =
            movedSupportFollowsStableIdentity &&
            withLoweredSupport.stats().landedCount == 1 &&
            loweredSupportFrame.particles.size() == 1 &&
            near(physicalBottomFromLandedRenderInstance(
                     loweredSupportFrame.particles[0]),
                 carrierTop + 5.0f);

        const float landingRadius = landedParticle.radius;
        float finalRadius = landingRadius;
        for (int meltStep = 0; meltStep < 8; ++meltStep)
        {
            simulation.step(scene);
            replay.step(scene);
            const yuki::RenderFrame frame = simulation.buildRenderFrame({1});
            const yuki::RenderFrame replayFrame = replay.buildRenderFrame({1});
            allReplayFramesEqual = allReplayFramesEqual &&
                                   framesEqual(frame, replayFrame);
            if (simulation.stats().landedCount != 1 ||
                frame.particles.size() != 1)
            {
                allMeltTangents = false;
                allMelted = false;
                break;
            }
            const auto &particle = frame.particles[0];
            allMeltTangents = allMeltTangents &&
                              near(physicalBottomFromLandedRenderInstance(
                                       particle),
                                   carrierTop) &&
                              near(landedVisualOverlap(particle, carrierTop),
                                   particle.radius *
                                       kExpectedLandedRenderCenterInsetRatio);
            finalRadius = particle.radius;
        }
        allMelted = allMelted && finalRadius < landingRadius;
    }

    test.check(allLanded,
               "fixed seeds produce landed particles for tangent checks");
    test.check(!near(landedRadii[0], landedRadii[1]),
               "different deterministic radii share the carrier tangent contract");
    test.check(allLandingTangents,
               "landed RenderFrames add only the radius-proportional visual inset");
    test.check(allMeltTangents && allMelted,
               "melting updates the visual inset from each current radius");
    test.check(allReplayFramesEqual,
               "carrier landing and melting replay identical RenderFrames");
    test.check(ordinarySupportLossDetaches,
               "ordinary support loss detaches without a transient grace flag");
    test.check(falseSupportDetaches,
               "false support detaches without retaining the landed render inset");
    test.check(thinFrontPreservesBackSupport,
               "a thin front carrier ending above contact cannot steal back support");
    test.check(movedSupportFollowsStableIdentity,
               "moving a stable support id moves its landed tangent");

    const auto shallowOverlapDoesNotLand = []() {
        auto airborneScene = makeScene(300.0f, 200.0f);
        yuki::SnowConfig airborneConfig;
        airborneConfig.flakeCount = 1;
        airborneConfig.fallSpeedScale = 3.0f;
        yuki::SnowSimulation simulation;
        simulation.reset(3701U, airborneScene, airborneConfig);

        for (int step = 0; step < 600; ++step)
        {
            const yuki::RenderFrame before =
                simulation.buildRenderFrame({1});
            if (before.particles.size() == 1)
            {
                const auto &particle = before.particles[0];
                const float previousBottom =
                    particle.center.y + particle.radius;
                if (previousBottom > 10.0f && previousBottom < 100.0f)
                {
                    const float shallowTop = previousBottom - 0.5f;
                    auto overlapScene = airborneScene;
                    overlapScene.carriers.push_back(
                        {{23},
                         {1},
                         {-400.0f,
                          shallowTop,
                          700.0f,
                          shallowTop + 20.0f},
                         true});
                    simulation.step(overlapScene);
                    return simulation.stats().landedCount == 0;
                }
            }
            simulation.step(airborneScene);
        }
        return false;
    };
    test.check(shallowOverlapDoesNotLand(),
               "a dynamically added shallow-overlap carrier does not absorb a particle");

    const auto crossingSweepLands = [](float fallSpeedScale,
                                       std::uint32_t seed) {
        auto airborneScene = makeScene(300.0f, 200.0f);
        yuki::SnowConfig airborneConfig;
        airborneConfig.flakeCount = 1;
        airborneConfig.fallSpeedScale = fallSpeedScale;
        yuki::SnowSimulation simulation;
        simulation.reset(seed, airborneScene, airborneConfig);

        for (int step = 0; step < 600; ++step)
        {
            const yuki::RenderFrame before =
                simulation.buildRenderFrame({1});
            if (before.particles.size() != 1)
                return false;

            const auto &beforeParticle = before.particles[0];
            const float previousBottom =
                beforeParticle.center.y + beforeParticle.radius;
            if (previousBottom > 10.0f && previousBottom < 100.0f)
            {
                yuki::SnowSimulation probe = simulation;
                probe.step(airborneScene);
                const yuki::RenderFrame proposed =
                    probe.buildRenderFrame({1});
                if (proposed.particles.size() != 1)
                    return false;
                const float proposedBottom =
                    proposed.particles[0].center.y +
                    proposed.particles[0].radius;
                if (!(previousBottom < proposedBottom))
                    return false;

                const float carrierTopAtCrossing =
                    (previousBottom + proposedBottom) * 0.5f;
                auto sweepScene = airborneScene;
                sweepScene.carriers.push_back(
                    {{24},
                     {1},
                     {-400.0f,
                      carrierTopAtCrossing,
                      700.0f,
                      carrierTopAtCrossing + 20.0f},
                     true});
                simulation.step(sweepScene);
                const yuki::RenderFrame landed =
                    simulation.buildRenderFrame({1});
                return simulation.stats().landedCount == 1 &&
                       landed.particles.size() == 1 &&
                       near(physicalBottomFromLandedRenderInstance(
                                landed.particles[0]),
                            carrierTopAtCrossing);
            }
            simulation.step(airborneScene);
        }
        return false;
    };
    test.check(crossingSweepLands(1.0f, 4701U),
               "a normal-speed bottom crossing lands at its swept TOI");
    test.check(crossingSweepLands(3.0f, 5701U),
               "a high-speed bottom crossing lands at its swept TOI");

    auto unitScaleScene = scene;
    unitScaleScene.displays = {makeDisplay(1, 300.0f, 200.0f, 1.0f)};
    auto scaledScene = scene;
    scaledScene.displays = {makeDisplay(1, 300.0f, 200.0f, 1.5f)};
    yuki::SnowSimulation unitScaleSimulation;
    yuki::SnowSimulation scaledSimulation;
    unitScaleSimulation.reset(6701U, unitScaleScene, config);
    scaledSimulation.reset(6701U, scaledScene, config);
    bool scaleIsPurelyProportional = false;
    for (int step = 0; step < 600; ++step)
    {
        unitScaleSimulation.step(unitScaleScene);
        scaledSimulation.step(scaledScene);
        if (unitScaleSimulation.stats().landedCount != 1 ||
            scaledSimulation.stats().landedCount != 1)
        {
            continue;
        }

        const yuki::RenderFrame unitFrame =
            unitScaleSimulation.buildRenderFrame({1});
        const yuki::RenderFrame scaledFrame =
            scaledSimulation.buildRenderFrame({1});
        if (unitFrame.particles.size() == 1 &&
            scaledFrame.particles.size() == 1)
        {
            const float unitOverlap =
                landedVisualOverlap(unitFrame.particles[0], carrierTop);
            const float scaledOverlap =
                landedVisualOverlap(scaledFrame.particles[0], carrierTop);
            const float unitPixelOverlap =
                unitOverlap * unitFrame.devicePixelsPerLogicalUnit.y;
            const float scaledPixelOverlap =
                scaledOverlap * scaledFrame.devicePixelsPerLogicalUnit.y;
            scaleIsPurelyProportional =
                particlePayloadsEqual(unitFrame, scaledFrame) &&
                near(unitOverlap,
                     unitFrame.particles[0].radius *
                         kExpectedLandedRenderCenterInsetRatio) &&
                near(scaledOverlap, unitOverlap) &&
                near(scaledPixelOverlap, unitPixelOverlap * 1.5f);
        }
        break;
    }
    test.check(scaleIsPurelyProportional,
               "the landed visual inset scales only through frame pixel metadata");

    constexpr float nearZeroTop = 0.25f;
    auto nearZeroScene = makeScene(300.0f, 200.0f);
    nearZeroScene.carriers.push_back({{21},
                                      {1},
                                      {0.0f, nearZeroTop, 300.0f, 100.0f},
                                      true});
    yuki::SnowSimulation nearZero;
    nearZero.reset(2701U, nearZeroScene, config);
    bool nearZeroLandedFinite = false;
    for (int step = 0; step < 600; ++step)
    {
        nearZero.step(nearZeroScene);
        if (nearZero.stats().landedCount != 1)
            continue;

        const yuki::RenderFrame frame = nearZero.buildRenderFrame({1});
        if (frame.particles.size() == 1)
        {
            const auto &particle = frame.particles[0];
            nearZeroLandedFinite = std::isfinite(particle.center.y) &&
                std::isfinite(particle.radius) &&
                near(physicalBottomFromLandedRenderInstance(particle),
                     nearZeroTop) &&
                nearZero.stats().invalidParticleCount == 0;
        }
        break;
    }
    test.check(nearZeroLandedFinite,
               "a carrier top near zero keeps tangent particle state finite");
}

void testIndependentCarrierLifecycles(TestContext &test)
{
    constexpr yuki::CarrierId groundId{41};
    constexpr yuki::CarrierId popupId{42};
    constexpr yuki::CarrierId windowCarrierId{43};
    constexpr yuki::WindowId windowOwnerId{7001};
    constexpr float popupTop = 180.0f;
    constexpr float windowTop = 125.0f;
    constexpr float groundTop = 230.0f;
    constexpr std::uint32_t hiddenSteps = 8U * 60U;

    const yuki::CarrierSurface ground{
        groundId,
        {1},
        {0.0f, groundTop, 320.0f, 240.0f},
        true};
    const yuki::CarrierSurface popup{
        popupId,
        {1},
        {0.0f, popupTop, 320.0f, 240.0f},
        true};
    const yuki::CarrierSurface windowTopCarrier{
        windowCarrierId,
        {1},
        {0.0f, windowTop, 320.0f, windowTop + 1.0f},
        true,
        windowOwnerId};

    auto groundScene = makeScene(320.0f, 240.0f);
    groundScene.carriers = {ground};

    auto popupScene = groundScene;
    popupScene.carriers.insert(popupScene.carriers.begin(), popup);

    yuki::SnowConfig config;
    config.flakeCount = 1;
    config.fallSpeedScale = 3.0f;

    const auto landOne = [&config](std::uint32_t seed,
                                   const yuki::TrackedScene &scene) {
        yuki::SnowSimulation simulation;
        simulation.reset(seed, scene, config);
        for (int step = 0;
             step < 600 && simulation.stats().landedCount == 0;
             ++step)
        {
            simulation.step(scene);
        }
        return simulation;
    };

    yuki::SnowSimulation groundSnow = landOne(7701U, groundScene);
    const yuki::RenderFrame groundBefore =
        groundSnow.buildRenderFrame({1});
    const bool groundEstablished =
        groundSnow.stats().landedCount == 1 &&
        groundBefore.particles.size() == 1 &&
        near(physicalBottomFromLandedRenderInstance(
                 groundBefore.particles[0]),
             groundTop);
    test.check(groundEstablished,
               "ground fixture establishes one landed particle");
    if (!groundEstablished)
        return;

    yuki::SnowSimulation groundWithoutPopup = groundSnow;
    float previousGroundRadius = groundBefore.particles[0].radius;
    bool groundStayedVisibleAndIndependent = true;
    for (std::uint32_t step = 0; step < 120U; ++step)
    {
        groundSnow.step(popupScene);
        groundWithoutPopup.step(groundScene);
        const yuki::RenderFrame withPopup =
            groundSnow.buildRenderFrame({1});
        const yuki::RenderFrame withoutPopup =
            groundWithoutPopup.buildRenderFrame({1});
        groundStayedVisibleAndIndependent =
            groundStayedVisibleAndIndependent &&
            groundSnow.stats().landedCount == 1 &&
            groundSnow.stats().invalidParticleCount == 0 &&
            withPopup.particles.size() == 1 &&
            particlePayloadsEqual(withPopup, withoutPopup) &&
            near(physicalBottomFromLandedRenderInstance(
                     withPopup.particles[0]),
                 groundTop) &&
            withPopup.particles[0].radius < previousGroundRadius;
        if (!withPopup.particles.empty())
            previousGroundRadius = withPopup.particles[0].radius;
    }
    test.check(groundStayedVisibleAndIndependent,
               "popup leaves existing ground snow rendered, tangent and normally melting on its original carrier");

    yuki::SnowSimulation coexistingSnow =
        landOne(7801U, groundScene);
    yuki::SnowConfig twoParticleConfig = config;
    twoParticleConfig.flakeCount = 2;
    coexistingSnow.setConfig(twoParticleConfig);
    for (int step = 0;
         step < 600 && coexistingSnow.stats().landedCount != 2;
         ++step)
    {
        coexistingSnow.step(popupScene);
    }
    const yuki::RenderFrame coexistingBeforeHide =
        coexistingSnow.buildRenderFrame({1});
    const auto groundParticleBeforeHide = std::find_if(
        coexistingBeforeHide.particles.begin(),
        coexistingBeforeHide.particles.end(),
        [](const yuki::ParticleInstance &particle) {
            return near(physicalBottomFromLandedRenderInstance(particle),
                        groundTop);
        });
    const auto popupParticleBeforeHide = std::find_if(
        coexistingBeforeHide.particles.begin(),
        coexistingBeforeHide.particles.end(),
        [](const yuki::ParticleInstance &particle) {
            return near(physicalBottomFromLandedRenderInstance(particle),
                        popupTop);
        });
    const bool independentPilesEstablished =
        coexistingSnow.stats().landedCount == 2 &&
        coexistingBeforeHide.particles.size() == 2 &&
        groundParticleBeforeHide != coexistingBeforeHide.particles.end() &&
        popupParticleBeforeHide != coexistingBeforeHide.particles.end();
    test.check(independentPilesEstablished,
               "ground and expanded taskbar hold distinct simultaneous snow particles");
    if (!independentPilesEstablished)
        return;

    const yuki::ParticleInstance groundBeforeTaskbarHide =
        *groundParticleBeforeHide;
    const yuki::ParticleInstance popupBeforeTaskbarHide =
        *popupParticleBeforeHide;
    coexistingSnow.step(groundScene);
    const yuki::RenderFrame coexistingAfterHide =
        coexistingSnow.buildRenderFrame({1});
    const auto groundParticleAfterHide = std::find_if(
        coexistingAfterHide.particles.begin(),
        coexistingAfterHide.particles.end(),
        [](const yuki::ParticleInstance &particle) {
            return near(physicalBottomFromLandedRenderInstance(particle),
                        groundTop);
        });
    const auto releasedPopupParticle = std::find_if(
        coexistingAfterHide.particles.begin(),
        coexistingAfterHide.particles.end(),
        [&popupBeforeTaskbarHide](const yuki::ParticleInstance &particle) {
            return near(particle.center.x,
                        popupBeforeTaskbarHide.center.x) &&
                   !near(physicalBottomFromLandedRenderInstance(particle),
                         groundTop);
        });
    test.check(coexistingSnow.stats().landedCount == 1 &&
                   coexistingAfterHide.particles.size() == 2 &&
                   groundParticleAfterHide !=
                       coexistingAfterHide.particles.end() &&
                   releasedPopupParticle !=
                       coexistingAfterHide.particles.end() &&
                   near(groundParticleAfterHide->center.x,
                        groundBeforeTaskbarHide.center.x) &&
                   groundParticleAfterHide->radius <
                       groundBeforeTaskbarHide.radius &&
                   near(releasedPopupParticle->center.y,
                        popupBeforeTaskbarHide.center.y -
                            popupBeforeTaskbarHide.radius *
                                kExpectedLandedRenderCenterInsetRatio +
                            2.0f) &&
                   releasedPopupParticle->center.y <
                       groundTop - releasedPopupParticle->radius,
               "taskbar hide leaves ground snow in place and releases only taskbar snow");

    yuki::SnowSimulation popupSnow = landOne(8701U, popupScene);
    const yuki::RenderFrame popupAtLanding =
        popupSnow.buildRenderFrame({1});
    const bool popupEstablished =
        popupSnow.stats().landedCount == 1 &&
        popupAtLanding.particles.size() == 1 &&
        near(physicalBottomFromLandedRenderInstance(
                 popupAtLanding.particles[0]),
             popupTop);
    test.check(popupEstablished,
               "new snow lands independently on the expanded taskbar top");
    if (!popupEstablished)
        return;

    for (int meltStep = 0; meltStep < 30; ++meltStep)
        popupSnow.step(popupScene);
    const yuki::RenderFrame popupBeforeHide =
        popupSnow.buildRenderFrame({1});
    const bool taskbarSnowMeltedBeforeHide =
        popupSnow.stats().landedCount == 1 &&
        popupBeforeHide.particles.size() == 1 &&
        popupBeforeHide.particles[0].radius <
            popupAtLanding.particles[0].radius &&
        popupBeforeHide.particles[0].opacity <
            popupAtLanding.particles[0].opacity;
    test.check(taskbarSnowMeltedBeforeHide,
               "taskbar release fixture begins with partially melted snow");
    if (!taskbarSnowMeltedBeforeHide)
        return;

    popupSnow.step(groundScene);
    const yuki::RenderFrame popupDetached =
        popupSnow.buildRenderFrame({1});
    const float landedPhysicalCenter =
        popupBeforeHide.particles[0].center.y -
        popupBeforeHide.particles[0].radius *
            kExpectedLandedRenderCenterInsetRatio;
    const bool detachedAtTaskbar =
        popupSnow.stats().landedCount == 0 &&
        popupDetached.particles.size() == 1 &&
        popupDetached.particles[0].visualVariant ==
            popupBeforeHide.particles[0].visualVariant &&
        near(popupDetached.particles[0].center.x,
             popupBeforeHide.particles[0].center.x) &&
        near(popupDetached.particles[0].center.y,
             landedPhysicalCenter + 2.0f) &&
        popupDetached.particles[0].center.y <
            groundTop - popupDetached.particles[0].radius;
    popupSnow.step(groundScene);
    const yuki::RenderFrame popupFalling =
        popupSnow.buildRenderFrame({1});
    const bool resumedGravity =
        popupSnow.stats().landedCount == 0 &&
        popupFalling.particles.size() == 1 &&
        popupFalling.particles[0].center.y >
            popupDetached.particles[0].center.y &&
        popupFalling.particles[0].radius <=
            popupDetached.particles[0].radius &&
        popupFalling.particles[0].opacity <=
            popupDetached.particles[0].opacity;
    float previousReleasedRadius = popupFalling.particles.empty()
                                       ? 0.0f
                                       : popupFalling.particles[0].radius;
    float previousReleasedOpacity = popupFalling.particles.empty()
                                        ? 0.0f
                                        : popupFalling.particles[0].opacity;
    bool releasedSnowNeverRegrew = resumedGravity;
    for (int step = 0;
         step < 240 && popupSnow.stats().landedCount == 0;
         ++step)
    {
        popupSnow.step(groundScene);
        const yuki::RenderFrame frame = popupSnow.buildRenderFrame({1});
        if (frame.particles.size() != 1)
        {
            releasedSnowNeverRegrew = false;
            continue;
        }
        releasedSnowNeverRegrew = releasedSnowNeverRegrew &&
            frame.particles[0].radius <= previousReleasedRadius &&
            frame.particles[0].opacity <= previousReleasedOpacity;
        previousReleasedRadius = frame.particles[0].radius;
        previousReleasedOpacity = frame.particles[0].opacity;
    }
    const yuki::RenderFrame popupOnGround =
        popupSnow.buildRenderFrame({1});
    test.check(detachedAtTaskbar && resumedGravity,
               "taskbar snow detaches at its current coordinates and resumes gravity");
    test.check(releasedSnowNeverRegrew &&
                   popupSnow.stats().landedCount == 1 &&
                   popupOnGround.particles.size() == 1 &&
                   near(physicalBottomFromLandedRenderInstance(
                            popupOnGround.particles[0]),
                        groundTop) &&
                   popupOnGround.particles[0].radius <=
                       popupBeforeHide.particles[0].radius &&
                   popupOnGround.particles[0].opacity <=
                       popupBeforeHide.particles[0].opacity,
               "released taskbar snow reaches ground without radius or opacity regrowth");

    auto windowScene = groundScene;
    windowScene.windowObservationValid = true;
    windowScene.windowStates = {
        {windowOwnerId, yuki::WindowPresence::active}};
    windowScene.windowSnowSupports = {
        {windowOwnerId,
         {1},
         yuki::WindowSnowSupportState::eligibleVisible}};
    windowScene.carriers.insert(
        windowScene.carriers.begin(), windowTopCarrier);

    yuki::SnowSimulation windowSnow = landOne(9701U, windowScene);
    const yuki::RenderFrame windowBeforeSuppression =
        windowSnow.buildRenderFrame({1});
    const bool windowEstablished =
        windowSnow.stats().landedCount == 1 &&
        windowBeforeSuppression.particles.size() == 1 &&
        near(physicalBottomFromLandedRenderInstance(
                 windowBeforeSuppression.particles[0]),
             windowTop);
    test.check(windowEstablished,
               "window fixture establishes snow on an owned top carrier");
    if (!windowEstablished)
        return;

    yuki::SnowSimulation oneVisibleWindowStep = windowSnow;
    oneVisibleWindowStep.step(windowScene);
    const yuki::RenderFrame expectedWindowAfterRestore =
        oneVisibleWindowStep.buildRenderFrame({1});

    auto fullscreenSuppressed = groundScene;
    fullscreenSuppressed.windowObservationValid = true;
    fullscreenSuppressed.windowStates = {
        {windowOwnerId, yuki::WindowPresence::active}};
    fullscreenSuppressed.windowSnowSupports = {
        {windowOwnerId,
         {1},
         yuki::WindowSnowSupportState::eligibleSuppressed}};
    bool windowStayedDormant = true;
    for (std::uint32_t step = 0; step < hiddenSteps; ++step)
    {
        windowSnow.step(fullscreenSuppressed);
        windowStayedDormant =
            windowStayedDormant &&
            windowSnow.stats().landedCount == 1 &&
            windowSnow.stats().invalidParticleCount == 0 &&
            windowSnow.buildRenderFrame({1}).particles.empty();
    }
    windowSnow.step(windowScene);
    const yuki::RenderFrame windowAfterRestore =
        windowSnow.buildRenderFrame({1});
    test.check(windowStayedDormant &&
                   particlePayloadsEqual(windowAfterRestore,
                                         expectedWindowAfterRestore),
               "active window snow survives fullscreen suppression without rendering or melting");

    yuki::DesktopSnapshot visibleWindowSnapshot;
    visibleWindowSnapshot.revision = 1U;
    visibleWindowSnapshot.timestampNanoseconds = 1;
    visibleWindowSnapshot.displays = windowScene.displays;
    visibleWindowSnapshot.carriers = windowScene.carriers;
    visibleWindowSnapshot.windowObservationValid = true;
    visibleWindowSnapshot.windowStates = windowScene.windowStates;
    visibleWindowSnapshot.windowSnowSupports =
        windowScene.windowSnowSupports;
    yuki::SceneTracker lkgTracker;
    const yuki::TrackedScene trackedVisibleWindow =
        lkgTracker.reconcile(visibleWindowSnapshot);
    yuki::SnowSimulation failedCaptureSnow =
        landOne(9701U, trackedVisibleWindow);
    yuki::SnowSimulation expectedAfterFailedCapture = failedCaptureSnow;
    expectedAfterFailedCapture.step(trackedVisibleWindow);

    yuki::DesktopSnapshot failedWindowSnapshot;
    failedWindowSnapshot.revision = 2U;
    failedWindowSnapshot.timestampNanoseconds = 2;
    failedWindowSnapshot.displays = windowScene.displays;
    failedWindowSnapshot.carriers = {ground};
    failedWindowSnapshot.windowObservationValid = false;
    const yuki::TrackedScene trackedFailedWindow =
        lkgTracker.reconcile(failedWindowSnapshot);
    bool failedCaptureStayedDormant =
        !trackedFailedWindow.windowObservationValid &&
        trackedFailedWindow.windowSnowSupports.size() == 1U &&
        trackedFailedWindow.windowSnowSupports[0].state ==
            yuki::WindowSnowSupportState::eligibleSuppressed;
    for (std::uint32_t step = 0; step < hiddenSteps; ++step)
    {
        failedCaptureSnow.step(trackedFailedWindow);
        failedCaptureStayedDormant = failedCaptureStayedDormant &&
            failedCaptureSnow.stats().landedCount == 1U &&
            failedCaptureSnow.buildRenderFrame({1}).particles.empty();
    }
    visibleWindowSnapshot.revision = 3U;
    visibleWindowSnapshot.timestampNanoseconds = 3;
    const yuki::TrackedScene trackedRestoredWindow =
        lkgTracker.reconcile(visibleWindowSnapshot);
    failedCaptureSnow.step(trackedRestoredWindow);
    test.check(
        failedCaptureStayedDormant &&
            particlePayloadsEqual(
                failedCaptureSnow.buildRenderFrame({1}),
                expectedAfterFailedCapture.buildRenderFrame({1})),
        "failed atomic capture explicitly suppresses exact LKG support and restores it without release or melt");

    const yuki::CarrierSurface secondDisplayGround{
        {51},
        {2},
        {0.0f, groundTop, 320.0f, 240.0f},
        true};
    const yuki::CarrierSurface secondDisplayWindowCarrier{
        {52},
        {2},
        {0.0f, windowTop, 320.0f, windowTop + 1.0f},
        true,
        windowOwnerId};
    auto spanningScene = makeScene(320.0f, 240.0f);
    spanningScene.displays.push_back(
        makeDisplay(2, 320.0f, 240.0f));
    spanningScene.windowObservationValid = true;
    spanningScene.windowStates = {
        {windowOwnerId, yuki::WindowPresence::active}};
    spanningScene.windowSnowSupports = {
        {windowOwnerId,
         {1},
         yuki::WindowSnowSupportState::eligibleVisible},
        {windowOwnerId,
         {2},
         yuki::WindowSnowSupportState::eligibleVisible}};
    spanningScene.carriers = {
        windowTopCarrier,
        secondDisplayWindowCarrier,
        ground,
        secondDisplayGround};

    yuki::SnowConfig spanningConfig = config;
    spanningConfig.flakeCount = 2;
    yuki::SnowSimulation spanningWindowSnow;
    spanningWindowSnow.reset(11701U, spanningScene, spanningConfig);
    for (int step = 0;
         step < 600 && spanningWindowSnow.stats().landedCount != 2;
         ++step)
    {
        spanningWindowSnow.step(spanningScene);
    }
    const yuki::RenderFrame spanningPrimaryBefore =
        spanningWindowSnow.buildRenderFrame({1});
    const yuki::RenderFrame spanningSecondaryBefore =
        spanningWindowSnow.buildRenderFrame({2});
    const bool spanningEstablished =
        spanningWindowSnow.stats().landedCount == 2 &&
        spanningPrimaryBefore.particles.size() == 1 &&
        spanningSecondaryBefore.particles.size() == 1 &&
        near(physicalBottomFromLandedRenderInstance(
                 spanningPrimaryBefore.particles[0]),
             windowTop) &&
        near(physicalBottomFromLandedRenderInstance(
                 spanningSecondaryBefore.particles[0]),
             windowTop);
    test.check(spanningEstablished,
               "spanning-window fixture lands one particle per display");
    if (!spanningEstablished)
        return;

    const yuki::SnowSimulation spanningEstablishedSnow =
        spanningWindowSnow;
    yuki::SnowSimulation oneVisibleSpanningStep = spanningWindowSnow;
    oneVisibleSpanningStep.step(spanningScene);
    const yuki::RenderFrame expectedPrimaryAfterRestore =
        oneVisibleSpanningStep.buildRenderFrame({1});

    auto primaryFullscreenScene = spanningScene;
    primaryFullscreenScene.displays[0].windowCarriersSuppressed = true;
    primaryFullscreenScene.windowSnowSupports[0].state =
        yuki::WindowSnowSupportState::eligibleSuppressed;
    primaryFullscreenScene.carriers.erase(
        std::remove_if(
            primaryFullscreenScene.carriers.begin(),
            primaryFullscreenScene.carriers.end(),
            [windowCarrierId](const yuki::CarrierSurface &carrier) {
                return carrier.id == windowCarrierId;
            }),
        primaryFullscreenScene.carriers.end());
    spanningWindowSnow.step(primaryFullscreenScene);
    const yuki::RenderFrame primarySuppressedFirst =
        spanningWindowSnow.buildRenderFrame({1});
    const yuki::RenderFrame secondaryNormalFirst =
        spanningWindowSnow.buildRenderFrame({2});
    const bool secondaryRemainedNormal =
        primarySuppressedFirst.particles.empty() &&
        secondaryNormalFirst.particles.size() == 1 &&
        secondaryNormalFirst.particles[0].radius <
            spanningSecondaryBefore.particles[0].radius &&
        near(physicalBottomFromLandedRenderInstance(
                 secondaryNormalFirst.particles[0]),
             windowTop);
    bool primaryStayedDormant = secondaryRemainedNormal;
    for (std::uint32_t step = 1; step < hiddenSteps; ++step)
    {
        spanningWindowSnow.step(primaryFullscreenScene);
        primaryStayedDormant = primaryStayedDormant &&
            spanningWindowSnow.stats().invalidParticleCount == 0 &&
            spanningWindowSnow.buildRenderFrame({1}).particles.empty();
    }
    spanningWindowSnow.step(spanningScene);
    const yuki::RenderFrame spanningPrimaryRestored =
        spanningWindowSnow.buildRenderFrame({1});
    test.check(primaryStayedDormant &&
                   particlePayloadsEqual(spanningPrimaryRestored,
                                         expectedPrimaryAfterRestore),
               "per-display suppression preserves primary snow while the same owner remains normal on secondary");

    yuki::SnowSimulation occludedPrimarySnow = spanningEstablishedSnow;
    auto primaryOccludedScene = spanningScene;
    primaryOccludedScene.windowSnowSupports[0].state =
        yuki::WindowSnowSupportState::eligibleOccluded;
    primaryOccludedScene.carriers.erase(
        std::remove_if(
            primaryOccludedScene.carriers.begin(),
            primaryOccludedScene.carriers.end(),
            [windowCarrierId](const yuki::CarrierSurface &carrier) {
                return carrier.id == windowCarrierId;
            }),
        primaryOccludedScene.carriers.end());
    occludedPrimarySnow.step(primaryOccludedScene);
    const yuki::RenderFrame occludedPrimary =
        occludedPrimarySnow.buildRenderFrame({1});
    const yuki::RenderFrame visibleSecondary =
        occludedPrimarySnow.buildRenderFrame({2});
    occludedPrimarySnow.step(spanningScene);
    const yuki::RenderFrame occludedPrimaryRestored =
        occludedPrimarySnow.buildRenderFrame({1});
    test.check(occludedPrimary.particles.empty() &&
                   visibleSecondary.particles.size() == 1U &&
                   occludedPrimarySnow.stats().landedCount == 2U &&
                   particlePayloadsEqual(occludedPrimaryRestored,
                                         expectedPrimaryAfterRestore),
               "an exact occluded owner/display pair sleeps and restores even while the same owner remains visible on another display");

    yuki::SnowSimulation workspaceHidden = landOne(9701U, windowScene);
    auto workspaceHiddenScene = groundScene;
    workspaceHiddenScene.windowObservationValid = true;
    workspaceHiddenScene.windowStates = {
        {windowOwnerId, yuki::WindowPresence::workspaceHidden}};
    workspaceHiddenScene.windowSnowSupports = {
        {windowOwnerId,
         {1},
         yuki::WindowSnowSupportState::eligibleSuppressed}};
    for (std::uint32_t step = 0; step < hiddenSteps; ++step)
        workspaceHidden.step(workspaceHiddenScene);
    test.check(workspaceHidden.stats().landedCount == 1 &&
                   workspaceHidden.stats().invalidParticleCount == 0 &&
                   workspaceHidden.buildRenderFrame({1}).particles.empty(),
               "workspace-hidden live owner keeps its snow dormant");

    yuki::SnowSimulation contractedWindow = landOne(9701U, windowScene);
    auto contractedScene = windowScene;
    const float landedWindowX =
        windowBeforeSuppression.particles[0].center.x;
    if (landedWindowX < 160.0f)
        contractedScene.carriers[0].bounds.left = 160.0f;
    else
        contractedScene.carriers[0].bounds.right = 160.0f;
    contractedWindow.step(contractedScene);
    test.check(contractedWindow.stats().landedCount == 0,
               "same-owner width contraction is definitive and releases snow");

    yuki::SnowSimulation ineligibleWindow = landOne(9701U, windowScene);
    auto ineligibleScene = groundScene;
    ineligibleScene.displays[0].windowCarriersSuppressed = true;
    ineligibleScene.windowObservationValid = true;
    ineligibleScene.windowStates = {
        {windowOwnerId, yuki::WindowPresence::active}};
    ineligibleScene.windowSnowSupports = {
        {windowOwnerId,
         {1},
         yuki::WindowSnowSupportState::ineligible}};
    ineligibleWindow.step(ineligibleScene);
    const yuki::RenderFrame ineligibleDetached =
        ineligibleWindow.buildRenderFrame({1});
    ineligibleWindow.step(ineligibleScene);
    const yuki::RenderFrame ineligibleFalling =
        ineligibleWindow.buildRenderFrame({1});
    test.check(ineligibleWindow.stats().landedCount == 0U &&
                   ineligibleDetached.particles.size() == 1U &&
                   ineligibleFalling.particles.size() == 1U &&
                   ineligibleFalling.particles[0].center.y >
                       ineligibleDetached.particles[0].center.y,
               "a layered/tool/complex or otherwise ineligible exact pair releases old snow even under broad display suppression");

    yuki::SnowSimulation missingPairWindow = landOne(9701U, windowScene);
    auto missingPairScene = groundScene;
    missingPairScene.windowObservationValid = true;
    missingPairScene.windowStates = {
        {windowOwnerId, yuki::WindowPresence::active}};
    missingPairWindow.step(missingPairScene);
    test.check(missingPairWindow.stats().landedCount == 0U,
               "an active owner missing the exact display pair releases stale off-display snow");

    yuki::SnowSimulation conflictingPairWindow =
        landOne(9701U, windowScene);
    auto conflictingPairScene = groundScene;
    conflictingPairScene.windowObservationValid = true;
    conflictingPairScene.windowStates = {
        {windowOwnerId, yuki::WindowPresence::active}};
    conflictingPairScene.windowSnowSupports = {
        {windowOwnerId,
         {1},
         yuki::WindowSnowSupportState::eligibleOccluded},
        {windowOwnerId,
         {1},
         yuki::WindowSnowSupportState::ineligible}};
    conflictingPairWindow.step(conflictingPairScene);
    test.check(conflictingPairWindow.stats().landedCount == 0U,
               "duplicate conflicting support facts fail closed instead of selecting an occluded record by order");

    yuki::SnowSimulation movedDisplayWindow = landOne(9701U, windowScene);
    auto movedDisplayScene = groundScene;
    movedDisplayScene.displays.push_back(
        makeDisplay(2, 320.0f, 240.0f));
    movedDisplayScene.windowObservationValid = true;
    movedDisplayScene.windowStates = {
        {windowOwnerId, yuki::WindowPresence::active}};
    movedDisplayScene.windowSnowSupports = {
        {windowOwnerId,
         {2},
         yuki::WindowSnowSupportState::eligibleVisible}};
    auto movedCarrier = windowTopCarrier;
    movedCarrier.displayId = {2};
    movedDisplayScene.carriers.insert(
        movedDisplayScene.carriers.begin(), movedCarrier);
    movedDisplayWindow.step(movedDisplayScene);
    test.check(movedDisplayWindow.stats().landedCount == 0,
               "same owner represented on another display releases stale local snow");

    yuki::SnowSimulation retiredWindow = landOne(9701U, windowScene);
    auto retiredScene = groundScene;
    retiredScene.windowObservationValid = true;
    retiredScene.windowStates = {
        {windowOwnerId, yuki::WindowPresence::retired}};
    retiredWindow.step(retiredScene);
    const yuki::RenderFrame retiredDetached =
        retiredWindow.buildRenderFrame({1});
    retiredWindow.step(retiredScene);
    const yuki::RenderFrame retiredFalling =
        retiredWindow.buildRenderFrame({1});
    test.check(retiredWindow.stats().landedCount == 0 &&
                   retiredDetached.particles.size() == 1 &&
                   retiredFalling.particles.size() == 1 &&
                   retiredFalling.particles[0].center.y >
                       retiredDetached.particles[0].center.y,
               "retired or minimized window owner releases snow to natural flight");

    yuki::SnowSimulation destroyedWindow = landOne(9701U, windowScene);
    auto destroyedScene = groundScene;
    destroyedScene.windowObservationValid = true;
    destroyedWindow.step(destroyedScene);
    test.check(destroyedWindow.stats().landedCount == 0,
               "missing owner in a valid observation releases window snow");

    yuki::SnowSimulation ownerlessSupport =
        landOne(10701U, groundScene);
    auto noSupportScene = groundScene;
    noSupportScene.carriers.clear();
    ownerlessSupport.step(noSupportScene);
    test.check(ownerlessSupport.stats().landedCount == 0 &&
                   ownerlessSupport.stats().invalidParticleCount == 0,
               "ordinary ownerless carrier removal still releases immediately");

    yuki::SnowSimulation deterministicA = landOne(7701U, groundScene);
    yuki::SnowSimulation deterministicB = deterministicA;
    for (std::uint32_t step = 0; step < hiddenSteps; ++step)
    {
        deterministicA.step(popupScene);
        deterministicB.step(popupScene);
    }
    deterministicA.step(groundScene);
    deterministicB.step(groundScene);
    test.check(framesEqual(deterministicA.buildRenderFrame({1}),
                           deterministicB.buildRenderFrame({1})),
               "independent popup and dormant-window lifecycles remain deterministic");
}
void testWindowSceneIntervals(TestContext &test)
{
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const std::vector<yuki::Range> normalized =
        yuki::NormalizeTopEdgeRanges({{5.0f, 7.0f},
                                      {1.0f, 3.0f},
                                      {3.0f, 5.0f},
                                      {2.0f, 4.0f},
                                      {9.0f, 9.0f},
                                      {nan, 10.0f}});
    test.check(normalized == std::vector<yuki::Range>{{1.0f, 7.0f}},
               "visible-top ranges sort, deduplicate, and merge adjacency");

    const std::vector<yuki::Range> split = yuki::SubtractTopEdgeRanges(
        {{0.0f, 10.0f}},
        {{8.0f, 12.0f}, {2.0f, 4.0f}, {4.0f, 6.0f}});
    test.check(split == std::vector<yuki::Range>{{0.0f, 2.0f},
                                                 {6.0f, 8.0f}},
               "covered top ranges subtract into normalized disjoint spans");
    test.check(yuki::SubtractTopEdgeRanges({{0.0f, 10.0f}},
                                            {{10.0f, 20.0f}}) ==
                   std::vector<yuki::Range>{{0.0f, 10.0f}},
               "a shared half-open endpoint does not remove either span");
    test.check(yuki::SubtractTopEdgeRanges({{0.0f, 10.0f}},
                                            {{0.0f, 10.0f}})
                   .empty(),
               "complete half-open coverage removes the full top edge");
}

void testWindowSceneOcclusion(TestContext &test)
{
    const std::vector<yuki::DisplaySceneInput> displays = {
        {{1}, {100.0f, 100.0f}}};

    const auto single = yuki::BuildWindowScene(
        displays,
        {makeWindowSceneInput(10, {10.0f, 20.0f, 90.0f, 80.0f}, 0)},
        yuki::SnapshotHealth::healthy);
    const yuki::DisplayWindowScene *singleDisplay =
        findWindowDisplay(single, {1});
    const yuki::WindowFragment *singleWindow =
        singleDisplay == nullptr ? nullptr
                                 : findWindowFragment(*singleDisplay, {10});
    test.check(singleWindow != nullptr &&
                   single.activeWindowIds ==
                       std::vector<yuki::WindowId>{{10}} &&
                   singleWindow->frameLocal ==
                       yuki::Rect{10.0f, 20.0f, 90.0f, 80.0f} &&
                   singleWindow->coverageLocal ==
                       yuki::Rect{10.0f, 20.0f, 90.0f, 80.0f} &&
                   singleWindow->visibleTopSpans ==
                       std::vector<yuki::VisibleTopSpan>{
                           {{10.0f, 90.0f}, 20.0f}},
               "one window exposes one exact display-local top edge");

    const auto partial = yuki::BuildWindowScene(
        displays,
        {makeWindowSceneInput(20, {30.0f, 10.0f, 60.0f, 50.0f}, 0),
         makeWindowSceneInput(21, {10.0f, 20.0f, 90.0f, 80.0f}, 1)},
        yuki::SnapshotHealth::healthy);
    const yuki::DisplayWindowScene *partialDisplay =
        findWindowDisplay(partial, {1});
    const yuki::WindowFragment *partialBack =
        partialDisplay == nullptr ? nullptr
                                  : findWindowFragment(*partialDisplay, {21});
    test.check(partialDisplay != nullptr &&
                   partialDisplay->fragments.size() == 2U &&
                   partialDisplay->fragments[0].id == yuki::WindowId{20} &&
                   partialBack != nullptr &&
                   partialBack->visibleTopSpans ==
                       std::vector<yuki::VisibleTopSpan>{
                           {{10.0f, 30.0f}, 20.0f},
                           {{60.0f, 90.0f}, 20.0f}},
               "a higher Z window splits a lower top edge front-to-back");

    const auto complete = yuki::BuildWindowScene(
        displays,
        {makeWindowSceneInput(30, {0.0f, 10.0f, 100.0f, 60.0f}, 0),
         makeWindowSceneInput(31, {10.0f, 20.0f, 90.0f, 80.0f}, 1)},
        yuki::SnapshotHealth::healthy);
    const yuki::DisplayWindowScene *completeDisplay =
        findWindowDisplay(complete, {1});
    const yuki::WindowFragment *completeBack =
        completeDisplay == nullptr ? nullptr
                                   : findWindowFragment(*completeDisplay, {31});
    test.check(completeBack != nullptr &&
                   completeBack->visibleTopSpans.empty(),
               "a fully occluded lower window emits no visible top edge");

    const auto threeLayers = yuki::BuildWindowScene(
        displays,
        {makeWindowSceneInput(43, {10.0f, 30.0f, 90.0f, 90.0f}, 3),
         makeWindowSceneInput(41, {20.0f, 0.0f, 30.0f, 60.0f}, 0),
         makeWindowSceneInput(42, {50.0f, 10.0f, 70.0f, 60.0f}, 1)},
        yuki::SnapshotHealth::healthy);
    const yuki::DisplayWindowScene *threeDisplay =
        findWindowDisplay(threeLayers, {1});
    const yuki::WindowFragment *threeBack =
        threeDisplay == nullptr ? nullptr
                                : findWindowFragment(*threeDisplay, {43});
    test.check(threeBack != nullptr &&
                   threeBack->visibleTopSpans ==
                       std::vector<yuki::VisibleTopSpan>{
                           {{10.0f, 20.0f}, 30.0f},
                           {{30.0f, 50.0f}, 30.0f},
                           {{70.0f, 90.0f}, 30.0f}},
               "three Z layers can leave multiple deterministic top spans");

    yuki::WindowSceneInput nonCarrying =
        makeWindowSceneInput(50, {30.0f, 10.0f, 60.0f, 50.0f}, 0);
    nonCarrying.canCarrySnow = false;
    const auto nonCarryingOccluder = yuki::BuildWindowScene(
        displays,
        {nonCarrying,
         makeWindowSceneInput(51, {10.0f, 20.0f, 90.0f, 80.0f}, 1)},
        yuki::SnapshotHealth::healthy);
    const yuki::DisplayWindowScene *nonCarryingDisplay =
        findWindowDisplay(nonCarryingOccluder, {1});
    const yuki::WindowFragment *nonCarryingBack =
        nonCarryingDisplay == nullptr
            ? nullptr
            : findWindowFragment(*nonCarryingDisplay, {51});
    test.check(nonCarryingBack != nullptr &&
                   nonCarryingBack->visibleTopSpans ==
                       std::vector<yuki::VisibleTopSpan>{
                           {{10.0f, 30.0f}, 20.0f},
                           {{60.0f, 90.0f}, 20.0f}},
               "a non-carrying window still occludes lower snow carriers");

    yuki::WindowSceneInput transparent = nonCarrying;
    transparent.id                     = {52};
    transparent.occludesSnow           = false;
    const auto nonOccluding = yuki::BuildWindowScene(
        displays,
        {transparent,
         makeWindowSceneInput(53, {10.0f, 20.0f, 90.0f, 80.0f}, 1)},
        yuki::SnapshotHealth::healthy);
    const yuki::DisplayWindowScene *nonOccludingDisplay =
        findWindowDisplay(nonOccluding, {1});
    const yuki::WindowFragment *nonOccludingBack =
        nonOccludingDisplay == nullptr
            ? nullptr
            : findWindowFragment(*nonOccludingDisplay, {53});
    test.check(nonOccludingBack != nullptr &&
                   nonOccludingBack->visibleTopSpans ==
                       std::vector<yuki::VisibleTopSpan>{
                           {{10.0f, 90.0f}, 20.0f}},
               "a non-occluding higher window leaves the lower edge visible");

    const auto verticalBoundary = yuki::BuildWindowScene(
        displays,
        {makeWindowSceneInput(60, {20.0f, 0.0f, 80.0f, 20.0f}, 0),
         makeWindowSceneInput(61, {10.0f, 20.0f, 90.0f, 80.0f}, 1)},
        yuki::SnapshotHealth::healthy);
    const yuki::DisplayWindowScene *boundaryDisplay =
        findWindowDisplay(verticalBoundary, {1});
    const yuki::WindowFragment *boundaryBack =
        boundaryDisplay == nullptr
            ? nullptr
            : findWindowFragment(*boundaryDisplay, {61});
    test.check(boundaryBack != nullptr &&
                   boundaryBack->visibleTopSpans ==
                       std::vector<yuki::VisibleTopSpan>{
                           {{10.0f, 20.0f}, 20.0f},
                           {{20.0f, 80.0f}, 0.0f},
                           {{80.0f, 90.0f}, 20.0f}},
               "an occluder bottom touching a top edge leaves a zero-height half-open span");

    const auto lowerOcclusion = yuki::BuildWindowScene(
        displays,
        {makeWindowSceneInput(62, {30.0f, 40.0f, 60.0f, 80.0f}, 0),
         makeWindowSceneInput(63, {10.0f, 10.0f, 90.0f, 90.0f}, 1)},
        yuki::SnapshotHealth::healthy);
    const yuki::DisplayWindowScene *lowerOcclusionDisplay =
        findWindowDisplay(lowerOcclusion, {1});
    const yuki::WindowFragment *lowerOcclusionBack =
        lowerOcclusionDisplay == nullptr
            ? nullptr
            : findWindowFragment(*lowerOcclusionDisplay, {63});
    test.check(lowerOcclusionBack != nullptr &&
                   lowerOcclusionBack->visibleTopSpans ==
                       std::vector<yuki::VisibleTopSpan>{
                           {{10.0f, 90.0f}, 10.0f}},
               "a higher-Z window below the surface does not limit upward growth");

    const auto aboveOcclusion = yuki::BuildWindowScene(
        displays,
        {makeWindowSceneInput(64, {30.0f, 10.0f, 60.0f, 40.0f}, 0),
         makeWindowSceneInput(65, {10.0f, 50.0f, 90.0f, 90.0f}, 1)},
        yuki::SnapshotHealth::healthy);
    const yuki::DisplayWindowScene *aboveDisplay =
        findWindowDisplay(aboveOcclusion, {1});
    const yuki::WindowFragment *aboveBack =
        aboveDisplay == nullptr ? nullptr
                                : findWindowFragment(*aboveDisplay, {65});
    test.check(aboveBack != nullptr &&
                   aboveBack->visibleTopSpans ==
                       std::vector<yuki::VisibleTopSpan>{
                           {{10.0f, 30.0f}, 50.0f},
                           {{30.0f, 60.0f}, 10.0f},
                           {{60.0f, 90.0f}, 50.0f}},
               "a higher-Z window above a surface limits upward height by the gap");

    const auto coveringDirection = yuki::BuildWindowScene(
        displays,
        {makeWindowSceneInput(66, {30.0f, 40.0f, 60.0f, 80.0f}, 0),
         makeWindowSceneInput(67, {10.0f, 50.0f, 90.0f, 90.0f}, 1)},
        yuki::SnapshotHealth::healthy);
    const yuki::DisplayWindowScene *coveringDirectionDisplay =
        findWindowDisplay(coveringDirection, {1});
    const yuki::WindowFragment *coveringDirectionBack =
        coveringDirectionDisplay == nullptr
            ? nullptr
            : findWindowFragment(*coveringDirectionDisplay, {67});
    test.check(coveringDirectionBack != nullptr &&
                   coveringDirectionBack->visibleTopSpans ==
                       std::vector<yuki::VisibleTopSpan>{
                           {{10.0f, 30.0f}, 50.0f},
                           {{60.0f, 90.0f}, 50.0f}},
               "a higher-Z window containing the surface Y removes that top span");
}

void testWindowSceneDisplaysAndModes(TestContext &test)
{
    const yuki::DisplaySceneInput left{{1}, {1280.0f, 720.0f}};
    const yuki::DisplaySceneInput right{{2}, {2048.0f, 1152.0f}};
    yuki::WindowSceneInput leftPart = makeWindowSceneInput(
        70, {1180.0f, 100.0f, 1446.6666f, 400.0f}, 0, {1});
    leftPart.coverageLocal = {1180.0f, 100.0f, 1280.0f, 400.0f};
    leftPart.ownerTopRange01 = {0.0f, 0.375f};
    yuki::WindowSceneInput rightPart = makeWindowSceneInput(
        70, {-120.0f, 120.0f, 200.0f, 480.0f}, 0, {2});
    rightPart.coverageLocal = {0.0f, 120.0f, 200.0f, 480.0f};
    rightPart.ownerTopRange01 = {0.375f, 1.0f};
    const auto mixed = yuki::BuildWindowScene(
        {left, right}, {leftPart, rightPart}, yuki::SnapshotHealth::healthy);
    const yuki::DisplayWindowScene *leftScene =
        findWindowDisplay(mixed, {1});
    const yuki::DisplayWindowScene *rightScene =
        findWindowDisplay(mixed, {2});
    const yuki::WindowFragment *leftFragment =
        leftScene == nullptr ? nullptr : findWindowFragment(*leftScene, {70});
    const yuki::WindowFragment *rightFragment =
        rightScene == nullptr ? nullptr
                              : findWindowFragment(*rightScene, {70});
    test.check(leftFragment != nullptr && rightFragment != nullptr &&
                   leftFragment->frameLocal == leftPart.frameLocal &&
                   leftFragment->coverageLocal == leftPart.coverageLocal &&
                   rightFragment->frameLocal == rightPart.frameLocal &&
                   rightFragment->coverageLocal == rightPart.coverageLocal &&
                   leftFragment->ownerTopRange01 ==
                       yuki::Range{0.0f, 0.375f} &&
                   rightFragment->ownerTopRange01 ==
                       yuki::Range{0.375f, 1.0f},
               "core preserves platform-projected local fragments and owner provenance");
    test.check(leftFragment != nullptr && rightFragment != nullptr &&
                   leftFragment->visibleTopSpans.size() == 1U &&
                   rightFragment->visibleTopSpans.size() == 1U &&
                   leftFragment->visibleTopSpans[0].horizontal ==
                       yuki::Range{1180.0f, 1280.0f} &&
                   rightFragment->visibleTopSpans[0].horizontal ==
                       yuki::Range{0.0f, 200.0f},
               "cross-display owner fragments retain independent local half-open spans");

    const yuki::DisplaySceneInput unit{{4}, {1000.0f, 1000.0f}};
    const yuki::DisplaySceneInput scaled150{{5}, {720.0f, 1280.0f}};
    const auto orientations = yuki::BuildWindowScene(
        {unit, right, scaled150}, {}, yuki::SnapshotHealth::healthy);
    test.check(orientations.displays.size() == 3U &&
                   orientations.displays[0].mode ==
                       yuki::DisplaySceneMode::normal &&
                   orientations.displays[1].mode ==
                       yuki::DisplaySceneMode::normal &&
                   orientations.displays[2].mode ==
                       yuki::DisplaySceneMode::normal,
               "100/125/150% landscape and portrait viewports are valid empty scenes");

    yuki::WindowSceneInput classified =
        makeWindowSceneInput(80, {10.0f, 10.0f, 40.0f, 40.0f}, 0);
    classified.role     = yuki::WindowRole::tool;
    classified.accuracy = yuki::GeometryAccuracy::approximate;
    classified.approximationReason =
        yuki::ApproximationReason::layered |
        yuki::ApproximationReason::transparent |
        yuki::ApproximationReason::toolWindow |
        yuki::ApproximationReason::dwmBoundsUnavailable |
        yuki::ApproximationReason::classificationHeuristic |
        yuki::ApproximationReason::identityUnverified;
    const auto classifiedScene = yuki::BuildWindowScene(
        {{{1}, {100.0f, 100.0f}}},
        {classified},
        yuki::SnapshotHealth::degraded);
    const yuki::WindowFragment &classifiedFragment =
        classifiedScene.displays[0].fragments[0];
    test.check(classifiedScene.health == yuki::SnapshotHealth::degraded &&
                   classifiedFragment.role == yuki::WindowRole::tool &&
                   classifiedFragment.accuracy ==
                       yuki::GeometryAccuracy::approximate &&
                   yuki::hasApproximationReason(
                       classifiedFragment.approximationReason,
                       yuki::ApproximationReason::layered) &&
                   yuki::hasApproximationReason(
                       classifiedFragment.approximationReason,
                       yuki::ApproximationReason::identityUnverified),
               "classification role, accuracy, and approximation reasons survive the seam");

    yuki::WindowSceneInput hidden = classified;
    hidden.id                     = {81};
    hidden.workspaceHidden        = true;
    const auto filtered = yuki::BuildWindowScene(
        {{{1}, {100.0f, 100.0f}}},
        {hidden},
        yuki::SnapshotHealth::healthy,
        yuki::WorkspaceVisibilityCapability::available);
    test.check(filtered.displays[0].fragments.empty() &&
                   filtered.activeWindowIds.empty() &&
                   filtered.workspaceHiddenWindowIds ==
                       std::vector<yuki::WindowId>{{81}} &&
                   filtered.workspaceVisibilityCapability ==
                       yuki::WorkspaceVisibilityCapability::available,
               "a workspace-hidden ID remains explicit but cannot enter fragments");

    const std::vector<yuki::DisplaySceneInput> modeDisplays = {
        {{10}, {100.0f, 100.0f}, yuki::TaskbarSnapshotHealth::pending},
        {{11}, {100.0f, 100.0f}, yuki::TaskbarSnapshotHealth::recovered}};
    yuki::WindowSceneInput fullscreen =
        makeWindowSceneInput(90,
                             {0.0f, 0.0f, 100.0f, 100.0f},
                             0,
                             {10});
    fullscreen.foreground = true;
    const auto modes = yuki::BuildWindowScene(
        modeDisplays, {fullscreen}, yuki::SnapshotHealth::healthy);
    test.check(modes.displays[0].mode ==
                       yuki::DisplaySceneMode::fullscreenGround &&
                   modes.displays[0].fragments[0].visibleTopSpans.empty() &&
                   modes.displays[1].mode == yuki::DisplaySceneMode::normal &&
                   modes.displays[0].taskbarHealth ==
                       yuki::TaskbarSnapshotHealth::pending &&
                   modes.displays[1].taskbarHealth ==
                       yuki::TaskbarSnapshotHealth::recovered,
               "fullscreen-ground affects only the physically covered display");

    yuki::WindowSceneInput toleranceAccepted =
        makeWindowSceneInput(92,
                             {1.0f, 0.0f, 100.0f, 100.0f},
                             0,
                             {10});
    const auto acceptedMode = yuki::BuildWindowScene(
        modeDisplays,
        {toleranceAccepted},
        yuki::SnapshotHealth::healthy);
    test.check(acceptedMode.displays[0].mode ==
                   yuki::DisplaySceneMode::fullscreenGround,
               "fullscreen accepts a two-DIP edge tolerance at 99 percent coverage");

    yuki::WindowSceneInput spanningFullscreen = makeWindowSceneInput(
        97, {-40.0f, -20.0f, 140.0f, 120.0f}, 0, {10});
    spanningFullscreen.coverageLocal = {0.0f, 0.0f, 100.0f, 100.0f};
    spanningFullscreen.hasPhysicalTopEdge = false;
    spanningFullscreen.ownerTopRange01 = {0.25f, 0.75f};
    const auto spanningMode = yuki::BuildWindowScene(
        modeDisplays,
        {spanningFullscreen},
        yuki::SnapshotHealth::healthy);
    test.check(spanningMode.displays[0].mode ==
                       yuki::DisplaySceneMode::fullscreenGround &&
                   spanningMode.displays[0]
                       .fragments[0]
                       .visibleTopSpans.empty(),
               "an oversized cross-display frame can fullscreen one covered display without inventing a top edge");

    yuki::WindowSceneInput insufficientCoverage = toleranceAccepted;
    insufficientCoverage.id                     = {93};
    insufficientCoverage.frameLocal.left = 1.1f;
    insufficientCoverage.coverageLocal.left = 1.1f;
    const auto coverageRejected = yuki::BuildWindowScene(
        modeDisplays,
        {insufficientCoverage},
        yuki::SnapshotHealth::healthy);
    test.check(coverageRejected.displays[0].mode ==
                   yuki::DisplaySceneMode::normal,
               "fullscreen rejects less than 99 percent display coverage");

    yuki::WindowSceneInput edgeMismatch = toleranceAccepted;
    edgeMismatch.id                     = {94};
    edgeMismatch.frameLocal.left = 2.1f;
    const auto edgeRejected = yuki::BuildWindowScene(
        modeDisplays, {edgeMismatch}, yuki::SnapshotHealth::healthy);
    test.check(edgeRejected.displays[0].mode ==
                   yuki::DisplaySceneMode::normal,
               "fullscreen rejects a frame edge error beyond two DIP");

    yuki::WindowSceneInput higherSmall =
        makeWindowSceneInput(95,
                             {10.0f, 10.0f, 30.0f, 30.0f},
                             0,
                             {10});
    yuki::WindowSceneInput lowerForeground = fullscreen;
    lowerForeground.id                     = {96};
    lowerForeground.zOrder                 = 1;
    lowerForeground.foreground             = true;
    const auto strictZ = yuki::BuildWindowScene(
        modeDisplays,
        {lowerForeground, higherSmall},
        yuki::SnapshotHealth::healthy);
    test.check(strictZ.displays[0].mode == yuki::DisplaySceneMode::normal &&
                   strictZ.displays[0].fragments[0].id ==
                       yuki::WindowId{95},
               "foreground metadata cannot jump over the true frontmost mode candidate");

    yuki::WindowSceneInput ignoredFullscreen = fullscreen;
    ignoredFullscreen.id                     = {91};
    ignoredFullscreen.participatesInWindowMode = false;
    const auto ignoredMode = yuki::BuildWindowScene(
        modeDisplays,
        {ignoredFullscreen},
        yuki::SnapshotHealth::healthy);
    test.check(ignoredMode.displays[0].mode ==
                   yuki::DisplaySceneMode::normal,
               "a non-participating role cannot trigger fullscreen mode");

    const auto failure = yuki::BuildWindowScene(
        modeDisplays, {fullscreen}, yuki::SnapshotHealth::failed);
    test.check(failure.displays.size() == 2U &&
                   failure.displays[0].mode ==
                       yuki::DisplaySceneMode::groundFallback &&
                   failure.displays[1].mode ==
                       yuki::DisplaySceneMode::groundFallback &&
                   failure.displays[0].fragments.empty() &&
                   failure.displays[1].fragments.empty() &&
                   failure.activeWindowIds.empty() &&
                   failure.workspaceHiddenWindowIds.empty() &&
                   failure.displays[0].taskbarHealth ==
                       yuki::TaskbarSnapshotHealth::pending &&
                   failure.displays[1].taskbarHealth ==
                       yuki::TaskbarSnapshotHealth::recovered,
               "capture failure discards stale windows and selects ground fallback per display");

    std::vector<yuki::WindowSceneInput> ordered = {
        makeWindowSceneInput(102, {30.0f, 10.0f, 60.0f, 50.0f}, 2),
        makeWindowSceneInput(101, {10.0f, 20.0f, 90.0f, 80.0f}, 1)};
    std::vector<yuki::WindowSceneInput> reversed = ordered;
    std::reverse(reversed.begin(), reversed.end());
    const auto replayOne = yuki::BuildWindowScene(
        {{{1}, {100.0f, 100.0f}}},
        ordered,
        yuki::SnapshotHealth::healthy);
    const auto replayTwo = yuki::BuildWindowScene(
        {{{1}, {100.0f, 100.0f}}},
        reversed,
        yuki::SnapshotHealth::healthy);
    test.check(replayOne == replayTwo,
               "explicit Z order gives deterministic output independent of enumeration storage order");
}

void testReplay(TestContext &test)
{
    auto scene = makeScene();
    scene.pointer.valid             = true;
    scene.pointer.moving            = true;
    scene.pointer.displayId         = {1};
    scene.pointer.position          = {400.0f, 200.0f};
    scene.pointer.velocityPerSecond = {30.0f, 0.0f};

    yuki::SnowConfig config;
    config.flakeCount               = 1000;
    config.windStrength             = -0.75f;
    config.fallSpeedScale           = 1.4f;
    config.pointerInteractionEnabled = true;

    yuki::SnowSimulation first;
    yuki::SnowSimulation second;
    yuki::SnowSimulation different;
    first.reset(20260812U, scene, config);
    second.reset(20260812U, scene, config);
    different.reset(20260813U, scene, config);

    const yuki::RenderFrame initialFirst = first.buildRenderFrame({1});
    const yuki::RenderFrame initialSecond = second.buildRenderFrame({1});
    const yuki::RenderFrame initialDifferent =
        different.buildRenderFrame({1});
    test.check(framesEqual(initialFirst, initialSecond),
               "same seed initialization is field-for-field identical");
    test.check(frameMetadataEqual(initialFirst, initialDifferent) &&
                   !particlePayloadsEqual(initialFirst, initialDifferent),
               "different seed changes initial particles at the same tick");

    for (int step = 0; step < 240; ++step)
    {
        first.step(scene);
        second.step(scene);
        different.step(scene);
    }
    test.check(framesEqual(first.buildRenderFrame({1}),
                           second.buildRenderFrame({1})),
               "same seed and same input reproduce an identical RenderFrame");

    const yuki::RenderFrame firstFrame = first.buildRenderFrame({1});
    const yuki::RenderFrame secondFrame = second.buildRenderFrame({1});
    const yuki::RenderFrame differentFrame = different.buildRenderFrame({1});
    test.check(framesEqual(firstFrame, secondFrame),
               "same seed replay remains identical at equal simulation tick");
    test.check(frameMetadataEqual(firstFrame, differentFrame),
               "different seed comparison uses identical inputs and tick");
    test.check(!particlePayloadsEqual(firstFrame, differentFrame),
               "different seed changes particle state at the same tick");
}
}  // namespace

int main()
{
    TestContext test;
    testGeometryAndConfig(test);
    testDeterministicRng(test);
    testFixedStepScheduler(test);
    testPointerHistory(test);
    testIneligiblePointerMovementIsNotReplayed(test);
    testCountsValidityAndHeadlessFrames(test);
    testMultiDisplayQuotasAndFrames(test);
    testTopologyReconciliation(test);
    testDisplaySeamsAndExteriorEdges(test);
    testTopologyTransitionReplay(test);
    testForces(test);
    testCollisionLifecycleAndRespawn(test);
    testCarrierTangentGeometry(test);
    testIndependentCarrierLifecycles(test);
    testWindowSceneIntervals(test);
    testWindowSceneOcclusion(test);
    testWindowSceneDisplaysAndModes(test);
    testReplay(test);
    return test.finish();
}
