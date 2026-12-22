#include "yuki/config/AppSettings.h"
#include "yuki/dreamy/DreamySandRasterizer.h"
#include "yuki/dreamy/DreamySnowConfig.h"
#include "yuki/dreamy/DreamySnowEngine.h"
#include "yuki/geometry/Types.h"
#include "yuki/platform/IConsoleShell.h"
#include "yuki/platform/IDesktopSceneBackend.h"
#include "yuki/platform/IOverlayBackend.h"
#include "yuki/platform/ISystemServices.h"
#include "yuki/runtime/AppRuntime.h"
#include "yuki/runtime/SuspendPolicy.h"
#include "yuki/scene/SceneTracker.h"
#include "yuki/scene/WindowScene.h"
#include "yuki/simulation/DeterministicRng.h"
#include "yuki/simulation/FixedStepScheduler.h"
#include "yuki/ui/ConsolePresenter.h"
#include "yuki/update/ReleaseUpdatePolicy.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string_view>
#include <vector>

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

void testGeometryAndDreamyConfig(TestContext &test)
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

    yuki::DreamySnowConfig defaultCfg{};
    test.check(defaultCfg.windStrength == 0.0f,
               "default dreamy windStrength is centered at 0.0f");

    yuki::DreamySnowConfig invalid;
    invalid.densityScale     = 99.0f;
    invalid.fallSpeedScale   = std::numeric_limits<float>::infinity();
    invalid.windStrength     = -100.0f;
    invalid.maxPileHeightDip = 1.0f;
    invalid.crystalCount     = 999U;
    const yuki::DreamySnowConfig normalized =
        yuki::normalizeDreamySnowConfig(invalid);
    test.check(normalized.densityScale == 2.5f,
               "dreamy density scale is clamped to maximum");
    test.check(normalized.fallSpeedScale == 1.0f,
               "non-finite fall speed returns to default");
    test.check(normalized.windStrength == -2.0f,
               "dreamy wind is clamped to minimum");
    invalid.windStrength = std::numeric_limits<float>::quiet_NaN();
    test.check(yuki::normalizeDreamySnowConfig(invalid).windStrength == 0.0f,
               "non-finite wind strength normalizes to 0.0f");
    test.check(normalized.maxPileHeightDip == 8.0f,
               "dreamy pile height is clamped to minimum");
    test.check(normalized.crystalCount <= 45U,
               "dreamy crystal count is bounded");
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

    yuki::DeterministicRng normalGolden(0x594B4931U);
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

    latchSnapshot.pointer.valid        = true;
    latchSnapshot.pointer.displayId    = {1};
    latchSnapshot.pointer.position     = {100.0f, 200.0f};
    latchSnapshot.timestampNanoseconds = 10'000'000'000;
    latchTracker.reconcile(latchSnapshot);

    latchSnapshot.pointer.position = {110.0f, 200.0f};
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
    latchTracker.consumePointerMovement();

    latchSnapshot.timestampNanoseconds += 16'666'667;
    scene = latchTracker.reconcile(latchSnapshot);
    test.check(!scene.pointer.moving,
               "consumed movement does not remain active indefinitely");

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
    leftPart.coverageLocal   = {1180.0f, 100.0f, 1280.0f, 400.0f};
    leftPart.ownerTopRange01 = {0.0f, 0.375f};
    yuki::WindowSceneInput rightPart = makeWindowSceneInput(
        70, {-120.0f, 120.0f, 200.0f, 480.0f}, 0, {2});
    rightPart.coverageLocal   = {0.0f, 120.0f, 200.0f, 480.0f};
    rightPart.ownerTopRange01 = {0.375f, 1.0f};
    const auto mixed = yuki::BuildWindowScene(
        {left, right}, {leftPart, rightPart}, yuki::SnapshotHealth::healthy);
    const yuki::DisplayWindowScene *leftScene  = findWindowDisplay(mixed, {1});
    const yuki::DisplayWindowScene *rightScene = findWindowDisplay(mixed, {2});
    const yuki::WindowFragment *leftFragment =
        leftScene == nullptr ? nullptr : findWindowFragment(*leftScene, {70});
    const yuki::WindowFragment *rightFragment =
        rightScene == nullptr ? nullptr : findWindowFragment(*rightScene, {70});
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
        makeWindowSceneInput(90, {0.0f, 0.0f, 100.0f, 100.0f}, 0, {10});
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
        makeWindowSceneInput(92, {1.0f, 0.0f, 100.0f, 100.0f}, 0, {10});
    const auto acceptedMode = yuki::BuildWindowScene(
        modeDisplays, {toleranceAccepted}, yuki::SnapshotHealth::healthy);
    test.check(acceptedMode.displays[0].mode ==
                   yuki::DisplaySceneMode::fullscreenGround,
               "fullscreen accepts a two-DIP edge tolerance at 99 percent coverage");

    yuki::WindowSceneInput spanningFullscreen =
        makeWindowSceneInput(97, {-40.0f, -20.0f, 140.0f, 120.0f}, 0, {10});
    spanningFullscreen.coverageLocal      = {0.0f, 0.0f, 100.0f, 100.0f};
    spanningFullscreen.hasPhysicalTopEdge = false;
    spanningFullscreen.ownerTopRange01    = {0.25f, 0.75f};
    const auto spanningMode = yuki::BuildWindowScene(
        modeDisplays, {spanningFullscreen}, yuki::SnapshotHealth::healthy);
    test.check(spanningMode.displays[0].mode ==
                       yuki::DisplaySceneMode::fullscreenGround &&
                   spanningMode.displays[0]
                       .fragments[0]
                       .visibleTopSpans.empty(),
               "an oversized cross-display frame can fullscreen one covered display without inventing a top edge");

    yuki::WindowSceneInput insufficientCoverage = toleranceAccepted;
    insufficientCoverage.id                     = {93};
    insufficientCoverage.frameLocal.left        = 1.1f;
    insufficientCoverage.coverageLocal.left     = 1.1f;
    const auto coverageRejected = yuki::BuildWindowScene(
        modeDisplays, {insufficientCoverage}, yuki::SnapshotHealth::healthy);
    test.check(coverageRejected.displays[0].mode ==
                   yuki::DisplaySceneMode::normal,
               "fullscreen rejects less than 99 percent display coverage");

    yuki::WindowSceneInput edgeMismatch = toleranceAccepted;
    edgeMismatch.id                     = {94};
    edgeMismatch.frameLocal.left        = 2.1f;
    const auto edgeRejected = yuki::BuildWindowScene(
        modeDisplays, {edgeMismatch}, yuki::SnapshotHealth::healthy);
    test.check(edgeRejected.displays[0].mode ==
                   yuki::DisplaySceneMode::normal,
               "fullscreen rejects a frame edge error beyond two DIP");

    yuki::WindowSceneInput higherSmall =
        makeWindowSceneInput(95, {10.0f, 10.0f, 30.0f, 30.0f}, 0, {10});
    yuki::WindowSceneInput lowerForeground = fullscreen;
    lowerForeground.id                     = {96};
    lowerForeground.zOrder                 = 1;
    lowerForeground.foreground             = true;
    const auto strictZ = yuki::BuildWindowScene(
        modeDisplays, {lowerForeground, higherSmall}, yuki::SnapshotHealth::healthy);
    test.check(strictZ.displays[0].mode == yuki::DisplaySceneMode::normal &&
                   strictZ.displays[0].fragments[0].id == yuki::WindowId{95},
               "foreground metadata cannot jump over the true frontmost mode candidate");

    yuki::WindowSceneInput ignoredFullscreen  = fullscreen;
    ignoredFullscreen.id                      = {91};
    ignoredFullscreen.participatesInWindowMode = false;
    const auto ignoredMode = yuki::BuildWindowScene(
        modeDisplays, {ignoredFullscreen}, yuki::SnapshotHealth::healthy);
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
        {{{1}, {100.0f, 100.0f}}}, ordered, yuki::SnapshotHealth::healthy);
    const auto replayTwo = yuki::BuildWindowScene(
        {{{1}, {100.0f, 100.0f}}}, reversed, yuki::SnapshotHealth::healthy);
    test.check(replayOne == replayTwo,
               "explicit Z order gives deterministic output independent of enumeration storage order");
}

void testForegroundAndBackgroundSnow(TestContext &test)
{
    const yuki::WindowId frontWindow{42};
    const yuki::Rect rearBounds{0.0f, 0.0f, 480.0f, 319.5f};
    const yuki::Rect frontBounds{150.0f, 130.0f, 330.0f, 250.0f};
    yuki::TrackedScene scene;
    scene.windowObservationValid = true;
    scene.displays.push_back(
        {{1}, {480.0f, 320.0f}, {480.0f, 320.0f}, {1.0f, 1.0f}, false});
    scene.carriers.push_back({{100}, {1}, {0.0f, 319.5f, 480.0f, 320.0f}, true});
    scene.carriers.push_back(
        {{420}, {1}, {150.0f, 130.0f, 330.0f, 130.5f}, true, frontWindow,
         {150.0f, 330.0f}, 130.0f});
    scene.windowStates.push_back({frontWindow, yuki::WindowPresence::active});
    scene.windowSnowSupports.push_back(
        {frontWindow, {1}, yuki::WindowSnowSupportState::eligibleVisible, false,
         {150.0f, 330.0f}, 130.0f});
    scene.windowOverhangs.push_back({{41}, {1}, rearBounds});
    scene.windowOverhangs.push_back({frontWindow, {1}, frontBounds});

    yuki::DreamySnowEngine engine(777U);
    yuki::DreamySnowConfig config;
    config.densityScale = 2.2f;
    config.bottomMeltEnabled = false;
    config.snowInFrontOfWindows = false;
    engine.setConfig(config);
    const auto simulate = [&]() {
        engine.reset(scene);
        for (int i = 0; i < 360; ++i)
            engine.step(scene);
    };

    yuki::DreamyRenderFrame frame;
    simulate();
    engine.buildRenderFrame({1}, frame);
    test.check(frame.roofPiles.empty() && engine.stats().roofGrainCount == 0,
               "background flakes masked by the maximized rear window leave the front roof empty");
    test.check(frame.windowMasks == std::vector<yuki::Rect>{rearBounds, frontBounds},
               "background snow masks both window bodies");

    config.snowInFrontOfWindows = true;
    engine.setConfig(config);
    simulate();
    engine.buildRenderFrame({1}, frame);
    test.check(frame.windowMasks.empty() && frame.roofPiles.size() == 1U &&
                   frame.roofPiles.front().windowId == frontWindow &&
                   engine.stats().roofGrainCount > 0U,
               "foreground flakes accumulate on the front roof and clear reused masks");
    test.check(engine.stats().sandGrainCount > 0U,
               "foreground flakes reach the bottom beneath the maximized window");
}

void testForegroundSnowSoftening(TestContext &test)
{
    yuki::TrackedScene wallpaper;
    wallpaper.displays.push_back(
        {{1}, {1280.0f, 800.0f}, {1280.0f, 800.0f}, {1.0f, 1.0f}, false});
    yuki::TrackedScene withWindow = wallpaper;
    withWindow.windowOverhangs.push_back(
        {{42}, {1}, {0.0f, 0.0f, 1280.0f, 700.0f}});

    yuki::DreamySnowConfig config;
    config.snowInFrontOfWindows = true;
    config.accumulationEnabled = false;
    config.densityScale = 2.5f;
    config.crystalCount = 36;
    yuki::DreamySnowEngine clearEngine(777U);
    yuki::DreamySnowEngine windowEngine(777U);
    clearEngine.setConfig(config);
    windowEngine.setConfig(config);
    clearEngine.reset(wallpaper);
    windowEngine.reset(withWindow);
    for (int step = 0; step < 1800; ++step)
    {
        clearEngine.step(wallpaper);
        windowEngine.step(withWindow);
    }

    yuki::DreamyRenderFrame baseline;
    yuki::DreamyRenderFrame softened;
    const auto compare = [&test](const auto &clearSprites, const auto &windowSprites,
                                 float opacityMultiplier, auto flash, float flashMultiplier) {
        test.check(clearSprites.size() == windowSprites.size(),
                   "foreground softening preserves the particle count");
        bool sawInterior = false;
        bool sawClearArea = false;
        bool sawFeather = false;
        bool sawFlash = false;
        bool matches = true;
        for (std::size_t i = 0; i < std::min(clearSprites.size(), windowSprites.size()); ++i)
        {
            const auto &clear = clearSprites[i];
            const auto &window = windowSprites[i];
            const auto [x, y] = clear.center;
            matches &= window.center == clear.center;
            if (x >= 24.0f && x <= 1256.0f && y > 60.0f && y <= 676.0f)
            {
                sawInterior = true;
                sawFlash |= flash(clear) > 0.0f;
                matches &= near(window.opacity, clear.opacity * opacityMultiplier);
                matches &= near(flash(window), flash(clear) * flashMultiplier);
            }
            else if (x <= 0.0f || x >= 1280.0f || y <= 18.0f || y >= 700.0f)
            {
                sawClearArea = true;
                matches &= window.opacity == clear.opacity && flash(window) == flash(clear);
            }
            else if (clear.opacity > 0.0f &&
                     (x < 24.0f || x > 1256.0f || y < 42.0f || y > 676.0f))
            {
                sawFeather = true;
                matches &= window.opacity > clear.opacity * opacityMultiplier &&
                           window.opacity <= clear.opacity;
            }
        }
        test.check(matches && sawInterior && sawClearArea && sawFeather,
                   "foreground flakes feather smoothly and retain titlebar and wallpaper brightness");
        return sawFlash;
    };

    clearEngine.buildRenderFrame({1}, baseline);
    windowEngine.buildRenderFrame({1}, softened);
    test.check(softened.windowMasks.empty(), "softened foreground flakes remain unmasked");
    (void)compare(baseline.bokeh, softened.bokeh, 0.26f,
                  [](const auto &) { return 0.0f; }, 1.0f);
    test.check(compare(baseline.fluffs, softened.fluffs, 0.38f,
                       [](const auto &f) { return f.glintStrength; }, 0.12f),
               "the foreground fixture exercises fluff glint attenuation");
    test.check(compare(baseline.crystals, softened.crystals, 0.26f,
                       [](const auto &c) { return c.shimmerStrength; }, 0.10f),
               "the foreground fixture exercises crystal shimmer attenuation");

    // Sakura Blossom window-interior softening keeps petals subtle over active content
    // while retaining full brightness over bare wallpaper and titlebars.
    config.palette = yuki::DreamyPalette::sakuraBlossom;
    yuki::DreamySnowEngine clearSakura(888U);
    yuki::DreamySnowEngine windowSakura(888U);
    clearSakura.setConfig(config);
    windowSakura.setConfig(config);
    clearSakura.reset(wallpaper);
    windowSakura.reset(withWindow);
    for (int step = 0; step < 1800; ++step)
    {
        clearSakura.step(wallpaper);
        windowSakura.step(withWindow);
    }

    yuki::DreamyRenderFrame sakuraBase;
    yuki::DreamyRenderFrame sakuraSoft;
    clearSakura.buildRenderFrame({1}, sakuraBase);
    windowSakura.buildRenderFrame({1}, sakuraSoft);

    const auto checkSakuraLayer = [&test](const auto &clearSprites,
                                          const auto &windowSprites,
                                          auto        mulFn) {
        test.check(clearSprites.size() == windowSprites.size(),
                   "sakura foreground softening preserves particle count");
        bool sawInterior  = false;
        bool sawClearArea = false;
        bool matches      = true;
        for (std::size_t i = 0; i < std::min(clearSprites.size(), windowSprites.size()); ++i)
        {
            const auto &clear  = clearSprites[i];
            const auto &window = windowSprites[i];
            const auto [x, y]  = clear.center;
            const float mul    = mulFn(clear);
            matches &= window.center == clear.center;
            if (x >= 24.0f && x <= 1256.0f && y > 60.0f && y <= 676.0f)
            {
                sawInterior = true;
                matches &= near(window.opacity, clear.opacity * mul);
            }
            else if (x <= 0.0f || x >= 1280.0f || y <= 18.0f || y >= 700.0f)
            {
                sawClearArea = true;
                matches &= window.opacity == clear.opacity;
            }
        }
        test.check(matches && sawInterior && sawClearArea,
                   "sakura petals attenuate inside windows and stay vivid on wallpaper");
    };

    checkSakuraLayer(sakuraBase.bokeh, sakuraSoft.bokeh,
                     [](const auto &) { return 0.24f; });
    checkSakuraLayer(sakuraBase.fluffs, sakuraSoft.fluffs,
                     [](const auto &f) { return f.isStarDust ? 0.32f : 0.30f; });
    checkSakuraLayer(sakuraBase.crystals, sakuraSoft.crystals,
                     [](const auto &) { return 0.22f; });
}

void testCrossPlatformSettingsUpdaterAndRasterizer(TestContext &test)
{
    yuki::AppSettings original{};
    original.snow.palette                   = yuki::DreamyPalette::sakuraBlossom;
    original.snow.densityScale              = 1.65f;
    original.snow.fallSpeedScale            = 0.85f;
    original.snow.windStrength              = -0.40f;
    original.snow.maxPileHeightDip          = 28.0f;
    original.snow.crystalCount              = 12U;
    original.snow.accumulationEnabled       = true;
    original.snow.bottomMeltEnabled         = false;
    original.snow.pointerInteractionEnabled = true;
    original.snow.snowInFrontOfWindows      = false;
    original.pauseOnFullscreen              = false;
    original.lightTheme                     = true;
    original.paused                         = true;

    const std::string jsonText = yuki::serializeAppSettingsJson(original);
    const yuki::AppSettings roundTrip = yuki::parseAppSettingsJson(jsonText);
    test.check(roundTrip == original,
               "AppSettings JSON codec round-trips every snow and UI preference");
    test.check(yuki::parseAppSettingsJson("{}").snow.snowInFrontOfWindows,
               "settings without a foreground snow preference default to foreground");
    test.check(
        yuki::parseAppSettingsJson(
            R"({"version": 2, "palette": "y2k_dreamy", "windStrength": 0.15})")
                .snow.windStrength == 0.0f,
        "legacy v2 schema default 0.15 wind migrates cleanly to 0.0f");
    test.check(
        yuki::parseAppSettingsJson(
            R"({"version": 2, "palette": "warm_glow"})")
                .snow.palette == yuki::DreamyPalette::twilightSnowscape,
        "retired middle theme ids normalize cleanly to twilightSnowscape");
    test.check(
        yuki::parseAppSettingsJson(
            R"({"version": 3, "palette": "sakura_blossom", "windStrength": 0.15})")
                .snow.windStrength == 0.15f,
        "v3 schema preserves an explicit 0.15f user wind preference");

    struct MockHttpState
    {
        int giteeCalls  = 0;
        int githubCalls = 0;
    } httpState;

    const auto fallbackFetch = [](const char *host,
                                  const char *,
                                  void       *userData) -> yuki::HttpFetchResponse {
        auto *state = static_cast<MockHttpState *>(userData);
        if (std::string_view(host) == "gitee.com")
        {
            ++state->giteeCalls;
            return {false, 0U, {}};
        }
        ++state->githubCalls;
        return {true,
                200U,
                R"({"tag_name":"v2.5.0","name":"Yuki 2.5","body":"Cross-platform core","html_url":"https://github.com/kisaramei/Yuki/releases/tag/v2.5.0"})"};
    };

    const yuki::ReleaseUpdateResult updateRes =
        yuki::checkDualSourceReleases(fallbackFetch, &httpState, true);
    test.check(httpState.giteeCalls == 1 && httpState.githubCalls == 1 &&
                   updateRes.status == yuki::UpdateCheckStatus::updateAvailable &&
                   updateRes.sourceName == "GitHub" &&
                   updateRes.latestTag == "v2.5.0",
               "dual-source updater prioritizes Gitee and falls back cleanly to GitHub");

    yuki::DreamySandBand band{};
    band.gridWidth  = 8U;
    band.gridHeight = 6U;
    band.cells.assign(48U, 0U);
    for (std::uint32_t gx = 2U; gx <= 5U; ++gx)
    {
        band.cells[4U * band.gridWidth + gx] = 1U;
        band.cells[5U * band.gridWidth + gx] = 1U;
    }
    std::vector<std::uint32_t> pixelsBgra;
    std::vector<std::uint32_t> pixelsRgba;
    std::uint32_t              w1 = 0U;
    std::uint32_t              h1 = 0U;
    std::uint32_t              w2 = 0U;
    std::uint32_t              h2 = 0U;
    const bool okBgra = yuki::rasterizeBottomSandBand(
        band,
        yuki::DreamyPalette::twilightSnowscape,
        pixelsBgra,
        w1,
        h1,
        yuki::PixelChannelOrder::bgraPremultiplied);
    const bool okRgba = yuki::rasterizeBottomSandBand(
        band,
        yuki::DreamyPalette::twilightSnowscape,
        pixelsRgba,
        w2,
        h2,
        yuki::PixelChannelOrder::rgbaPremultiplied);
    const bool hasOpaqueSnow = std::any_of(
        pixelsBgra.begin(), pixelsBgra.end(), [](std::uint32_t px) {
            return (px >> 24U) > 0U;
        });
    test.check(okBgra && okRgba && w1 == 16U && h1 == 12U &&
                   pixelsBgra.size() == pixelsRgba.size() && hasOpaqueSnow,
               "cross-platform sand rasterizer produces non-empty BGRA and RGBA velvet snowdrifts");

    yuki::DreamyRoofPile roofPile{};
    roofPile.windowId           = {88U};
    roofPile.leftDip            = 100.0f;
    roofPile.baseYDip           = 300.0f;
    roofPile.cellDip            = 2.0f;
    roofPile.gridWidth          = 30U;
    roofPile.gridHeight         = 10U;
    roofPile.visibleSpans       = {{100.0f, 130.0f}, {130.0f, 160.0f}};
    roofPile.visibleSpanHeights = {100.0f, 4.0f};
    roofPile.cells.assign(300U, 0U);
    for (std::uint32_t gy = 3U; gy < 10U; ++gy)
    {
        for (std::uint32_t gx = 0U; gx < 30U; ++gx)
            roofPile.cells[gy * 30U + gx] = 1U;
    }
    std::vector<std::uint32_t> roofPixels;
    std::uint32_t              rw = 0U;
    std::uint32_t              rh = 0U;
    const bool okRoof = yuki::rasterizeRoofSnowPile(
        roofPile,
        yuki::DreamyPalette::twilightSnowscape,
        roofPixels,
        rw,
        rh,
        yuki::PixelChannelOrder::bgraPremultiplied);
    bool cappedAboveCeilingClean = true;
    bool uncappedSideTall        = false;
    for (std::uint32_t py = 0U; py < 16U && okRoof; ++py)
    {
        for (std::uint32_t px = 30U; px < 60U; ++px)
            cappedAboveCeilingClean &= ((roofPixels[py * rw + px] >> 24U) == 0U);
        for (std::uint32_t px = 10U; px < 25U; ++px)
            uncappedSideTall |= ((roofPixels[py * rw + px] >> 24U) > 0U);
    }
    const bool seamBaseContinuous =
        okRoof && ((roofPixels[19U * rw + 30U] >> 24U) > 0U);
    test.check(okRoof && rw == 60U && rh == 20U && cappedAboveCeilingClean &&
                   uncappedSideTall && seamBaseContinuous,
               "roof snow rasterizer clips vertical height below front windows without seam dents");

    std::vector<yuki::SnowDriftContourSpan> bottomContours;
    yuki::buildBottomSnowContours(band, bottomContours);
    test.check(!bottomContours.empty() &&
                   bottomContours.front().upperCurve.size() >= 3U &&
                   !bottomContours.front().lowerBase.empty(),
               "bottom contour builder produces smooth spline control runs");

    yuki::DreamyRoofPile fullRoof = roofPile;
    fullRoof.visibleSpans       = {{100.0f, 160.0f}};
    fullRoof.visibleSpanHeights = {};
    std::vector<yuki::SnowDriftContourSpan> exposedRoofContours;
    yuki::buildRoofSnowContours(fullRoof, exposedRoofContours);
    test.check(!exposedRoofContours.empty() &&
                   exposedRoofContours.front().upperCurve.front().x < 100.0f &&
                   exposedRoofContours.front().upperCurve.front().y > 300.5f &&
                   exposedRoofContours.front().upperCurve.back().x > 160.0f &&
                   exposedRoofContours.front().upperCurve.back().y > 300.5f,
               "exposed roof snow contour hugs window rounded corners smoothly");

    yuki::DreamyRoofPile interiorRoof = roofPile;
    interiorRoof.visibleSpans         = {{115.0f, 145.0f}};
    interiorRoof.visibleSpanHeights   = {5.0f};
    std::vector<yuki::SnowDriftContourSpan> clippedRoofContours;
    yuki::buildRoofSnowContours(interiorRoof, clippedRoofContours);
    bool withinBoundsAndHeight = !clippedRoofContours.empty();
    for (const auto &span : clippedRoofContours)
    {
        for (const auto &pt : span.upperCurve)
        {
            withinBoundsAndHeight &=
                (pt.x >= 115.0f - 0.05f && pt.x <= 145.0f + 0.05f &&
                 pt.y >= 300.0f - 5.05f);
        }
    }
    test.check(withinBoundsAndHeight,
               "interior occluded roof contour stays within horizontal span and height limit");

    yuki::DesktopSnapshot initSnap{};
    initSnap.revision             = 1U;
    initSnap.timestampNanoseconds = 1'000'000'000LL;
    initSnap.displays.push_back(
        {{1}, {1280.0f, 720.0f}, {1280.0f, 720.0f}, {1.0f, 1.0f}, false});
    initSnap.carriers.push_back(
        {{100}, {1}, {0.0f, 719.5f, 1280.0f, 720.0f}, true});

    yuki::AppRuntime runtime;
    yuki::AppSettings baseSettings{};
    runtime.initialize(0x59324B53U, baseSettings, initSnap);
    test.check(!runtime.hasUnsavedChanges(),
               "AppRuntime starts clean with matching live and baseline settings");

    runtime.beginEditSession();
    runtime.mutableLiveSettings().snow.palette = yuki::DreamyPalette::sakuraBlossom;
    runtime.mutableLiveSettings().snow.windStrength = 1.6f;
    runtime.applyLiveSettings();
    test.check(runtime.hasUnsavedChanges(),
               "AppRuntime detects dirty live preview edits");

    runtime.rollbackEditSession();
    test.check(!runtime.hasUnsavedChanges() &&
                   runtime.liveSettings().snow.palette ==
                       yuki::DreamyPalette::twilightSnowscape,
               "AppRuntime rollback restores saved baseline settings");

    yuki::WindowSceneSnapshot normalWinScene{};
    normalWinScene.health = yuki::SnapshotHealth::healthy;
    normalWinScene.displays.push_back(
        {{1}, yuki::DisplaySceneMode::normal, yuki::TaskbarSnapshotHealth::ready, {}});

    yuki::RuntimeTickInput tick1{};
    tick1.frameTimestampNanoseconds = 1'000'000'000LL;
    (void)runtime.tickFrame(tick1, initSnap, normalWinScene);

    initSnap.revision             = 2U;
    initSnap.timestampNanoseconds = 1'016'666'667LL;
    yuki::RuntimeTickInput tick2{};
    tick2.frameTimestampNanoseconds = 1'016'666'667LL;
    const yuki::RuntimeTickOutcome out2 =
        runtime.tickFrame(tick2, initSnap, normalWinScene);
    test.check(out2.stepsExecuted == 1U && !out2.simulationSuspended &&
                   runtime.recommendedFrameIntervalMs(
                       normalWinScene, false, false, true) == 16U,
               "AppRuntime executes 60Hz fixed step and recommends 16ms active cadence");

    yuki::RuntimeTickInput lockedTick = tick2;
    lockedTick.frameTimestampNanoseconds += 16'666'667LL;
    lockedTick.sessionLocked = true;
    const yuki::RuntimeTickOutcome lockedOut =
        runtime.tickFrame(lockedTick, initSnap, normalWinScene);
    test.check(lockedOut.simulationSuspended && lockedOut.idleCadence &&
                   runtime.recommendedFrameIntervalMs(
                       normalWinScene, true, false, true) == 500U,
               "AppRuntime suspends simulation and recommends 500ms idle cadence on lock");

    yuki::ConsolePresenter presenter;
    yuki::DreamySnowConfig sliderCfg{};
    test.check(yuki::ConsolePresenter::formatSliderValueUtf8(
                   sliderCfg, yuki::ConsoleSliderKind::windStrength) == "无风",
               "zero wind formats as 无风");
    sliderCfg.windStrength = 0.1f;
    test.check(yuki::ConsolePresenter::formatSliderValueUtf8(
                   sliderCfg, yuki::ConsoleSliderKind::windStrength) == "右 0.1",
               "positive light wind formats with 右 prefix");
    sliderCfg.windStrength = 2.0f;
    test.check(yuki::ConsolePresenter::formatSliderValueUtf8(
                   sliderCfg, yuki::ConsoleSliderKind::windStrength) == "右 2.0",
               "max positive wind formats as 右 2.0");
    sliderCfg.windStrength = -0.1f;
    test.check(yuki::ConsolePresenter::formatSliderValueUtf8(
                   sliderCfg, yuki::ConsoleSliderKind::windStrength) == "左 0.1",
               "negative light wind formats with 左 prefix");
    sliderCfg.windStrength = -2.0f;
    test.check(yuki::ConsolePresenter::formatSliderValueUtf8(
                   sliderCfg, yuki::ConsoleSliderKind::windStrength) == "左 2.0",
               "max negative wind formats as 左 2.0");
    (void)presenter.applyNormalizedSlider(
        sliderCfg, yuki::ConsoleSliderKind::windStrength, 0.5f);
    test.check(sliderCfg.windStrength == 0.0f,
               "centered wind slider snaps cleanly to 0.0f");
    const yuki::CharacterReaction windReact =
        presenter.applyNormalizedSlider(
            sliderCfg, yuki::ConsoleSliderKind::windStrength, 0.95f);
    test.check(sliderCfg.windStrength >= 1.5f && windReact.hasMessage &&
                   windReact.expression == yuki::CharacterExpression::surprised &&
                   presenter.currentExpression() == windReact.expression,
               "ConsolePresenter triggers high-wind reaction when wind slider crosses threshold");

    const auto checkSliderReaction = [&](yuki::ConsoleSliderKind slider, float position,
                                         yuki::CharacterExpression expression) {
        const auto reaction = presenter.applyNormalizedSlider(sliderCfg, slider, position);
        test.check(reaction.hasMessage && reaction.expression == expression &&
                       presenter.currentExpression() == expression &&
                       !reaction.bounce && reaction.durationMs == 3000ULL &&
                       !presenter.applyNormalizedSlider(sliderCfg, slider, position).hasMessage,
                   "slider threshold reacts once and updates the portrait");
    };
    sliderCfg.maxPileHeightDip = 47.0f;
    sliderCfg.crystalCount = 1U;
    checkSliderReaction(yuki::ConsoleSliderKind::pileHeight, 40.0f / 48.0f,
                        yuki::CharacterExpression::smug);
    checkSliderReaction(yuki::ConsoleSliderKind::crystalCount, 0.0f,
                        yuki::CharacterExpression::focused);

    using Event = yuki::CharacterTriggerEvent;
    using Expression = yuki::CharacterExpression;
    const auto checkToggleReaction = [&](Event event, bool yuki::DreamySnowConfig::*field,
                                         Expression enabled, Expression disabled) {
        auto settings = baseSettings;
        settings.snow.*field = true;
        const auto on = presenter.reactToEvent(event, settings);
        settings.snow.*field = false;
        const auto off = presenter.reactToEvent(event, settings);
        test.check(on.hasMessage && off.hasMessage && !on.textUtf8.empty() &&
                       on.textUtf8 != off.textUtf8 && on.expression == enabled &&
                       off.expression == disabled && presenter.currentExpression() == disabled,
                   "console toggle reacts to both enabled and disabled settings");
    };
    checkToggleReaction(Event::pointerInteractionToggled,
                        &yuki::DreamySnowConfig::pointerInteractionEnabled,
                        Expression::happy, Expression::calm);
    checkToggleReaction(Event::accumulationToggled,
                        &yuki::DreamySnowConfig::accumulationEnabled,
                        Expression::happy, Expression::smug);
    checkToggleReaction(Event::bottomMeltToggled, &yuki::DreamySnowConfig::bottomMeltEnabled,
                        Expression::calm, Expression::focused);

    const yuki::CharacterReaction poke1 = presenter.reactToEvent(
        yuki::CharacterTriggerEvent::peekTapped, baseSettings);
    const yuki::CharacterReaction poke2 = presenter.reactToEvent(
        yuki::CharacterTriggerEvent::peekTapped, baseSettings);
    test.check(poke1.hasMessage && poke2.hasMessage &&
                   poke1.textUtf8 != poke2.textUtf8,
               "ConsolePresenter cycles character dialogue and expressions on peek taps");

    // Backdrop mode defaults, normalization, truth table, JSON codec, runtime propagation, and reaction.
    test.check(yuki::DreamySnowConfig{}.backdropMode ==
                   yuki::DreamyBackdropMode::autoDetect,
               "DreamySnowConfig defaults to autoDetect backdrop mode");
    yuki::DreamySnowConfig invalidBackdropCfg{};
    invalidBackdropCfg.backdropMode = static_cast<yuki::DreamyBackdropMode>(99);
    test.check(yuki::normalizeDreamySnowConfig(invalidBackdropCfg).backdropMode ==
                   yuki::DreamyBackdropMode::autoDetect,
               "normalizeDreamySnowConfig resets invalid backdropMode to autoDetect");

    test.check(!yuki::resolveLightBackdrop(yuki::DreamyBackdropMode::autoDetect, false) &&
                   yuki::resolveLightBackdrop(yuki::DreamyBackdropMode::autoDetect, true) &&
                   !yuki::resolveLightBackdrop(yuki::DreamyBackdropMode::darkBackdrop, false) &&
                   !yuki::resolveLightBackdrop(yuki::DreamyBackdropMode::darkBackdrop, true) &&
                   yuki::resolveLightBackdrop(yuki::DreamyBackdropMode::lightBackdrop, false) &&
                   yuki::resolveLightBackdrop(yuki::DreamyBackdropMode::lightBackdrop, true),
               "resolveLightBackdrop matches all 6 mode/detection combinations");

    for (const yuki::DreamyBackdropMode mode :
         {yuki::DreamyBackdropMode::autoDetect,
          yuki::DreamyBackdropMode::darkBackdrop,
          yuki::DreamyBackdropMode::lightBackdrop})
    {
        yuki::AppSettings bs{};
        bs.snow.backdropMode = mode;
        const std::string json = yuki::serializeAppSettingsJson(bs);
        const yuki::AppSettings parsed = yuki::parseAppSettingsJson(json);
        test.check(parsed.snow.backdropMode == mode,
                   "AppSettings JSON round-trips backdropMode");
    }
    const yuki::AppSettings legacyV3 =
        yuki::parseAppSettingsJson("{\"version\": 3, \"palette\": \"twilight_snowscape\"}");
    test.check(legacyV3.snow.backdropMode == yuki::DreamyBackdropMode::autoDetect,
               "omitted backdropMode in legacy v3 JSON defaults to autoDetect");

    yuki::DreamyRenderFrame rtFrame{};
    runtime.setDetectedLightBackdrop(true);
    runtime.mutableLiveSettings().snow.backdropMode = yuki::DreamyBackdropMode::autoDetect;
    runtime.buildRenderFrame({1}, rtFrame);
    test.check(rtFrame.useLightBackdropContrast,
               "AppRuntime propagates detected light backdrop in autoDetect mode");
    runtime.mutableLiveSettings().snow.backdropMode = yuki::DreamyBackdropMode::darkBackdrop;
    runtime.buildRenderFrame({1}, rtFrame);
    test.check(!rtFrame.useLightBackdropContrast,
               "AppRuntime darkBackdrop overrides detected light wallpaper");
    runtime.setDetectedLightBackdrop(false);
    runtime.mutableLiveSettings().snow.backdropMode = yuki::DreamyBackdropMode::lightBackdrop;
    runtime.buildRenderFrame({1}, rtFrame);
    test.check(rtFrame.useLightBackdropContrast,
               "AppRuntime lightBackdrop overrides detected dark wallpaper");

    yuki::AppSettings bmSettings = baseSettings;
    bmSettings.snow.backdropMode = yuki::DreamyBackdropMode::lightBackdrop;
    const auto bmLight = presenter.reactToEvent(
        yuki::CharacterTriggerEvent::backdropModeChanged, bmSettings);
    bmSettings.snow.backdropMode = yuki::DreamyBackdropMode::darkBackdrop;
    const auto bmDark = presenter.reactToEvent(
        yuki::CharacterTriggerEvent::backdropModeChanged, bmSettings);
    bmSettings.snow.backdropMode = yuki::DreamyBackdropMode::autoDetect;
    const auto bmAuto = presenter.reactToEvent(
        yuki::CharacterTriggerEvent::backdropModeChanged, bmSettings);
    test.check(bmLight.hasMessage && bmDark.hasMessage && bmAuto.hasMessage &&
                   bmLight.textUtf8 != bmDark.textUtf8 &&
                   bmDark.textUtf8 != bmAuto.textUtf8,
               "ConsolePresenter reacts distinctly to all 3 backdropModeChanged states");
}
}  // namespace

int main()
{
    TestContext test;
    testGeometryAndDreamyConfig(test);
    testDeterministicRng(test);
    testFixedStepScheduler(test);
    testPointerHistory(test);
    testWindowSceneIntervals(test);
    testWindowSceneOcclusion(test);
    testWindowSceneDisplaysAndModes(test);
    testForegroundAndBackgroundSnow(test);
    testForegroundSnowSoftening(test);
    testCrossPlatformSettingsUpdaterAndRasterizer(test);
    return test.finish();
}
