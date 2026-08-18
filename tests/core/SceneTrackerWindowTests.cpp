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

[[nodiscard]] yuki::DesktopSnapshot Snapshot(
    std::int64_t timestamp,
    bool valid,
    std::vector<yuki::WindowStateSnapshot> states)
{
    yuki::DesktopSnapshot snapshot;
    snapshot.timestampNanoseconds = timestamp;
    snapshot.windowObservationValid = valid;
    snapshot.windowStates = std::move(states);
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
}  // namespace

int main()
{
    TestPresenceAndFailureSemantics();
    TestNormalizationResetAndCapacity();
    TestDeterministicReplay();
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
