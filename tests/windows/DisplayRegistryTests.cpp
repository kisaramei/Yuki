#include "DisplayRegistry.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <string_view>
#include <vector>

namespace
{
class TestContext
{
  public:
    void check(bool condition, std::string_view description)
    {
        ++checks_;
        if (!condition)
        {
            ++failures_;
            std::cerr << "FAIL: " << description << '\n';
        }
    }

    [[nodiscard]] int finish() const
    {
        if (failures_ != 0)
        {
            std::cerr << "FAILED: " << failures_ << " of " << checks_
                      << " Windows display checks\n";
            return 1;
        }
        std::cout << "PASS: " << checks_ << " Windows display checks\n";
        return 0;
    }

  private:
    int checks_   = 0;
    int failures_ = 0;
};

[[nodiscard]] bool NearlyEqual(yuki::SceneUnit lhs,
                               yuki::SceneUnit rhs,
                               yuki::SceneUnit tolerance = 0.001f)
{
    return std::fabs(lhs - rhs) <= tolerance;
}

[[nodiscard]] bool NearlyEqual(yuki::Vec2 lhs, yuki::Vec2 rhs)
{
    return NearlyEqual(lhs.x, rhs.x) && NearlyEqual(lhs.y, rhs.y);
}

[[nodiscard]] bool NearlyEqual(yuki::Rect lhs, yuki::Rect rhs)
{
    return NearlyEqual(lhs.left, rhs.left) &&
           NearlyEqual(lhs.top, rhs.top) &&
           NearlyEqual(lhs.right, rhs.right) &&
           NearlyEqual(lhs.bottom, rhs.bottom);
}

[[nodiscard]] yuki::windows::NativeDisplayRecord MakeDisplay(
    std::wstring key,
    RECT         monitorRect,
    UINT         dpi,
    bool         primary = false)
{
    const yuki::SceneUnit scale = static_cast<yuki::SceneUnit>(dpi) / 96.0f;
    yuki::windows::NativeDisplayRecord display;
    display.monitorRect = monitorRect;
    display.workRect    = monitorRect;
    display.dpi         = dpi;
    display.scale       = scale;
    display.logicalSize = {
        static_cast<yuki::SceneUnit>(monitorRect.right - monitorRect.left) /
            scale,
        static_cast<yuki::SceneUnit>(monitorRect.bottom - monitorRect.top) /
            scale};
    display.primary    = primary;
    display.deviceName = key;
    display.stableKey  = std::move(key);
    return display;
}

void TestCoordinatesAndHalfOpenOwnership(TestContext &test)
{
    auto primary = MakeDisplay(L"primary", {0, 0, 2560, 1440}, 120, true);
    primary.id   = yuki::DisplayId{11};
    auto right = MakeDisplay(L"right", {2560, -185, 3640, 1735}, 144);
    right.id   = yuki::DisplayId{12};

    test.check(NearlyEqual(yuki::windows::DesktopPointToLocal(
                               right, POINT{2560, -185}),
                           {0.0f, 0.0f}),
               "negative-Y display origin maps to local zero");
    test.check(NearlyEqual(yuki::windows::DesktopPointToLocal(
                               right, POINT{3640, 1735}),
                           {720.0f, 1280.0f}),
               "mixed-DPI bottom-right projects to logical extent");
    const POINT fractionalDpiPixel{2711, -17};
    const auto local = yuki::windows::DesktopPointToLocal(
        right, fractionalDpiPixel);
    test.check(NearlyEqual(yuki::windows::LocalPointToDesktop(right, local),
                           {static_cast<yuki::SceneUnit>(fractionalDpiPixel.x),
                            static_cast<yuki::SceneUnit>(fractionalDpiPixel.y)}),
               "physical pixels round-trip exactly through display-local DIP");
    const auto snapshot = yuki::windows::ToDisplaySnapshot(right);
    test.check(snapshot.id == right.id &&
                   snapshot.logicalSize == right.logicalSize &&
                   snapshot.pixelSize == yuki::Size{1080.0f, 1920.0f} &&
                   snapshot.devicePixelsPerLogicalUnit ==
                       yuki::Vec2{1.5f, 1.5f},
               "native record exports a platform-neutral display snapshot");

    const std::vector displays{primary, right};
    const auto primarySide = yuki::windows::LocateDesktopPoint(
        displays, POINT{2559, 0});
    const auto rightSide = yuki::windows::LocateDesktopPoint(
        displays, POINT{2560, 0});
    test.check(primarySide && primarySide->displayId == primary.id,
               "pixel before seam belongs to primary display");
    test.check(rightSide && rightSide->displayId == right.id,
               "half-open seam pixel belongs only to right display");
    test.check(!yuki::windows::LocateDesktopPoint(displays, POINT{3640, 0}),
               "right edge is excluded from display ownership");
    test.check(!yuki::windows::LocateDesktopPoint(displays, POINT{2560, -186}),
               "physical desktop gap has no display owner");

    const auto clipped = yuki::windows::ClipDesktopRectToLocal(
        right, RECT{2500, -300, 2700, 0});
    test.check(clipped && NearlyEqual(*clipped,
                                     {0.0f,
                                      0.0f,
                                      140.0f / 1.5f,
                                      185.0f / 1.5f}),
               "desktop rectangle clips before local-DIP projection");

    auto left = MakeDisplay(L"left", {-1920, 100, 0, 1180}, 96);
    left.id   = yuki::DisplayId{13};
    test.check(NearlyEqual(yuki::windows::DesktopPointToLocal(
                               left, POINT{-1920, 100}),
                           {0.0f, 0.0f}),
               "negative-X display origin maps to local zero");

    auto portrait = MakeDisplay(L"portrait", {-1200, -1920, 0, 0}, 144);
    portrait.id = yuki::DisplayId{14};
    const auto portraitSnapshot = yuki::windows::ToDisplaySnapshot(portrait);
    test.check(portraitSnapshot.pixelSize == yuki::Size{1200.0f, 1920.0f} &&
                   NearlyEqual(portraitSnapshot.logicalSize.width, 800.0f) &&
                   NearlyEqual(portraitSnapshot.logicalSize.height, 1280.0f),
               "portrait rotation exports oriented pixel and DIP dimensions");
}

void TestDedupAndTopologyDiff(TestContext &test)
{
    yuki::windows::DisplayRegistry registry;
    auto primary = MakeDisplay(L"source-a", {0, 0, 1920, 1080}, 96, true);
    auto clone   = MakeDisplay(L"source-a-clone", {0, 0, 1920, 1080}, 96);
    auto right   = MakeDisplay(L"source-b", {1920, 0, 3200, 1024}, 120);

    const auto initial = registry.reconcile({clone, primary, right});
    test.check(registry.records().size() == 2,
               "identical logical desktop rectangles are deduplicated");
    test.check(initial.added.size() == 2 && initial.updated.empty() &&
                   initial.removed.empty(),
               "first topology reports two logical additions");
    test.check(registry.records().front().primary,
               "primary representative wins duplicate logical target");

    const auto primaryId = std::find_if(
        registry.records().begin(), registry.records().end(), [](const auto &d) {
            return d.stableKey == L"SOURCE-A";
        })->id;
    const auto rightId = std::find_if(
        registry.records().begin(), registry.records().end(), [](const auto &d) {
            return d.stableKey == L"SOURCE-B";
        })->id;

    right.monitorRect = {1920, -200, 3200, 824};
    right.workRect    = right.monitorRect;
    const auto changed = registry.reconcile({right, primary});
    test.check(changed.added.empty() && changed.updated.size() == 1 &&
                   changed.removed.empty(),
               "geometry change reports one stable-ID update");
    test.check(changed.updated.front().id == rightId,
               "updated display retains its session ID");

    const auto removed = registry.reconcile({right});
    test.check(removed.removed.size() == 1 &&
                   removed.removed.front().id == primaryId,
               "missing target reports one removal");

    const auto readded = registry.reconcile({primary, right});
    test.check(readded.added.size() == 1 &&
                   readded.added.front().id == primaryId,
               "reappearing stable source recovers its session ID");
    test.check(registry.reconcile({primary, right}).empty(),
               "identical topology produces an empty diff");

    // Exercise repeated display arrival/removal and geometry changes without
    // depending on mutable machine topology. Stable source keys must retain
    // their session IDs throughout the whole churn sequence.
    for (int iteration = 0; iteration < 100; ++iteration)
    {
        auto transient = MakeDisplay(L"hotplug-source",
                                     {3200,
                                      -iteration,
                                      4480,
                                      1024 - iteration},
                                     iteration % 2 == 0 ? 96U : 144U);
        const auto arrival = registry.reconcile({primary, right, transient});
        test.check(arrival.added.size() == 1,
                   "synthetic hot-plug arrival reports one addition");
        const yuki::DisplayId transientId = arrival.added.front().id;

        const auto departure = registry.reconcile({primary, right});
        test.check(departure.removed.size() == 1 &&
                       departure.removed.front().id == transientId,
                   "synthetic hot-plug departure preserves the removed ID");
    }
}

void TestNativeEnumerationCommitIsAtomic(TestContext &test)
{
    yuki::windows::DisplayRegistry registry;
    auto primary = MakeDisplay(L"last-known-good", {0, 0, 1920, 1080}, 120,
                               true);
    const auto initial = registry.reconcile({primary});
    const yuki::DisplayId stableId = initial.added.front().id;

    yuki::windows::DisplayTopologyDiff diff;
    yuki::windows::DisplayEnumerationResult failed;
    failed.error = ERROR_GEN_FAILURE;
    const auto failedResult =
        registry.applyEnumerationResult(std::move(failed), diff);
    test.check(!failedResult.succeeded && diff.empty() &&
                   registry.records().size() == 1 &&
                   registry.records().front().id == stableId,
               "failed native enumeration preserves last-known-good topology");

    yuki::windows::DisplayEnumerationResult empty;
    empty.succeeded = true;
    const auto emptyResult =
        registry.applyEnumerationResult(std::move(empty), diff);
    test.check(!emptyResult.succeeded &&
                   emptyResult.error == ERROR_INVALID_DATA && diff.empty() &&
                   registry.records().size() == 1 &&
                   registry.records().front().id == stableId,
               "successful-but-empty native enumeration cannot clear topology");

    auto invalid = primary;
    invalid.monitorRect.right = invalid.monitorRect.left;
    yuki::windows::DisplayEnumerationResult allInvalid;
    allInvalid.succeeded = true;
    allInvalid.records.push_back(invalid);
    const auto invalidResult =
        registry.applyEnumerationResult(std::move(allInvalid), diff);
    test.check(!invalidResult.succeeded &&
                   invalidResult.error == ERROR_INVALID_DATA && diff.empty() &&
                   registry.records().size() == 1 &&
                   registry.records().front().id == stableId,
               "entirely invalid native enumeration cannot clear topology");

    const auto syntheticUnplugAll = registry.reconcile({});
    test.check(syntheticUnplugAll.removed.size() == 1 &&
                   syntheticUnplugAll.removed.front().id == stableId &&
                   registry.records().empty(),
               "direct reconcile keeps explicit synthetic unplug-all semantics");
}

void TestStableIdHistoryIsBounded(TestContext &test)
{
    yuki::windows::DisplayRegistry registry;
    auto pinned = MakeDisplay(L"pinned-active", {0, 0, 1920, 1080}, 96, true);
    const auto initial = registry.reconcile({pinned});
    const yuki::DisplayId pinnedId = initial.added.front().id;

    yuki::DisplayId oldestTransientId{};
    yuki::DisplayId newestTransientId{};
    constexpr int uniqueTransientCount = 320;
    for (int index = 0; index < uniqueTransientCount; ++index)
    {
        auto transient = MakeDisplay(L"unique-source-" + std::to_wstring(index),
                                     {1920, 0, 3200, 1024},
                                     120);
        const auto diff = registry.reconcile({pinned, transient});
        const auto transientRecord = std::find_if(
            registry.records().begin(),
            registry.records().end(),
            [&transient](const auto &record) {
                return record.deviceName == transient.deviceName;
            });
        test.check(diff.added.size() == 1 &&
                       transientRecord != registry.records().end(),
                   "unique virtual display source is reconciled");
        if (index == 0)
            oldestTransientId = transientRecord->id;
        if (index == uniqueTransientCount - 1)
            newestTransientId = transientRecord->id;
    }

    const auto pinnedRecord = std::find_if(
        registry.records().begin(), registry.records().end(), [](const auto &d) {
            return d.stableKey == L"PINNED-ACTIVE";
        });
    test.check(pinnedRecord != registry.records().end() &&
                   pinnedRecord->id == pinnedId,
               "active display binding survives history pressure");

    auto newest = MakeDisplay(L"unique-source-319", {1920, 0, 3200, 1024}, 120);
    [[maybe_unused]] const auto newestRemoval = registry.reconcile({pinned});
    const auto recentReadd = registry.reconcile({pinned, newest});
    test.check(recentReadd.added.size() == 1 &&
                   recentReadd.added.front().id == newestTransientId,
               "recent inactive display binding survives bounded LRU history");

    auto oldest = MakeDisplay(L"unique-source-0", {1920, 0, 3200, 1024}, 120);
    [[maybe_unused]] const auto oldestRemoval = registry.reconcile({pinned});
    const auto evictedReadd = registry.reconcile({pinned, oldest});
    test.check(evictedReadd.added.size() == 1 &&
                   !(evictedReadd.added.front().id == oldestTransientId),
               "oldest inactive display binding is evicted at the hard limit");
}

void TestTransitions(TestContext &test)
{
    auto primary = MakeDisplay(L"primary", {0, 0, 2560, 1440}, 120, true);
    primary.id   = yuki::DisplayId{1};
    auto right = MakeDisplay(L"right", {2560, -185, 3640, 1735}, 144);
    right.id   = yuki::DisplayId{2};

    const std::vector displays{primary, right};
    const auto transitions = yuki::windows::BuildDisplayTransitions(displays);
    test.check(transitions.size() == 2,
               "one shared physical edge creates two directed transitions");

    const auto toRight = std::find_if(
        transitions.begin(), transitions.end(), [](const auto &transition) {
            return transition.sourceDisplayId == yuki::DisplayId{1};
        });
    test.check(toRight != transitions.end() &&
                   toRight->sourceEdge == yuki::DisplayEdge::right &&
                   toRight->targetEdge == yuki::DisplayEdge::left,
               "right adjacency has correct directed edge labels");
    test.check(toRight != transitions.end() &&
                   NearlyEqual(toRight->sourceEdgeRange.begin, 0.0f) &&
                   NearlyEqual(toRight->sourceEdgeRange.end, 1152.0f) &&
                   NearlyEqual(toRight->targetEdgeRange.begin,
                               185.0f / 1.5f) &&
                   NearlyEqual(toRight->targetEdgeRange.end,
                               (1440.0f + 185.0f) / 1.5f),
               "misaligned displays expose only their overlapping seam");

    const auto mapped = yuki::windows::MapAcrossDisplayTransition(
        *toRight, {2048.0f, 100.0f});
    test.check(mapped && NearlyEqual(*mapped, {0.0f, 185.0f / 1.5f +
                                                        100.0f * 1.25f / 1.5f}),
               "transition maps desktop-equivalent location across mixed DPI");
    const yuki::Vec2 arbitrarySourceLocal{137.25f, 418.5f};
    const auto arbitraryTargetLocal =
        toRight->sourceLocalToTargetLocal.apply(arbitrarySourceLocal);
    test.check(NearlyEqual(
                   yuki::windows::LocalPointToDesktop(primary,
                                                      arbitrarySourceLocal),
                   yuki::windows::LocalPointToDesktop(right,
                                                      arbitraryTargetLocal)),
               "transition transform preserves desktop pixels for any point");
    const auto toPrimary = std::find_if(
        transitions.begin(), transitions.end(), [](const auto &transition) {
            return transition.sourceDisplayId == yuki::DisplayId{2};
        });
    const auto reverseMapped = yuki::windows::MapAcrossDisplayTransition(
        *toPrimary, *mapped);
    test.check(reverseMapped && NearlyEqual(*reverseMapped,
                                             {2048.0f, 100.0f}),
               "opposite directed transition is the inverse local transform");
    test.check(NearlyEqual(toPrimary->sourceEdgeRange.begin,
                           185.0f / 1.5f) &&
                   NearlyEqual(toPrimary->sourceEdgeRange.end,
                               (1440.0f + 185.0f) / 1.5f) &&
                   !yuki::windows::MapAcrossDisplayTransition(
                       *toPrimary,
                       {0.0f, toPrimary->sourceEdgeRange.end}),
               "reverse seam uses an exact half-open source and target range");
    test.check(!yuki::windows::MapAcrossDisplayTransition(
                    *toRight, {2048.0f, 1152.0f}),
               "half-open seam excludes its lower endpoint");
    test.check(!yuki::windows::MapAcrossDisplayTransition(
                    *toRight, {2000.0f, 100.0f}),
               "transition mapping rejects a point away from the source seam");

    auto inconsistent = *toRight;
    inconsistent.targetEdgeRange = {0.0f, 1.0f};
    test.check(!yuki::windows::MapAcrossDisplayTransition(
                    inconsistent, {2048.0f, 100.0f}),
               "mapping rejects a point outside the target seam range");

    auto separated = right;
    separated.monitorRect.left += 10;
    separated.monitorRect.right += 10;
    const std::vector withGap{primary, separated};
    test.check(yuki::windows::BuildDisplayTransitions(withGap).empty(),
               "physical gap never creates a display transition");

    auto lower = MakeDisplay(L"lower", {640, 1440, 1920, 2464}, 96);
    lower.id   = yuki::DisplayId{3};
    const std::vector vertical{primary, lower};
    const auto verticalTransitions =
        yuki::windows::BuildDisplayTransitions(vertical);
    test.check(verticalTransitions.size() == 2 &&
                   verticalTransitions.front().sourceEdge ==
                       yuki::DisplayEdge::bottom,
               "partial bottom seam creates directed vertical transitions");

    const std::vector lShape{primary, right, lower};
    const auto lTransitions =
        yuki::windows::BuildDisplayTransitions(lShape);
    test.check(lTransitions.size() == 4,
               "L-shaped topology exposes only its two real shared seams");
}

void TestLiveEnumeration(TestContext &test)
{
    const DPI_AWARENESS_CONTEXT threadContext =
        GetThreadDpiAwarenessContext();
    test.check(AreDpiAwarenessContextsEqual(
                   threadContext,
                   DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) != FALSE,
               "test process manifest activates Per-Monitor V2 awareness");

    yuki::windows::DisplayRegistry registry;
    yuki::windows::DisplayTopologyDiff diff;
    const auto live = registry.refresh(diff);
    test.check(live.succeeded, "live display enumeration succeeds");
    test.check(!live.records.empty(), "live topology contains a display");
    test.check(std::count_if(live.records.begin(),
                             live.records.end(),
                             [](const auto &display) {
                                 return display.primary;
                             }) == 1,
               "live logical topology contains exactly one primary display");
    test.check(std::all_of(live.records.begin(),
                           live.records.end(),
                           yuki::windows::IsValidDisplayRecord),
               "all live records have finite positive dimensions and scale");
    test.check(std::all_of(live.records.begin(),
                           live.records.end(),
                           [](const auto &display) {
                               const auto origin =
                                   yuki::windows::DesktopPointToLocal(
                                       display,
                                       POINT{display.monitorRect.left,
                                             display.monitorRect.top});
                               return NearlyEqual(origin, {0.0f, 0.0f}) &&
                                      !display.deviceName.empty() &&
                                      !display.stableKey.empty();
                           }),
               "live origins map to zero and have stable source keys");
    test.check(diff.added.size() == live.records.size(),
               "first live refresh reports every logical target as added");
    yuki::windows::DisplayTopologyDiff secondDiff;
    const auto secondLive = registry.refresh(secondDiff);
    test.check(secondLive.succeeded &&
                   std::all_of(live.records.begin(),
                               live.records.end(),
                               [&secondLive](const auto &previous) {
                                   const auto current = std::find_if(
                                       secondLive.records.begin(),
                                       secondLive.records.end(),
                                       [&previous](const auto &display) {
                                           return display.stableKey ==
                                                      previous.stableKey &&
                                                  display.id == previous.id;
                                       });
                                   return current != secondLive.records.end();
                               }),
               "repeated live enumeration preserves session IDs");
}

}  // namespace

int main()
{
    TestContext test;
    TestCoordinatesAndHalfOpenOwnership(test);
    TestDedupAndTopologyDiff(test);
    TestNativeEnumerationCommitIsAtomic(test);
    TestStableIdHistoryIsBounded(test);
    TestTransitions(test);
    TestLiveEnumeration(test);
    return test.finish();
}
