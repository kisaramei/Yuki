#include "yuki/scene/SceneTracker.h"

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <string_view>
#include <vector>

namespace
{
int g_checks = 0;
int g_failures = 0;

void Expect(bool condition, std::string_view description)
{
    ++g_checks;
    if (!condition)
    {
        ++g_failures;
        std::cerr << "FAIL: " << description << '\n';
    }
}

[[nodiscard]] const yuki::WindowStateSnapshot *FindWindow(
    const yuki::TrackedScene &scene,
    std::uint64_t id)
{
    const auto found = std::find_if(
        scene.windowStates.begin(),
        scene.windowStates.end(),
        [id](const yuki::WindowStateSnapshot &state) {
            return state.id.value == id;
        });
    return found == scene.windowStates.end() ? nullptr : &*found;
}

[[nodiscard]] const yuki::WindowSnowSupportSnapshot *FindSupport(
    const yuki::TrackedScene &scene,
    std::uint64_t windowId,
    std::uint64_t displayId)
{
    const auto found = std::find_if(
        scene.windowSnowSupports.begin(),
        scene.windowSnowSupports.end(),
        [windowId, displayId](
            const yuki::WindowSnowSupportSnapshot &support) {
            return support.windowId.value == windowId &&
                support.displayId.value == displayId;
        });
    return found == scene.windowSnowSupports.end() ? nullptr : &*found;
}

[[nodiscard]] yuki::DesktopSnapshot Snapshot(
    std::int64_t timestamp,
    bool valid,
    std::vector<yuki::WindowStateSnapshot> states,
    std::vector<yuki::WindowSnowSupportSnapshot> supports = {})
{
    yuki::DesktopSnapshot snapshot;
    snapshot.timestampNanoseconds = timestamp;
    snapshot.windowObservationValid = valid;
    snapshot.windowStates = std::move(states);
    snapshot.windowSnowSupports = std::move(supports);
    snapshot.displays = {
        {{1}, {100.0f, 100.0f}, {100.0f, 100.0f}},
        {{2}, {100.0f, 100.0f}, {100.0f, 100.0f}}};
    return snapshot;
}

void TestPresenceAndFailureSemantics()
{
    yuki::SceneTracker tracker;
    auto scene = tracker.reconcile(Snapshot(
        1,
        true,
        {{{1}, yuki::WindowPresence::active}}));
    Expect(scene.windowObservationValid && scene.windowStates.size() == 1 &&
               FindWindow(scene, 1)->presence == yuki::WindowPresence::active,
           "valid active observation enters tracked window state");

    scene = tracker.reconcile(Snapshot(
        2,
        true,
        {{{1}, yuki::WindowPresence::workspaceHidden}}));
    Expect(scene.windowStates.size() == 1 &&
               FindWindow(scene, 1)->presence ==
                   yuki::WindowPresence::workspaceHidden,
           "workspace transition keeps identity without retirement");

    scene = tracker.reconcile(Snapshot(3, false, {}));
    Expect(!scene.windowObservationValid && scene.windowStates.size() == 1 &&
               FindWindow(scene, 1)->presence ==
                   yuki::WindowPresence::workspaceHidden,
           "failed atomic observation retains last identity state");

    scene = tracker.reconcile(Snapshot(4, true, {}));
    Expect(scene.windowObservationValid && scene.windowStates.size() == 1 &&
               FindWindow(scene, 1)->presence == yuki::WindowPresence::retired,
           "successful absence creates a bounded retirement tombstone");

    scene = tracker.reconcile(Snapshot(
        5,
        true,
        {{{2}, yuki::WindowPresence::active}}));
    Expect(scene.windowStates.size() == 2 &&
               FindWindow(scene, 1)->presence == yuki::WindowPresence::retired &&
               FindWindow(scene, 2)->presence == yuki::WindowPresence::active,
           "new identity and retired predecessor remain distinguishable");

    scene = tracker.reconcile(Snapshot(5'000'000'005LL, true,
                                       {{{2}, yuki::WindowPresence::active}}));
    Expect(scene.windowStates.size() == 1 && FindWindow(scene, 1) == nullptr,
           "retirement tombstone expires after the bounded lifetime");
}

void TestNormalizationResetAndCapacity()
{
    yuki::SceneTracker tracker;
    auto scene = tracker.reconcile(Snapshot(
        10,
        true,
        {{{7}, yuki::WindowPresence::active},
         {{7}, yuki::WindowPresence::workspaceHidden},
         {{0}, yuki::WindowPresence::active},
         {{8}, yuki::WindowPresence::retired}}));
    Expect(scene.windowStates.size() == 1 &&
               FindWindow(scene, 7)->presence ==
                   yuki::WindowPresence::workspaceHidden,
           "normalization rejects invalid/retired input and hidden wins duplicates");

    tracker.reset();
    scene = tracker.reconcile(Snapshot(11, false, {}));
    Expect(scene.windowStates.empty(),
           "explicit tracker reset clears window history and tombstones");

    std::vector<yuki::WindowStateSnapshot> first;
    first.reserve(4096);
    for (std::uint64_t id = 1; id <= 4096; ++id)
        first.push_back({{id}, yuki::WindowPresence::active});
    scene = tracker.reconcile(Snapshot(20, true, first));
    Expect(scene.windowObservationValid && scene.windowStates.size() == 4096,
           "window history accepts its exact hard capacity");
    scene = tracker.reconcile(Snapshot(21, true, {}));
    Expect(scene.windowStates.size() == 4096 &&
               std::all_of(scene.windowStates.begin(),
                           scene.windowStates.end(),
                           [](const auto &state) {
                               return state.presence ==
                                   yuki::WindowPresence::retired;
                           }),
           "capacity-sized disappearance creates only bounded tombstones");

    std::vector<yuki::WindowStateSnapshot> tooMany;
    tooMany.reserve(4097);
    for (std::uint64_t id = 10'000; id < 14'097; ++id)
        tooMany.push_back({{id}, yuki::WindowPresence::active});
    scene = tracker.reconcile(Snapshot(22, true, std::move(tooMany)));
    Expect(!scene.windowObservationValid && scene.windowStates.size() == 4096,
           "over-capacity observation is rejected without partial identity publication");
}

void TestDeterministicReplay()
{
    const std::vector<yuki::DesktopSnapshot> snapshots{
        Snapshot(100, true, {{{3}, yuki::WindowPresence::active}}),
        Snapshot(200, true,
                 {{{3}, yuki::WindowPresence::workspaceHidden},
                  {{4}, yuki::WindowPresence::active}}),
        Snapshot(300, false, {}),
        Snapshot(400, true, {{{4}, yuki::WindowPresence::active}}),
    };
    yuki::SceneTracker lhs;
    yuki::SceneTracker rhs;
    for (const auto &snapshot : snapshots)
    {
        const auto left = lhs.reconcile(snapshot);
        const auto right = rhs.reconcile(snapshot);
        Expect(left.windowObservationValid == right.windowObservationValid &&
                   left.windowStates == right.windowStates,
               "window identity diff replay is deterministic");
    }
}

void TestPerDisplaySnowSupportFacts()
{
    using State = yuki::WindowSnowSupportState;

    yuki::SceneTracker tracker;
    auto scene = tracker.reconcile(Snapshot(
        1,
        true,
        {{{20}, yuki::WindowPresence::active}},
        {{{20}, {2}, State::eligibleVisible},
         {{20}, {1}, State::eligibleOccluded}}));
    Expect(scene.windowObservationValid &&
               scene.windowSnowSupports.size() == 2U &&
               FindSupport(scene, 20, 1) != nullptr &&
               FindSupport(scene, 20, 1)->state ==
                   State::eligibleOccluded &&
               FindSupport(scene, 20, 2) != nullptr &&
               FindSupport(scene, 20, 2)->state ==
                   State::eligibleVisible,
           "exact window/display snow facts are normalized and propagated atomically");

    scene = tracker.reconcile(Snapshot(
        2,
        true,
        {{{20}, yuki::WindowPresence::workspaceHidden}}));
    Expect(scene.windowObservationValid &&
               scene.windowSnowSupports.size() == 2U &&
               FindSupport(scene, 20, 1)->state ==
                   State::eligibleSuppressed &&
               FindSupport(scene, 20, 2)->state ==
                   State::eligibleSuppressed,
           "workspace-hidden owner retains exact eligible pairs as explicit suppression");

    scene = tracker.reconcile(Snapshot(
        3,
        true,
        {{{20}, yuki::WindowPresence::active}},
        {{{20}, {1}, State::eligibleVisible},
         {{20}, {2}, State::eligibleVisible}}));
    Expect(scene.windowObservationValid &&
               FindSupport(scene, 20, 1)->state == State::eligibleVisible,
           "a visible observation replaces workspace suppression with current facts");

    scene = tracker.reconcile(Snapshot(4, false, {}));
    Expect(!scene.windowObservationValid &&
               FindWindow(scene, 20) != nullptr &&
               scene.windowSnowSupports.size() == 2U &&
               FindSupport(scene, 20, 1)->state ==
                   State::eligibleSuppressed &&
               FindSupport(scene, 20, 2)->state ==
                   State::eligibleSuppressed,
           "failed atomic observation turns last-known eligible pairs into explicit dormant support");

    scene = tracker.reconcile(Snapshot(
        5,
        true,
        {{{20}, yuki::WindowPresence::active}},
        {{{20}, {1}, State::eligibleOccluded},
         {{20}, {1}, State::ineligible}}));
    Expect(!scene.windowObservationValid &&
               FindSupport(scene, 20, 1) != nullptr &&
               FindSupport(scene, 20, 1)->state ==
                   State::eligibleSuppressed,
           "duplicate conflicting pairs reject the whole observation and never select the first dormancy record");

    scene = tracker.reconcile(Snapshot(
        6,
        true,
        {{{20}, yuki::WindowPresence::active}},
        {{{20}, {1}, State::ineligible}}));
    Expect(scene.windowObservationValid &&
               scene.windowSnowSupports.size() == 1U &&
               FindSupport(scene, 20, 1)->state == State::ineligible &&
               FindSupport(scene, 20, 2) == nullptr,
           "valid ineligibility replaces LKG and missing display pairs are not manufactured");

    scene = tracker.reconcile(Snapshot(7, false, {}));
    Expect(!scene.windowObservationValid &&
               scene.windowSnowSupports.size() == 1U &&
               FindSupport(scene, 20, 1)->state == State::ineligible,
           "failed capture preserves prior ineligibility instead of converting it into dormant suppression");

    scene = tracker.reconcile(Snapshot(
        8,
        true,
        {{{20}, yuki::WindowPresence::active}}));
    Expect(scene.windowObservationValid &&
               scene.windowSnowSupports.empty(),
           "valid active observation with no exact pair clears off-display support");

    scene = tracker.reconcile(Snapshot(
        9,
        true,
        {{{20}, yuki::WindowPresence::active}},
        {{{20}, {3}, State::eligibleOccluded}}));
    Expect(!scene.windowObservationValid &&
               scene.windowSnowSupports.empty(),
           "support for an unobserved display fails atomically without inventing dormancy");

    yuki::SceneTracker removedDisplayTracker;
    removedDisplayTracker.reconcile(Snapshot(
        10,
        true,
        {{{30}, yuki::WindowPresence::active}},
        {{{30}, {1}, State::eligibleVisible},
         {{30}, {2}, State::eligibleVisible}}));
    auto hiddenAfterDisplayRemoval = Snapshot(
        11,
        true,
        {{{30}, yuki::WindowPresence::workspaceHidden}});
    hiddenAfterDisplayRemoval.displays.erase(
        hiddenAfterDisplayRemoval.displays.begin() + 1);
    const auto hiddenScene =
        removedDisplayTracker.reconcile(hiddenAfterDisplayRemoval);
    Expect(hiddenScene.windowObservationValid &&
               hiddenScene.windowSnowSupports.size() == 1U &&
               FindSupport(hiddenScene, 30, 1) != nullptr &&
               FindSupport(hiddenScene, 30, 2) == nullptr,
           "workspace-hidden carry-forward drops support pairs for displays removed from the current topology");

    tracker.reset();
    scene = tracker.reconcile(Snapshot(12, false, {}));
    Expect(scene.windowStates.empty() && scene.windowSnowSupports.empty(),
           "tracker reset clears exact snow-support LKG with identity history");
}

void TestMotionAndPhysicalGeometry()
{
    using State = yuki::WindowSnowSupportState;
    yuki::SceneTracker tracker;
    const yuki::WindowSnowSupportSnapshot stationary{
        {80}, {1}, State::eligibleVisible, false, {10.0f, 90.0f}, 30.0f};
    auto input = Snapshot(1, true,
                          {{{80}, yuki::WindowPresence::active}}, {stationary});
    input.carriers.push_back(
        {{8}, {1}, {10.0f, 30.0f, 40.0f, 30.001f}, true,
         {80}, {10.0f, 90.0f}, 1.0f});
    auto scene = tracker.reconcile(input);
    Expect(FindSupport(scene, 80, 1) != nullptr &&
               *FindSupport(scene, 80, 1) == stationary &&
               scene.carriers.front().physicalHorizontal ==
                   yuki::Range{10.0f, 90.0f} &&
               scene.carriers.front().visibleHeightLimit == 1.0f,
           "tracker preserves physical support extent and per-span clipping height");
    scene = tracker.reconcile(Snapshot(2, false, {}));
    const auto failedStationary = FindSupport(scene, 80, 1);
    Expect(failedStationary != nullptr && !failedStationary->motionActive &&
               failedStationary->state == State::eligibleSuppressed &&
               failedStationary->physicalHorizontal == stationary.physicalHorizontal,
           "failed geometry capture preserves shape without inventing motion");
    auto moving = stationary;
    moving.state = State::ineligible;
    moving.motionActive = true;
    scene = tracker.reconcile(Snapshot(3, true,
        {{{80}, yuki::WindowPresence::active}}, {moving}));
    Expect(FindSupport(scene, 80, 1) != nullptr &&
               *FindSupport(scene, 80, 1) == moving,
           "explicit motion is propagated as ineligible rather than dormant");
    scene = tracker.reconcile(Snapshot(4, false, {}));
    Expect(FindSupport(scene, 80, 1) != nullptr &&
               *FindSupport(scene, 80, 1) == moving,
           "failed capture does not invent motion completion");
    auto contradictory = stationary;
    contradictory.motionActive = true;
    scene = tracker.reconcile(Snapshot(5, true,
        {{{80}, yuki::WindowPresence::active}}, {contradictory}));
    Expect(!scene.windowObservationValid &&
               *FindSupport(scene, 80, 1) == moving,
           "a moving yet eligible support is rejected atomically");
    scene = tracker.reconcile(Snapshot(6, true,
        {{{80}, yuki::WindowPresence::active}}, {stationary}));
    Expect(scene.windowObservationValid &&
               *FindSupport(scene, 80, 1) == stationary,
           "confirmed stationary support resumes after native settling");
    const yuki::WindowSnowSupportSnapshot legacy{{1}, {1}, State::eligibleVisible};
    Expect(legacy == legacy,
           "unspecified legacy physical geometry retains reflexive equality");
}
}  // namespace

int main()
{
    TestPresenceAndFailureSemantics();
    TestNormalizationResetAndCapacity();
    TestDeterministicReplay();
    TestPerDisplaySnowSupportFacts();
    TestMotionAndPhysicalGeometry();
    if (g_failures != 0)
    {
        std::cerr << "FAILED: " << g_failures << " of " << g_checks
                  << " scene tracker window checks\n";
        return 1;
    }
    std::cout << "PASS: " << g_checks
              << " scene tracker window checks\n";
    return 0;
}
