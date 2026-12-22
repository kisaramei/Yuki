#include "DisplayRegistry.h"
#include "WallpaperBackdropDetector.h"
#include "WindowsAppHost.h"
#include "WindowsPlatformContracts.h"

#include <wtsapi32.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string_view>
#include <tuple>
#include <utility>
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

[[nodiscard]] yuki::windows::DisplayEnumerationResult MakeNativeResult(
    std::vector<yuki::windows::NativeDisplayRecord> records)
{
    yuki::windows::DisplayEnumerationResult result;
    result.succeeded = true;
    result.records   = std::move(records);
    return result;
}

[[nodiscard]] yuki::windows::DisplayConfigSourceSnapshot MakeSourceSnapshot(
    std::vector<yuki::windows::DisplayConfigSourceRecord> records)
{
    yuki::windows::DisplayConfigSourceSnapshot snapshot;
    snapshot.querySucceeded = true;
    snapshot.records        = std::move(records);
    return snapshot;
}

[[nodiscard]] yuki::windows::DisplayConfigSourceRecord MakeSourceRecord(
    std::wstring deviceName,
    std::wstring sourceKey,
    RECT         desktopRect)
{
    yuki::windows::DisplayConfigSourceRecord record;
    record.deviceName    = std::move(deviceName);
    record.sourceKey     = std::move(sourceKey);
    record.desktopRect   = desktopRect;
    record.hasDesktopRect = true;
    return record;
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

    auto validReplacement =
        MakeDisplay(L"valid-replacement", {0, 0, 2560, 1440}, 120, true);
    auto mixedInvalid = validReplacement;
    mixedInvalid.logicalSize.width = 0.0f;
    const auto mixedResult = registry.applyEnumerationResult(
        MakeNativeResult({validReplacement, mixedInvalid}), diff);
    test.check(!mixedResult.succeeded &&
                   mixedResult.error == ERROR_INVALID_DATA && diff.empty() &&
                   registry.records().size() == 1 &&
                   registry.records().front().id == stableId,
               "mixed valid/invalid native observation is rejected atomically");

    const auto recovery = registry.applyEnumerationResult(
        MakeNativeResult({validReplacement}), diff);
    test.check(recovery.succeeded && diff.added.size() == 1 &&
                   diff.removed.size() == 1 &&
                   registry.records().front().stableKey ==
                       L"VALID-REPLACEMENT",
               "valid native observation commits after prior failures");

    yuki::windows::DisplayTopologyDiff continuousDiff;
    const auto continuous = registry.applyEnumerationResult(
        MakeNativeResult({validReplacement}), continuousDiff);
    test.check(continuous.succeeded && continuousDiff.empty() &&
                   continuous.records.front().id ==
                       recovery.records.front().id,
               "continuous identical native refresh preserves identity");

    auto mixedIdentityA = validReplacement;
    auto mixedIdentityB = MakeDisplay(
        L"DISPLAY-B", {1920, 0, 3200, 1024}, 96);
    mixedIdentityA.stableKey = L"SOURCE:1:1:0";
    mixedIdentityB.stableKey.clear();
    const auto mixedIdentity = registry.applyEnumerationResult(
        MakeNativeResult({mixedIdentityA, mixedIdentityB}), diff);
    test.check(!mixedIdentity.succeeded &&
                   mixedIdentity.error == ERROR_INVALID_DATA && diff.empty() &&
                   registry.records().size() == 1 &&
                   registry.records().front().id == recovery.records.front().id,
               "mixed source and fallback identity observation is rejected atomically");

    const auto syntheticUnplugAll = registry.reconcile({});
    test.check(syntheticUnplugAll.removed.size() == 1 &&
                   syntheticUnplugAll.removed.front().id ==
                       recovery.records.front().id &&
                   registry.records().empty(),
               "direct reconcile keeps explicit synthetic unplug-all semantics");
}

void TestRollbackStateClassification(TestContext &test)
{
    using yuki::windows::DisplayRollbackState;
    using yuki::windows::ClassifyDisplayRollbackState;

    test.check(ClassifyDisplayRollbackState(true, true, true, false, false) ==
                   DisplayRollbackState::lastKnownGood,
               "an exact LKG rollback retains runtime retry state");
    test.check(ClassifyDisplayRollbackState(true, false, false, true, true) ==
                   DisplayRollbackState::empty,
               "initial rollback to an empty registry and overlay set succeeds");
    test.check(ClassifyDisplayRollbackState(true, false, false, true, false) ==
                   DisplayRollbackState::failed,
               "an initial rollback with a residual overlay is not clean");
    test.check(ClassifyDisplayRollbackState(false, false, false, true, true) ==
                   DisplayRollbackState::failed,
               "a failed mutation rollback cannot be classified as clean-empty");
}

void TestDisplayConfigSnapshotMergeIsAtomic(TestContext &test)
{
    const auto identitySize = yuki::windows::DisplayConfigDesktopSize(
        1920, 1080, DISPLAYCONFIG_ROTATION_IDENTITY);
    const auto rotate90Size = yuki::windows::DisplayConfigDesktopSize(
        1920, 1080, DISPLAYCONFIG_ROTATION_ROTATE90);
    const auto rotate180Size = yuki::windows::DisplayConfigDesktopSize(
        1920, 1080, DISPLAYCONFIG_ROTATION_ROTATE180);
    const auto rotate270Size = yuki::windows::DisplayConfigDesktopSize(
        1920, 1080, DISPLAYCONFIG_ROTATION_ROTATE270);
    test.check(identitySize.width == 1920 && identitySize.height == 1080 &&
                   rotate90Size.width == 1080 && rotate90Size.height == 1920 &&
                   rotate180Size.width == 1920 &&
                   rotate180Size.height == 1080 &&
                   rotate270Size.width == 1080 &&
                   rotate270Size.height == 1920,
               "DisplayConfig source size is normalized for target rotation");

    auto displayA = MakeDisplay(L"\\\\.\\DISPLAY1",
                                {0, 0, 1920, 1080},
                                96,
                                true);
    auto displayB = MakeDisplay(L"\\\\.\\display2",
                                {1920, -185, 3200, 839},
                                120);

    auto invalidClone = displayA;
    invalidClone.deviceName = L"\\\\.\\DISPLAY2";
    invalidClone.primary = false;
    invalidClone.dpi = 0;
    const auto mixedValiditySources = [] {
        return MakeSourceSnapshot(
            {MakeSourceRecord(L"\\\\.\\DISPLAY1",
                              L"SOURCE:1:10:0",
                              RECT{0, 0, 1920, 1080}),
             MakeSourceRecord(L"\\\\.\\DISPLAY2",
                              L"SOURCE:1:10:1",
                              RECT{0, 0, 1920, 1080})});
    };
    const auto mixedValidityForward =
        yuki::windows::MergeDisplayConfigSourceSnapshot(
            MakeNativeResult({displayA, invalidClone}),
            mixedValiditySources());
    test.check(!mixedValidityForward.succeeded &&
                   mixedValidityForward.error == ERROR_INVALID_DATA &&
                   mixedValidityForward.records.empty(),
               "a valid primary cannot hide an invalid same-rectangle clone record");

    const auto mixedValidityReverse =
        yuki::windows::MergeDisplayConfigSourceSnapshot(
            MakeNativeResult({invalidClone, displayA}),
            mixedValiditySources());
    test.check(!mixedValidityReverse.succeeded &&
                   mixedValidityReverse.error == ERROR_INVALID_DATA &&
                   mixedValidityReverse.records.empty(),
               "mixed-validity clone rejection is independent of native record order");

    const auto complete = yuki::windows::MergeDisplayConfigSourceSnapshot(
        MakeNativeResult({displayA, displayB}),
        MakeSourceSnapshot(
            {MakeSourceRecord(L"\\\\.\\display2",
                              L"source:2:20:0",
                              displayB.monitorRect),
             MakeSourceRecord(L"\\\\.\\DISPLAY1",
                              L"source:1:10:0",
                              displayA.monitorRect)}));
    test.check(complete.succeeded && complete.error == ERROR_SUCCESS &&
                   complete.records.size() == 2 &&
                   complete.records[0].deviceName == L"\\\\.\\DISPLAY1" &&
                   complete.records[0].stableKey == L"SOURCE:1:10:0" &&
                   complete.records[1].deviceName == L"\\\\.\\DISPLAY2" &&
                   complete.records[1].stableKey == L"SOURCE:2:20:0",
               "one complete DisplayConfig snapshot maps the exact monitor set");

    const auto identityCloneExtent = yuki::windows::DisplayConfigDesktopSize(
        1920, 1080, DISPLAYCONFIG_ROTATION_IDENTITY);
    const auto rotatedCloneExtent = yuki::windows::DisplayConfigDesktopSize(
        1920, 1080, DISPLAYCONFIG_ROTATION_ROTATE90);
    const RECT identityCloneRect{
        0,
        0,
        static_cast<LONG>(identityCloneExtent.width),
        static_cast<LONG>(identityCloneExtent.height)};
    const RECT rotatedCloneRect{
        0,
        0,
        static_cast<LONG>(rotatedCloneExtent.width),
        static_cast<LONG>(rotatedCloneExtent.height)};
    const auto mixedRotationClone =
        yuki::windows::MergeDisplayConfigSourceSnapshot(
            MakeNativeResult({displayA}),
            MakeSourceSnapshot(
                {MakeSourceRecord(L"\\\\.\\DISPLAY1",
                                  L"SOURCE:1:10:0",
                                  rotatedCloneRect),
                 MakeSourceRecord(L"\\\\.\\DISPLAY1",
                                  L"SOURCE:1:10:0",
                                  identityCloneRect)}));
    test.check(mixedRotationClone.succeeded &&
                   mixedRotationClone.records.size() == 1 &&
                   mixedRotationClone.records.front().stableKey ==
                       L"SOURCE:1:10:0",
               "clone paths with different target rotations accept the exact GDI extent candidate");

    auto clonedDevice = displayA;
    clonedDevice.deviceName = L"\\\\.\\DISPLAY2";
    clonedDevice.primary = false;
    const auto distinctSourceClone =
        yuki::windows::MergeDisplayConfigSourceSnapshot(
            MakeNativeResult({displayA}),
            MakeSourceSnapshot(
                {MakeSourceRecord(L"\\\\.\\DISPLAY1",
                                  L"SOURCE:1:10:0",
                                  displayA.monitorRect),
                 MakeSourceRecord(L"\\\\.\\DISPLAY2",
                                  L"SOURCE:1:10:1",
                                  displayA.monitorRect)}));
    test.check(distinctSourceClone.succeeded &&
                   distinctSourceClone.records.size() == 1 &&
                   distinctSourceClone.records.front().deviceName ==
                       L"\\\\.\\DISPLAY1" &&
                   distinctSourceClone.records.front().stableKey ==
                       L"SOURCE:1:10:0",
               "distinct CCD sources sharing one desktop rectangle form one logical clone target");

    const auto duplicateGdiClone =
        yuki::windows::MergeDisplayConfigSourceSnapshot(
            MakeNativeResult({clonedDevice, displayA}),
            MakeSourceSnapshot(
                {MakeSourceRecord(L"\\\\.\\DISPLAY2",
                                  L"SOURCE:1:10:1",
                                  displayA.monitorRect),
                 MakeSourceRecord(L"\\\\.\\DISPLAY1",
                                  L"SOURCE:1:10:0",
                                  displayA.monitorRect)}));
    test.check(duplicateGdiClone.succeeded &&
                   duplicateGdiClone.records.size() == 1 &&
                   duplicateGdiClone.records.front().primary &&
                   duplicateGdiClone.records.front().deviceName ==
                       L"\\\\.\\DISPLAY1" &&
                   duplicateGdiClone.records.front().stableKey ==
                       L"SOURCE:1:10:0",
               "duplicate GDI clone aliases collapse by rectangle and keep the primary source identity");

    const auto cloneSourceStraddlesTargets =
        yuki::windows::MergeDisplayConfigSourceSnapshot(
            MakeNativeResult({displayA, displayB}),
            MakeSourceSnapshot(
                {MakeSourceRecord(L"\\\\.\\DISPLAY1",
                                  L"SOURCE:1:10:0",
                                  displayA.monitorRect),
                 MakeSourceRecord(L"\\\\.\\DISPLAY1",
                                  L"SOURCE:1:10:0",
                                  displayB.monitorRect),
                 MakeSourceRecord(L"\\\\.\\DISPLAY2",
                                  L"SOURCE:2:20:0",
                                  displayB.monitorRect)}));
    test.check(!cloneSourceStraddlesTargets.succeeded &&
                   cloneSourceStraddlesTargets.error == ERROR_RETRY &&
                   cloneSourceStraddlesTargets.records.empty(),
               "one CCD source group cannot map to two logical desktop rectangles");

    const auto staleCloneSource =
        yuki::windows::MergeDisplayConfigSourceSnapshot(
            MakeNativeResult({displayA}),
            MakeSourceSnapshot(
                {MakeSourceRecord(L"\\\\.\\DISPLAY1",
                                  L"SOURCE:1:10:0",
                                  displayA.monitorRect),
                 MakeSourceRecord(L"\\\\.\\DISPLAY2",
                                  L"SOURCE:2:20:0",
                                  displayB.monitorRect)}));
    test.check(!staleCloneSource.succeeded &&
                   staleCloneSource.error == ERROR_RETRY &&
                   staleCloneSource.records.empty(),
               "a CCD source from a different desktop rectangle cannot be spliced into a clone snapshot");

    RECT secondStaleCloneRect = rotatedCloneRect;
    secondStaleCloneRect.left += 1;
    secondStaleCloneRect.right += 1;
    const auto noExactCloneExtent =
        yuki::windows::MergeDisplayConfigSourceSnapshot(
            MakeNativeResult({displayA}),
            MakeSourceSnapshot(
                {MakeSourceRecord(L"\\\\.\\DISPLAY1",
                                  L"SOURCE:1:10:0",
                                  rotatedCloneRect),
                 MakeSourceRecord(L"\\\\.\\DISPLAY1",
                                  L"SOURCE:1:10:0",
                                  secondStaleCloneRect)}));
    test.check(!noExactCloneExtent.succeeded &&
                   noExactCloneExtent.error == ERROR_RETRY &&
                   noExactCloneExtent.records.empty(),
               "clone candidates without an exact GDI extent remain atomic retry failures");

    yuki::windows::DisplayConfigSourceSnapshot unavailable;
    unavailable.error = ERROR_GEN_FAILURE;
    const auto fallback = yuki::windows::MergeDisplayConfigSourceSnapshot(
        MakeNativeResult({displayA, displayB}), std::move(unavailable));
    test.check(fallback.succeeded && fallback.records.size() == 2 &&
                   std::all_of(fallback.records.begin(),
                               fallback.records.end(),
                               [](const auto &record) {
                                   return record.stableKey.empty();
                               }),
               "failed DisplayConfig query uses one consistent GDI fallback observation");

    const auto incomplete = yuki::windows::MergeDisplayConfigSourceSnapshot(
        MakeNativeResult({displayA, displayB}),
        MakeSourceSnapshot({MakeSourceRecord(L"\\\\.\\DISPLAY1",
                                             L"SOURCE:1:10:0",
                                             displayA.monitorRect)}));
    test.check(!incomplete.succeeded && incomplete.error == ERROR_RETRY &&
                   incomplete.records.empty(),
               "successful snapshot with a missing GDI name is rejected atomically");

    const auto differentSet =
        yuki::windows::MergeDisplayConfigSourceSnapshot(
            MakeNativeResult({displayA}),
            MakeSourceSnapshot({MakeSourceRecord(L"\\\\.\\DISPLAY9",
                                                 L"SOURCE:9:90:0",
                                                 displayA.monitorRect)}));
    test.check(!differentSet.succeeded &&
                   differentSet.error == ERROR_RETRY &&
                   differentSet.records.empty(),
               "cross-topology GDI set mismatch is rejected atomically");

    const auto contradiction =
        yuki::windows::MergeDisplayConfigSourceSnapshot(
            MakeNativeResult({displayA}),
            MakeSourceSnapshot(
                {MakeSourceRecord(L"\\\\.\\DISPLAY1",
                                  L"SOURCE:1:10:0",
                                  displayA.monitorRect),
                 MakeSourceRecord(L"\\\\.\\display1",
                                  L"SOURCE:8:80:0",
                                  displayA.monitorRect)}));
    test.check(!contradiction.succeeded &&
                   contradiction.error == ERROR_INVALID_DATA &&
                   contradiction.records.empty(),
               "contradictory duplicate source mapping is rejected atomically");

    const auto sourceKeyCollision =
        yuki::windows::MergeDisplayConfigSourceSnapshot(
            MakeNativeResult({displayA, displayB}),
            MakeSourceSnapshot(
                {MakeSourceRecord(L"\\\\.\\DISPLAY1",
                                  L"SOURCE:1:10:0",
                                  displayA.monitorRect),
                 MakeSourceRecord(L"\\\\.\\DISPLAY2",
                                  L"source:1:10:0",
                                  displayB.monitorRect)}));
    test.check(!sourceKeyCollision.succeeded &&
                   sourceKeyCollision.error == ERROR_INVALID_DATA &&
                   sourceKeyCollision.records.empty(),
               "one source key cannot identify two logical GDI targets");

    RECT staleRect = displayA.monitorRect;
    staleRect.right += 160;
    const auto geometryMismatch =
        yuki::windows::MergeDisplayConfigSourceSnapshot(
            MakeNativeResult({displayA}),
            MakeSourceSnapshot({MakeSourceRecord(L"\\\\.\\DISPLAY1",
                                                 L"SOURCE:1:10:0",
                                                 staleRect)}));
    test.check(!geometryMismatch.succeeded &&
                   geometryMismatch.error == ERROR_RETRY &&
                   geometryMismatch.records.empty(),
               "cross-topology desktop geometry mismatch is rejected atomically");

    const auto missingGeometry =
        yuki::windows::MergeDisplayConfigSourceSnapshot(
            MakeNativeResult({displayA}),
            MakeSourceSnapshot(
                {{L"\\\\.\\DISPLAY1", L"SOURCE:1:10:0"}}));
    test.check(!missingGeometry.succeeded &&
                   missingGeometry.error == ERROR_RETRY &&
                   missingGeometry.records.empty(),
               "source snapshot without a verifiable mode rectangle is rejected");
}

void TestSourceAndFallbackIdentityContinuity(TestContext &test)
{
    yuki::windows::DisplayRegistry registry;
    yuki::windows::DisplayTopologyDiff diff;

    auto source = MakeDisplay(L"DISPLAY-A", {0, 0, 1920, 1080}, 120, true);
    source.stableKey = L"source:7:42:0";
    const auto initial = registry.applyEnumerationResult(
        MakeNativeResult({source}), diff);
    const yuki::DisplayId stableId = initial.records.front().id;
    test.check(initial.succeeded && initial.records.front().stableKey ==
                                        L"SOURCE:7:42:0",
               "DisplayConfig source key is canonical stable identity");

    auto fallback = source;
    fallback.stableKey.clear();
    const auto fallbackRefresh = registry.applyEnumerationResult(
        MakeNativeResult({fallback}), diff);
    test.check(fallbackRefresh.succeeded && diff.empty() &&
                   fallbackRefresh.records.front().id == stableId &&
                   fallbackRefresh.records.front().stableKey ==
                       L"SOURCE:7:42:0",
               "temporary DisplayConfig failure retains source identity via GDI alias");

    auto changedFallback = fallback;
    changedFallback.monitorRect.right += 160;
    changedFallback.workRect = changedFallback.monitorRect;
    changedFallback.logicalSize.width += 160.0f / changedFallback.scale;
    const auto rejectedFallbackChange = registry.applyEnumerationResult(
        MakeNativeResult({changedFallback}), diff);
    test.check(!rejectedFallbackChange.succeeded &&
                   rejectedFallbackChange.error == ERROR_RETRY &&
                   diff.empty() && registry.records().front().id == stableId &&
                   registry.records().front().monitorRect.right == 1920,
               "fallback-only geometry change preserves last-known-good topology");

    auto differentFallbackDevice = fallback;
    differentFallbackDevice.deviceName = L"DISPLAY-REUSED";
    const auto rejectedFallbackDevice = registry.applyEnumerationResult(
        MakeNativeResult({differentFallbackDevice}), diff);
    test.check(!rejectedFallbackDevice.succeeded &&
                   rejectedFallbackDevice.error == ERROR_RETRY && diff.empty() &&
                   registry.records().front().id == stableId,
               "fallback-only device-set change preserves last-known-good topology");

    auto restored = fallback;
    restored.stableKey = L"SOURCE:7:42:0";
    const auto restoredRefresh = registry.applyEnumerationResult(
        MakeNativeResult({restored}), diff);
    test.check(restoredRefresh.succeeded && diff.empty() &&
                   restoredRefresh.records.front().id == stableId,
               "restored source snapshot continues without topology churn");

    auto changedSource = changedFallback;
    changedSource.stableKey = source.stableKey;
    const auto acceptedExactChange = registry.applyEnumerationResult(
        MakeNativeResult({changedSource}), diff);
    test.check(acceptedExactChange.succeeded && diff.added.empty() &&
                   diff.updated.size() == 1 && diff.removed.empty() &&
                   acceptedExactChange.records.front().id == stableId &&
                   acceptedExactChange.records.front().monitorRect.right == 2080,
               "restored exact source commits a real geometry change");

    yuki::windows::DisplayRegistry fallbackFirstRegistry;
    auto fallbackFirst = source;
    fallbackFirst.stableKey.clear();
    const auto fallbackFirstResult =
        fallbackFirstRegistry.applyEnumerationResult(
            MakeNativeResult({fallbackFirst}), diff);
    const yuki::DisplayId fallbackFirstId =
        fallbackFirstResult.records.front().id;
    const auto promoted = fallbackFirstRegistry.applyEnumerationResult(
        MakeNativeResult({source}), diff);
    test.check(promoted.succeeded && promoted.records.front().id ==
                                         fallbackFirstId &&
                   promoted.records.front().stableKey == L"SOURCE:7:42:0",
               "fallback-first observation is promoted to exact source identity");

    auto sourceB = MakeDisplay(L"DISPLAY-B", {1920, 0, 3200, 1024}, 144);
    sourceB.stableKey = L"SOURCE:7:42:1";
    const auto pair = fallbackFirstRegistry.applyEnumerationResult(
        MakeNativeResult({source, sourceB}), diff);
    const auto repeatedPair = fallbackFirstRegistry.applyEnumerationResult(
        MakeNativeResult({sourceB, source}), diff);
    test.check(pair.succeeded && repeatedPair.succeeded && diff.empty() &&
                   pair.records.size() == 2 && repeatedPair.records.size() == 2 &&
                   pair.records[0].id == repeatedPair.records[0].id &&
                   pair.records[1].id == repeatedPair.records[1].id,
               "continuous multi-source refresh is order-independent and stable");

    yuki::windows::DisplayRegistry cloneContinuityRegistry;
    auto cloneExtendA = MakeDisplay(
        L"\\\\.\\DISPLAY1", {0, 0, 1920, 1080}, 96, true);
    auto cloneExtendB = MakeDisplay(
        L"\\\\.\\DISPLAY2", {1920, 0, 3840, 1080}, 96);
    const auto mergeExtend = [&cloneExtendA, &cloneExtendB]() {
        return yuki::windows::MergeDisplayConfigSourceSnapshot(
            MakeNativeResult({cloneExtendA, cloneExtendB}),
            MakeSourceSnapshot(
                {MakeSourceRecord(L"\\\\.\\DISPLAY1",
                                  L"SOURCE:20:30:0",
                                  cloneExtendA.monitorRect),
                 MakeSourceRecord(L"\\\\.\\DISPLAY2",
                                  L"SOURCE:20:30:1",
                                  cloneExtendB.monitorRect)}));
    };
    const auto initialExtend = cloneContinuityRegistry.applyEnumerationResult(
        mergeExtend(), diff);
    const auto initialCloneA = std::find_if(
        initialExtend.records.begin(),
        initialExtend.records.end(),
        [](const auto &display) {
            return display.stableKey == L"SOURCE:20:30:0";
        });
    const auto initialCloneB = std::find_if(
        initialExtend.records.begin(),
        initialExtend.records.end(),
        [](const auto &display) {
            return display.stableKey == L"SOURCE:20:30:1";
        });
    const yuki::DisplayId cloneAId =
        initialCloneA != initialExtend.records.end()
            ? initialCloneA->id
            : yuki::DisplayId{};
    const yuki::DisplayId cloneBId =
        initialCloneB != initialExtend.records.end()
            ? initialCloneB->id
            : yuki::DisplayId{};

    const auto cloneObservation =
        yuki::windows::MergeDisplayConfigSourceSnapshot(
            MakeNativeResult({cloneExtendA}),
            MakeSourceSnapshot(
                {MakeSourceRecord(L"\\\\.\\DISPLAY1",
                                  L"SOURCE:20:30:0",
                                  cloneExtendA.monitorRect),
                 MakeSourceRecord(L"\\\\.\\DISPLAY2",
                                  L"SOURCE:20:30:1",
                                  cloneExtendA.monitorRect)}));
    const auto cloned = cloneContinuityRegistry.applyEnumerationResult(
        cloneObservation, diff);
    const bool cloneKeepsPrimaryId =
        cloned.succeeded && cloned.records.size() == 1 &&
        cloned.records.front().id == cloneAId && diff.added.empty() &&
        diff.updated.empty() && diff.removed.size() == 1 &&
        diff.removed.front().id == cloneBId;

    const auto restoredExtend = cloneContinuityRegistry.applyEnumerationResult(
        mergeExtend(), diff);
    const auto restoredCloneA = std::find_if(
        restoredExtend.records.begin(),
        restoredExtend.records.end(),
        [cloneAId](const auto &display) { return display.id == cloneAId; });
    const auto restoredCloneB = std::find_if(
        restoredExtend.records.begin(),
        restoredExtend.records.end(),
        [cloneBId](const auto &display) { return display.id == cloneBId; });
    test.check(initialExtend.succeeded && initialExtend.records.size() == 2 &&
                   initialCloneA != initialExtend.records.end() &&
                   initialCloneB != initialExtend.records.end() &&
                   cloneKeepsPrimaryId && restoredExtend.succeeded &&
                   restoredExtend.records.size() == 2 &&
                   restoredCloneA != restoredExtend.records.end() &&
                   restoredCloneB != restoredExtend.records.end() &&
                   diff.added.size() == 1 && diff.added.front().id == cloneBId &&
                   diff.updated.empty() && diff.removed.empty(),
               "extend to clone to extend preserves both source-bound DisplayIds");

    yuki::windows::DisplayRegistry recycledGdiRegistry;
    auto recycledA = source;
    recycledA.deviceName = L"\\\\.\\DISPLAY1";
    recycledA.stableKey  = L"SOURCE:1:10:0";
    const auto recycledInitial = recycledGdiRegistry.applyEnumerationResult(
        MakeNativeResult({recycledA}), diff);
    auto recycledB       = recycledA;
    recycledB.stableKey  = L"SOURCE:2:20:0";
    const auto reusedName = recycledGdiRegistry.applyEnumerationResult(
        MakeNativeResult({recycledB}), diff);
    test.check(reusedName.succeeded && diff.added.size() == 1 &&
                   diff.removed.size() == 1 &&
                   !(reusedName.records.front().id ==
                     recycledInitial.records.front().id) &&
                   reusedName.records.front().stableKey == L"SOURCE:2:20:0",
               "recycled GDI name with a new source receives a new session ID");

    auto recycledFallback = recycledB;
    recycledFallback.stableKey.clear();
    const auto fallbackAfterReuse =
        recycledGdiRegistry.applyEnumerationResult(
            MakeNativeResult({recycledFallback}), diff);
    test.check(fallbackAfterReuse.succeeded && diff.empty() &&
                   fallbackAfterReuse.records.front().id ==
                       reusedName.records.front().id &&
                   fallbackAfterReuse.records.front().stableKey ==
                       L"SOURCE:2:20:0",
               "fallback alias follows the newly bound source after GDI reuse");

    yuki::windows::DisplayRegistry fallbackCollisionRegistry;
    auto fallbackCollisionA =
        MakeDisplay(L"DUPLICATE-GDI", {0, 0, 1920, 1080}, 96, true);
    auto fallbackCollisionB =
        MakeDisplay(L"duplicate-gdi", {1920, 0, 3200, 1024}, 96);
    fallbackCollisionA.stableKey.clear();
    fallbackCollisionB.stableKey.clear();
    const auto firstFallbackCollision =
        fallbackCollisionRegistry.applyEnumerationResult(
            MakeNativeResult({fallbackCollisionA, fallbackCollisionB}), diff);
    test.check(!firstFallbackCollision.succeeded &&
                   firstFallbackCollision.error == ERROR_INVALID_DATA &&
                   diff.empty() && fallbackCollisionRegistry.records().empty(),
               "first fallback observation rejects one alias for two logical targets");

    yuki::windows::DisplayRegistry fallbackCloneRegistry;
    auto fallbackCloneA =
        MakeDisplay(L"CLONE-A", {0, 0, 1920, 1080}, 96, true);
    auto fallbackCloneB =
        MakeDisplay(L"CLONE-B", {0, 0, 1920, 1080}, 96);
    fallbackCloneA.stableKey.clear();
    fallbackCloneB.stableKey.clear();
    const auto fallbackClone = fallbackCloneRegistry.applyEnumerationResult(
        MakeNativeResult({fallbackCloneB, fallbackCloneA}), diff);
    test.check(fallbackClone.succeeded && fallbackClone.records.size() == 1 &&
                   diff.added.size() == 1 &&
                   fallbackClone.records.front().primary,
               "fallback clone records collapse before alias uniqueness validation");

    yuki::windows::DisplayRegistry oneToOneRegistry;
    auto oneToOneA = MakeDisplay(L"DISPLAY-A", {0, 0, 1920, 1080}, 96, true);
    auto oneToOneB =
        MakeDisplay(L"DISPLAY-B", {1920, 0, 3200, 1024}, 96);
    oneToOneA.stableKey = L"SOURCE:10:1:0";
    oneToOneB.stableKey = L"SOURCE:10:1:1";
    const auto oneToOneInitial = oneToOneRegistry.applyEnumerationResult(
        MakeNativeResult({oneToOneA, oneToOneB}), diff);
    auto duplicateObserved = oneToOneA;
    duplicateObserved.stableKey.clear();
    auto duplicateObservedAgain = duplicateObserved;
    const auto duplicateFallback = oneToOneRegistry.applyEnumerationResult(
        MakeNativeResult({duplicateObserved, duplicateObservedAgain}), diff);
    test.check(oneToOneInitial.succeeded &&
                   !duplicateFallback.succeeded &&
                   duplicateFallback.error == ERROR_RETRY && diff.empty() &&
                   oneToOneRegistry.records().size() == 2 &&
                   oneToOneRegistry.records()[0].id ==
                       oneToOneInitial.records[0].id &&
                   oneToOneRegistry.records()[1].id ==
                       oneToOneInitial.records[1].id,
               "duplicate fallback observation cannot match one LKG target twice");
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
        const auto transientRecord =
            diff.added.size() == 1
                ? std::find_if(registry.records().begin(),
                               registry.records().end(),
                               [&diff](const auto &record) {
                                   return record.id == diff.added.front().id;
                               })
                : registry.records().end();
        test.check(diff.added.size() == 1 &&
                       transientRecord != registry.records().end(),
                   "unique virtual display source is reconciled");
        if (index == 0 && transientRecord != registry.records().end())
            oldestTransientId = transientRecord->id;
        if (index == uniqueTransientCount - 1 &&
            transientRecord != registry.records().end())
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

void TestTaskbarTopologyCoherence(TestContext &test)
{
    const auto primary =
        MakeDisplay(L"primary", {0, 0, 2560, 1440}, 120, true);
    const auto left =
        MakeDisplay(L"left", {-1080, -358, 0, 1562}, 144);
    const std::vector displays{primary, left};

    const std::vector<RECT> horizontalEdges{
        {0, 0, 2560, 60},
        {-1080, 1490, 0, 1562}};
    test.check(yuki::windows::TaskbarRectsAreConsistentWithDisplays(
                   horizontalEdges, displays),
               "full-width top and bottom taskbars match monitor edges");

    const std::vector<RECT> verticalEdges{
        {0, 0, 48, 1440},
        {2512, 0, 2560, 1440}};
    test.check(yuki::windows::TaskbarRectsAreConsistentWithDisplays(
                   verticalEdges, displays),
               "full-height left and right taskbars match monitor edges");

    const std::vector<RECT> middleOfMonitor{{0, 500, 2560, 560}};
    test.check(!yuki::windows::TaskbarRectsAreConsistentWithDisplays(
                   middleOfMonitor, displays),
               "full-width taskbar stranded mid-monitor is rejected");

    const std::vector<RECT> partialEdge{{200, 1380, 2360, 1440}};
    test.check(!yuki::windows::TaskbarRectsAreConsistentWithDisplays(
                   partialEdge, displays),
               "partial-width edge rectangle is not a shell taskbar match");

    const std::vector<RECT> fullMonitor{{0, 0, 2560, 1440}};
    test.check(!yuki::windows::TaskbarRectsAreConsistentWithDisplays(
                   fullMonitor, displays),
               "a full-monitor rectangle is not accepted as a taskbar");

    const std::vector<RECT> offDesktopShellWindow{
        {0, 1380, 2560, 1440},
        {3000, 900, 4200, 960}};
    test.check(yuki::windows::TaskbarRectsAreConsistentWithDisplays(
                   offDesktopShellWindow, displays),
               "off-monitor shell rectangles do not invalidate matching displays");

    const std::vector<RECT> unknownOverlap{
        {0, 1380, 2560, 1440},
        {2500, 900, 3200, 960}};
    test.check(!yuki::windows::TaskbarRectsAreConsistentWithDisplays(
                   unknownOverlap, displays),
               "an unknown positive-area monitor fragment rejects the observation");

    const std::vector<RECT> noTaskbars;
    test.check(yuki::windows::TaskbarRectsAreConsistentWithDisplays(
                   noTaskbars, displays),
               "an empty visible-taskbar observation is coherent");
    test.check(yuki::windows::TaskbarRectsAreConsistentWithDisplays(
                   horizontalEdges,
                   std::span<const yuki::windows::NativeDisplayRecord>{}),
               "taskbars are off-monitor and harmless when no display is active");

    auto right = MakeDisplay(L"right", {2560, 0, 3840, 1440}, 120);
    const std::vector sideBySide{primary, right};
    const std::vector<RECT> spanningTray{{0, 1380, 3840, 1440}};
    test.check(yuki::windows::TaskbarRectsAreConsistentWithDisplays(
                   spanningTray, sideBySide),
               "one shell rectangle may expose valid edge fragments on multiple displays");

    auto primaryClone = primary;
    primaryClone.deviceName = L"primary-clone";
    primaryClone.stableKey = L"primary-clone";
    const std::vector cloneDisplays{primary, primaryClone};
    const std::vector<RECT> clonedTray{{0, 1380, 2560, 1440}};
    test.check(yuki::windows::TaskbarRectsAreConsistentWithDisplays(
                   clonedTray, cloneDisplays),
               "clone monitor records do not impose one-HWND-per-display matching");

    const auto oldDisplay =
        MakeDisplay(L"moving", {-1080, -358, 0, 1562}, 144);
    const auto newDisplay =
        MakeDisplay(L"moving", {-1080, -127, 0, 1793}, 144);
    const std::vector oldTopology{oldDisplay};
    const std::vector newTopology{newDisplay};
    const std::vector<RECT> oldTray{{-1080, 1490, 0, 1562}};
    const std::vector<RECT> newTray{{-1080, 1721, 0, 1793}};
    test.check(yuki::windows::TaskbarRectsAreConsistentWithDisplays(
                   oldTray, oldTopology),
               "old taskbar is coherent before the physical display move");
    test.check(!yuki::windows::TaskbarRectsAreConsistentWithDisplays(
                   oldTray, newTopology),
               "old taskbar is rejected during the observed two-phase shell transition");
    test.check(yuki::windows::TaskbarRectsAreConsistentWithDisplays(
                   newTray, newTopology),
               "new taskbar is accepted after Explorer catches up");

    auto continuityOld =
        MakeDisplay(L"continuity", {-1080, -358, 0, 1562}, 144);
    continuityOld.id = yuki::DisplayId{901};
    continuityOld.workRect.bottom = 1490;
    auto continuityNew =
        MakeDisplay(L"continuity", {-1080, -127, 0, 1280}, 144);
    continuityNew.id = continuityOld.id;
    continuityNew.workRect.bottom = 1208;
    const std::vector continuityOldTopology{continuityOld};
    const std::vector continuityNewTopology{continuityNew};
    const std::vector<RECT> continuityOldTray{{-1080, 1490, 0, 1562}};
    const std::vector<RECT> continuityNewTray{{-1080, 1208, 0, 1280}};
    test.check(yuki::windows::TaskbarRectsAreConsistentWithDisplays(
                   continuityOldTray, continuityNewTopology),
               "an old tray entirely outside the new desktop is locally harmless");
    test.check(!yuki::windows::TaskbarContinuityIsConsistentWithDisplays(
                   continuityOldTray,
                   continuityOldTopology,
                   std::span<const RECT>{},
                   continuityNewTopology),
               "a retained work-area edge rejects a missing moved Shell tray");
    test.check(yuki::windows::TaskbarContinuityIsConsistentWithDisplays(
                   continuityOldTray,
                   continuityOldTopology,
                   continuityNewTray,
                   continuityNewTopology),
               "the Shell tray on the new retained edge restores continuity");

    auto fullWorkNew = continuityNew;
    fullWorkNew.workRect = fullWorkNew.monitorRect;
    const std::vector fullWorkTopology{fullWorkNew};
    test.check(yuki::windows::TaskbarContinuityIsConsistentWithDisplays(
                   continuityOldTray,
                   continuityOldTopology,
                   std::span<const RECT>{},
                   fullWorkTopology),
               "a full work area permits a deliberately disabled taskbar");
    test.check(yuki::windows::TaskbarContinuityIsConsistentWithDisplays(
                   std::span<const RECT>{},
                   continuityOldTopology,
                   std::span<const RECT>{},
                   continuityNewTopology),
               "a display without an old Shell tray permits third-party appbar reservation");

    auto ownerOld = MakeDisplay(L"owner-old", {0, 0, 1920, 1080}, 96, true);
    ownerOld.id = yuki::DisplayId{1001};
    ownerOld.workRect.bottom = 1040;
    auto ownerOldCurrent = ownerOld;
    ownerOldCurrent.primary = false;
    ownerOldCurrent.workRect = ownerOldCurrent.monitorRect;
    auto ownerNew =
        MakeDisplay(L"owner-new", {1920, 0, 3840, 1080}, 96, true);
    ownerNew.id = yuki::DisplayId{1002};
    ownerNew.workRect.bottom = 1040;
    const std::vector ownerTransferTopology{ownerOldCurrent, ownerNew};
    const std::vector<RECT> oldPrimaryTray{{0, 1040, 1920, 1080}};
    const std::vector<RECT> newPrimaryTray{{1920, 1040, 3840, 1080}};
    test.check(!yuki::windows::PrimaryTaskbarContinuityIsConsistentWithDisplays(
                   oldPrimaryTray,
                   oldPrimaryTray,
                   ownerTransferTopology),
               "a stale primary tray on the old owner is rejected after ownership transfer");
    test.check(!yuki::windows::PrimaryTaskbarContinuityIsConsistentWithDisplays(
                   oldPrimaryTray,
                   std::span<const RECT>{},
                   ownerTransferTopology),
               "an empty primary-tray observation cannot complete an ownership transfer");
    test.check(yuki::windows::PrimaryTaskbarContinuityIsConsistentWithDisplays(
                   oldPrimaryTray,
                   newPrimaryTray,
                   ownerTransferTopology),
               "a primary tray on the new owner's retained edge completes the transfer");
    const std::vector<RECT> mixedPrimaryTrays{
        oldPrimaryTray.front(), newPrimaryTray.front()};
    test.check(!yuki::windows::PrimaryTaskbarContinuityIsConsistentWithDisplays(
                   oldPrimaryTray,
                   mixedPrimaryTrays,
                   ownerTransferTopology),
               "a new primary tray cannot mask another on-desktop tray still owned by the old display");
    const std::vector<RECT> spanningPrimaryTray{{0, 1040, 3840, 1080}};
    test.check(yuki::windows::PrimaryTaskbarContinuityIsConsistentWithDisplays(
                   oldPrimaryTray,
                   spanningPrimaryTray,
                   ownerTransferTopology),
               "one spanning primary rectangle is valid when that same rectangle docks the current primary");

    auto cloneSurvivor =
        MakeDisplay(L"clone-survivor", {-1920, 0, 0, 1080}, 96, true);
    cloneSurvivor.id = yuki::DisplayId{2002};
    cloneSurvivor.workRect.bottom = 1040;
    const std::vector cloneSurvivorTopology{cloneSurvivor};
    const std::vector<RECT> cloneSurvivorTray{{-1920, 1040, 0, 1080}};
    test.check(!yuki::windows::PrimaryTaskbarContinuityIsConsistentWithDisplays(
                   oldPrimaryTray,
                   oldPrimaryTray,
                   cloneSurvivorTopology),
               "an off-desktop stale tray is rejected when a clone survivor changes ID");
    test.check(yuki::windows::PrimaryTaskbarContinuityIsConsistentWithDisplays(
                   oldPrimaryTray,
                   cloneSurvivorTray,
                   cloneSurvivorTopology),
               "clone-survivor continuity follows current primary geometry rather than ID");

    auto onePixelWork = ownerNew;
    onePixelWork.workRect.bottom = onePixelWork.monitorRect.bottom - 1;
    const std::vector onePixelTopology{onePixelWork};
    const std::vector<RECT> onePixelTray{
        {onePixelWork.monitorRect.left,
         onePixelWork.monitorRect.bottom - 1,
         onePixelWork.monitorRect.right,
         onePixelWork.monitorRect.bottom}};
    test.check(yuki::windows::PrimaryTaskbarContinuityIsConsistentWithDisplays(
                   oldPrimaryTray,
                   onePixelTray,
                   onePixelTopology),
               "a one-pixel auto-hide Shell sliver matches its retained edge");

    auto fullPrimaryWork = ownerNew;
    fullPrimaryWork.workRect = fullPrimaryWork.monitorRect;
    const std::vector fullPrimaryTopology{fullPrimaryWork};
    const std::vector fullOwnerTransferTopology{ownerOldCurrent,
                                                fullPrimaryWork};
    const std::vector<RECT> offscreenPrimaryTray{{5000, 1000, 6000, 1040}};
    test.check(!yuki::windows::PrimaryTaskbarContinuityIsConsistentWithDisplays(
                   oldPrimaryTray,
                   oldPrimaryTray,
                   fullOwnerTransferTopology),
               "a full primary work area still rejects an on-desktop tray owned by the old display");
    test.check(yuki::windows::PrimaryTaskbarContinuityIsConsistentWithDisplays(
                   oldPrimaryTray,
                   std::span<const RECT>{},
                   fullOwnerTransferTopology),
               "a full primary work area permits an empty primary-tray observation");
    test.check(yuki::windows::PrimaryTaskbarContinuityIsConsistentWithDisplays(
                   oldPrimaryTray,
                   offscreenPrimaryTray,
                   fullPrimaryTopology),
               "an offscreen primary tray is harmless when the primary work area is full");
    const std::vector<RECT> fullWorkSliver{
        {fullPrimaryWork.monitorRect.left,
         fullPrimaryWork.monitorRect.bottom - 1,
         fullPrimaryWork.monitorRect.right,
         fullPrimaryWork.monitorRect.bottom}};
    test.check(yuki::windows::PrimaryTaskbarContinuityIsConsistentWithDisplays(
                   oldPrimaryTray,
                   fullWorkSliver,
                   fullPrimaryTopology),
               "a one-pixel primary-docked Shell sliver remains valid with a full work area");
    auto thirdPartyReservedWork = fullPrimaryWork;
    thirdPartyReservedWork.workRect.left += 48;
    const std::vector thirdPartyReservedTopology{thirdPartyReservedWork};
    test.check(yuki::windows::PrimaryTaskbarContinuityIsConsistentWithDisplays(
                   oldPrimaryTray,
                   fullWorkSliver,
                   thirdPartyReservedTopology),
               "a primary-docked auto-hide sliver is valid when another appbar reserves a different edge");
    test.check(yuki::windows::PrimaryTaskbarContinuityIsConsistentWithDisplays(
                   std::span<const RECT>{},
                   std::span<const RECT>{},
                   ownerTransferTopology),
               "an initial LKG without Shell_TrayWnd permits an empty observation");
    test.check(!yuki::windows::PrimaryTaskbarContinuityIsConsistentWithDisplays(
                   std::span<const RECT>{},
                   offscreenPrimaryTray,
                   ownerTransferTopology),
               "an initial off-desktop Shell_TrayWnd cannot satisfy a retained primary edge");
}

void TestTaskbarRegionGeometry(TestContext &test)
{
    using yuki::windows::TaskbarCarrierStatus;
    using yuki::windows::TaskbarGeometryRecord;
    using yuki::windows::TaskbarRegionKind;

    auto secondary =
        MakeDisplay(L"secondary", {-1080, -324, 0, 1596}, 144);
    secondary.id = yuki::DisplayId{3001};
    const std::vector secondaryTopology{secondary};

    const RECT observedOuter{-1080, 1524, 0, 1596};
    const auto insetCarrier =
        yuki::windows::EvaluateTaskbarCarrierGeometry(
            observedOuter,
            RECT{0, 12, 1080, 72},
            TaskbarRegionKind::simpleRegion,
            secondaryTopology);
    test.check(insetCarrier.succeeded() &&
                   insetCarrier.status == TaskbarCarrierStatus::success &&
                   insetCarrier.displayId == secondary.id &&
                   insetCarrier.effectiveRect.left == -1080 &&
                   insetCarrier.effectiveRect.top == 1536 &&
                   insetCarrier.effectiveRect.right == 0 &&
                   insetCarrier.effectiveRect.bottom == 1596,
               "an inset negative-coordinate taskbar region becomes the visible bottom carrier");

    const auto fullCarrier = yuki::windows::EvaluateTaskbarCarrierGeometry(
        observedOuter,
        RECT{0, 0, 1080, 72},
        TaskbarRegionKind::simpleRegion,
        secondaryTopology);
    test.check(fullCarrier.succeeded() &&
                   fullCarrier.effectiveRect.left == observedOuter.left &&
                   fullCarrier.effectiveRect.top == observedOuter.top &&
                   fullCarrier.effectiveRect.right == observedOuter.right &&
                   fullCarrier.effectiveRect.bottom == observedOuter.bottom,
               "a full simple taskbar region preserves the outer carrier rectangle");

    auto landscape = MakeDisplay(L"landscape", {100, -200, 2100, 1000}, 96);
    landscape.id = yuki::DisplayId{3002};
    const std::vector landscapeTopology{landscape};
    const std::vector<std::pair<RECT, RECT>> fourEdges{
        {{100, -200, 2100, -140}, {0, 0, 2000, 60}},
        {{100, 940, 2100, 1000}, {0, 0, 2000, 60}},
        {{100, -200, 160, 1000}, {0, 0, 60, 1200}},
        {{2040, -200, 2100, 1000}, {0, 0, 60, 1200}}};
    test.check(std::all_of(
                   fourEdges.begin(),
                   fourEdges.end(),
                   [&landscapeTopology](const auto &entry) {
                       return yuki::windows::EvaluateTaskbarCarrierGeometry(
                                  entry.first,
                                  entry.second,
                                  TaskbarRegionKind::simpleRegion,
                                  landscapeTopology)
                           .succeeded();
                   }),
               "simple regions can carry snow on all four full-span monitor edges");

    const auto statusFor = [&secondaryTopology, &observedOuter](
                               RECT local,
                               TaskbarRegionKind kind =
                                   TaskbarRegionKind::simpleRegion) {
        return yuki::windows::EvaluateTaskbarCarrierGeometry(
                   observedOuter, local, kind, secondaryTopology)
            .status;
    };
    test.check(statusFor({0, 0, 0, 0}) == TaskbarCarrierStatus::emptyRegion,
               "an empty simple taskbar region is transient rather than a carrier");
    test.check(statusFor({-1, 0, 1080, 72}) ==
                   TaskbarCarrierStatus::regionOutOfBounds &&
                   statusFor({0, 0, 1081, 72}) ==
                       TaskbarCarrierStatus::regionOutOfBounds,
               "taskbar regions extending outside the outer window are rejected");
    test.check(statusFor({}, TaskbarRegionKind::error) ==
                   TaskbarCarrierStatus::regionError &&
                   statusFor({}, TaskbarRegionKind::nullRegion) ==
                       TaskbarCarrierStatus::nullRegion &&
                   statusFor({}, TaskbarRegionKind::complexRegion) ==
                       TaskbarCarrierStatus::complexRegion,
               "ERROR, NULL, and COMPLEX taskbar regions never fall back to a bbox");
    test.check(yuki::windows::EvaluateTaskbarCarrierGeometry(
                   RECT{5000, 5000, 6080, 5072},
                   RECT{0, 0, 1080, 72},
                   TaskbarRegionKind::simpleRegion,
                   secondaryTopology)
                       .status == TaskbarCarrierStatus::noMonitor,
               "an off-desktop region has no carrier owner");
    test.check(statusFor({100, 12, 980, 72}) ==
                   TaskbarCarrierStatus::notFullSpanEdge,
               "a partial-width taskbar region cannot become a carrier edge");

    auto adjacent = MakeDisplay(L"adjacent", {0, -324, 1080, 1596}, 144);
    adjacent.id = yuki::DisplayId{3003};
    const std::vector spanningTopology{secondary, adjacent};
    test.check(yuki::windows::EvaluateTaskbarCarrierGeometry(
                   RECT{-1080, 1524, 1080, 1596},
                   RECT{0, 12, 2160, 72},
                   TaskbarRegionKind::simpleRegion,
                   spanningTopology)
                       .status == TaskbarCarrierStatus::multipleMonitors,
               "one effective region spanning two monitors is rejected");

    auto autoHide = MakeDisplay(L"auto-hide", {0, 0, 1920, 1080}, 96, true);
    autoHide.id = yuki::DisplayId{3010};
    const std::vector autoHideTopology{autoHide};
    const auto partialAutoHide =
        yuki::windows::EvaluateTaskbarCarrierGeometry(
            RECT{0, 1079, 1920, 1139},
            RECT{0, 0, 1920, 60},
            TaskbarRegionKind::simpleRegion,
            autoHideTopology);
    test.check(partialAutoHide.succeeded() &&
                   partialAutoHide.hasCarrier &&
                   partialAutoHide.edge ==
                       yuki::windows::TaskbarDockEdge::bottom &&
                   partialAutoHide.effectiveRect.left == 0 &&
                   partialAutoHide.effectiveRect.top == 1079 &&
                   partialAutoHide.effectiveRect.right == 1920 &&
                   partialAutoHide.effectiveRect.bottom == 1080,
               "a partially hidden taskbar clips to its visible full-span edge");

    const auto hiddenAutoHide =
        yuki::windows::EvaluateTaskbarCarrierGeometry(
            RECT{0, 1079, 1920, 1139},
            RECT{0, 1, 1920, 60},
            TaskbarRegionKind::simpleRegion,
            autoHideTopology);
    test.check(hiddenAutoHide.succeeded() && !hiddenAutoHide.hasCarrier &&
                   hiddenAutoHide.displayId == autoHide.id &&
                   hiddenAutoHide.edge ==
                       yuki::windows::TaskbarDockEdge::bottom &&
                   hiddenAutoHide.effectiveRect.left == 0 &&
                   hiddenAutoHide.effectiveRect.top == 0 &&
                   hiddenAutoHide.effectiveRect.right == 0 &&
                   hiddenAutoHide.effectiveRect.bottom == 0,
               "a fully hidden auto-hide region remains a raw observation without a carrier");

    const std::vector<std::pair<RECT, yuki::windows::TaskbarDockEdge>>
        hiddenEdges{
            {{0, -60, 1920, 0}, yuki::windows::TaskbarDockEdge::top},
            {{0, 1080, 1920, 1140}, yuki::windows::TaskbarDockEdge::bottom},
            {{-60, 0, 0, 1080}, yuki::windows::TaskbarDockEdge::left},
            {{1920, 0, 1980, 1080}, yuki::windows::TaskbarDockEdge::right}};
    test.check(std::all_of(
                   hiddenEdges.begin(),
                   hiddenEdges.end(),
                   [&autoHideTopology](const auto &entry) {
                       const LONG width = entry.first.right - entry.first.left;
                       const LONG height =
                           entry.first.bottom - entry.first.top;
                       const auto evaluated =
                           yuki::windows::EvaluateTaskbarCarrierGeometry(
                               entry.first,
                               RECT{0, 0, width, height},
                               TaskbarRegionKind::simpleRegion,
                               autoHideTopology);
                       return evaluated.succeeded() &&
                              !evaluated.hasCarrier &&
                              evaluated.edge == entry.second;
                   }),
               "fully hidden auto-hide observations retain all four structured edges");

    auto reservedBottom = autoHide;
    reservedBottom.workRect.bottom = 1040;
    test.check(yuki::windows::EvaluateTaskbarCarrierGeometry(
                   RECT{0, 1080, 1920, 1140},
                   RECT{0, 0, 1920, 60},
                   TaskbarRegionKind::simpleRegion,
                   std::vector{reservedBottom})
                       .status == TaskbarCarrierStatus::offscreenEdgeReserved,
               "a wholly hidden region cannot satisfy a work-area-reserved edge");
    auto otherEdgeReserved = autoHide;
    otherEdgeReserved.workRect.left = 48;
    test.check(yuki::windows::EvaluateTaskbarCarrierGeometry(
                   RECT{0, 1080, 1920, 1140},
                   RECT{0, 0, 1920, 60},
                   TaskbarRegionKind::simpleRegion,
                   std::vector{otherEdgeReserved})
                       .succeeded(),
               "a third-party appbar on another edge does not invalidate auto-hide proof");

    auto stackedUpper = autoHide;
    stackedUpper.stableKey = L"stacked-upper";
    auto stackedLower = MakeDisplay(
        L"stacked-lower", {0, 1080, 1920, 2160}, 96);
    stackedLower.id = yuki::DisplayId{3011};
    const std::vector stackedTopology{stackedUpper, stackedLower};
    test.check(yuki::windows::EvaluateTaskbarCarrierGeometry(
                   RECT{0, 1079, 1920, 1139},
                   RECT{0, 1, 1920, 60},
                   TaskbarRegionKind::simpleRegion,
                   stackedTopology)
                       .status == TaskbarCarrierStatus::multipleMonitors,
               "a region crossing an equal-width stacked seam cannot swap bottom ownership for top ownership");

    const TaskbarGeometryRecord insetRecord{
        false,
        observedOuter,
        TaskbarRegionKind::simpleRegion,
        {0, 12, 1080, 72},
        {-1080, 1536, 0, 1596},
        secondary.id,
        yuki::windows::TaskbarDockEdge::bottom,
        true};
    const TaskbarGeometryRecord fullRecord{
        false,
        observedOuter,
        TaskbarRegionKind::simpleRegion,
        {0, 0, 1080, 72},
        observedOuter,
        secondary.id,
        yuki::windows::TaskbarDockEdge::bottom,
        true};
    test.check(!yuki::windows::TaskbarGeometrySetsEqual(
                    std::vector{insetRecord}, std::vector{fullRecord}),
               "a region change with an unchanged outer taskbar rect invalidates the transaction");
    TaskbarGeometryRecord popupRecord = fullRecord;
    popupRecord.explicitlyVisibleAboveFullscreen = true;
    test.check(!yuki::windows::TaskbarGeometrySetsEqual(
                    std::vector{fullRecord}, std::vector{popupRecord}),
               "fullscreen popup evidence participates in the atomic taskbar epoch");
    TaskbarGeometryRecord snowSurfaceRecord = fullRecord;
    snowSurfaceRecord.snowSurfaceState =
        yuki::windows::TaskbarSnowSurfaceState::fixedVisible;
    test.check(!yuki::windows::TaskbarGeometrySetsEqual(
                    std::vector{fullRecord},
                    std::vector{snowSurfaceRecord}),
               "publishable snow-surface state participates in the atomic taskbar epoch");

    const yuki::windows::TaskbarFullscreenPopupEvidence completeEvidence{
        true, true, true, true, true, true};
    test.check(yuki::windows::IsExplicitTaskbarPopupAboveFullscreen(
                   completeEvidence),
               "complete auto-hide visibility and Z-order evidence proves a fullscreen popup");
    for (std::size_t missing = 0; missing < 6U; ++missing)
    {
        auto incomplete = completeEvidence;
        bool *facts[] = {&incomplete.autoHideRegistered,
                         &incomplete.shellWindowVisible,
                         &incomplete.hasVisibleCarrier,
                         &incomplete.carrierFullyExposed,
                         &incomplete.foregroundCoversDisplay,
                         &incomplete.taskbarAboveForeground};
        *facts[missing] = false;
        test.check(!yuki::windows::IsExplicitTaskbarPopupAboveFullscreen(
                        incomplete),
                   "missing native popup evidence remains conservative");
    }
    TaskbarGeometryRecord primaryRecord = fullRecord;
    primaryRecord.primary = true;
    const std::vector firstOrder{insetRecord, primaryRecord};
    const std::vector reverseOrder{primaryRecord, insetRecord};
    test.check(yuki::windows::TaskbarGeometrySetsEqual(firstOrder, reverseOrder),
               "taskbar geometry epoch comparison is order independent");

    auto primaryDisplay = MakeDisplay(L"primary-owner", {0, 0, 1920, 1080},
                                      96, true);
    primaryDisplay.id = yuki::DisplayId{3020};
    auto secondaryDisplay =
        MakeDisplay(L"secondary-owner", {1920, 0, 3840, 1080}, 96);
    secondaryDisplay.id = yuki::DisplayId{3021};
    const std::vector ownerTopology{primaryDisplay, secondaryDisplay};
    const auto makeGeometry = [](bool primary,
                                 RECT outer,
                                 RECT local,
                                 const auto &topology) {
        const auto carrier = yuki::windows::EvaluateTaskbarCarrierGeometry(
            outer, local, TaskbarRegionKind::simpleRegion, topology);
        return TaskbarGeometryRecord{
            primary,
            outer,
            TaskbarRegionKind::simpleRegion,
            local,
            carrier.effectiveRect,
            carrier.displayId,
            carrier.edge,
            carrier.hasCarrier};
    };
    const TaskbarGeometryRecord secondaryBottom = makeGeometry(
        false,
        RECT{1920, 1020, 3840, 1080},
        RECT{0, 0, 1920, 60},
        ownerTopology);
    test.check(!yuki::windows::ValidateTaskbarGeometryObservation(
                    std::vector{secondaryBottom, secondaryBottom},
                    ownerTopology)
                    .succeeded(),
               "duplicate same-class taskbar carriers reject the observation");

    const TaskbarGeometryRecord primaryBottom = makeGeometry(
        true,
        RECT{0, 1020, 1920, 1080},
        RECT{0, 0, 1920, 60},
        ownerTopology);
    TaskbarGeometryRecord secondaryOnPrimary = primaryBottom;
    secondaryOnPrimary.primary = false;
    test.check(!yuki::windows::ValidateTaskbarGeometryObservation(
                    std::vector{primaryBottom, secondaryOnPrimary},
                    ownerTopology)
                    .succeeded(),
               "different Shell classes cannot duplicate one effective carrier");

    auto cloneOwner = primaryDisplay;
    cloneOwner.id = yuki::DisplayId{3022};
    cloneOwner.primary = false;
    TaskbarGeometryRecord cloneEffective = primaryBottom;
    cloneEffective.primary = false;
    cloneEffective.displayId = cloneOwner.id;
    test.check(yuki::windows::ValidateTaskbarGeometryObservation(
                   std::vector{secondaryOnPrimary, cloneEffective},
                   std::vector{primaryDisplay, cloneOwner})
                       .status ==
                   TaskbarCarrierStatus::duplicateEffectiveCarrier,
               "identical effective carriers are rejected even when display IDs differ");

    const TaskbarGeometryRecord sameEffectiveFromDifferentOuter = makeGeometry(
        false,
        RECT{1920, 1000, 3840, 1080},
        RECT{0, 40, 1920, 80},
        ownerTopology);
    test.check(!yuki::windows::ValidateTaskbarGeometryObservation(
                    std::vector{secondaryBottom,
                                sameEffectiveFromDifferentOuter},
                    ownerTopology)
                    .succeeded(),
               "different outer windows cannot map to the same effective carrier");

    const TaskbarGeometryRecord thickerSecondaryBottom = makeGeometry(
        false,
        RECT{1920, 1000, 3840, 1080},
        RECT{0, 0, 1920, 80},
        ownerTopology);
    test.check(!yuki::windows::ValidateTaskbarGeometryObservation(
                    std::vector{secondaryBottom, thickerSecondaryBottom},
                    ownerTopology)
                    .succeeded(),
               "one display edge cannot have two distinct Shell carriers");

    const TaskbarGeometryRecord secondaryRight = makeGeometry(
        false,
        RECT{3780, 0, 3840, 1080},
        RECT{0, 0, 60, 1080},
        ownerTopology);
    test.check(yuki::windows::ValidateTaskbarGeometryObservation(
                   std::vector{secondaryBottom, secondaryRight}, ownerTopology)
                       .status ==
                   TaskbarCarrierStatus::duplicateDisplayRecord,
               "one logical display cannot publish taskbars on two different edges");

    TaskbarGeometryRecord primaryOnSecondary = secondaryBottom;
    primaryOnSecondary.primary = true;
    test.check(yuki::windows::ValidateTaskbarGeometryObservation(
                   std::vector{primaryOnSecondary}, ownerTopology)
                       .status == TaskbarCarrierStatus::invalidPrimaryOwner,
               "Shell_TrayWnd must be owned by the current primary display");

    const TaskbarGeometryRecord primaryLeft = makeGeometry(
        true,
        RECT{0, 0, 60, 1080},
        RECT{0, 0, 60, 1080},
        ownerTopology);
    test.check(yuki::windows::ValidateTaskbarGeometryObservation(
                   std::vector{primaryBottom, primaryLeft}, ownerTopology)
                       .status == TaskbarCarrierStatus::duplicatePrimary,
               "one observation cannot contain two primary Shell owners");
    test.check(yuki::windows::ValidateTaskbarGeometryObservation(
                   std::vector{primaryBottom, secondaryBottom}, ownerTopology)
                   .succeeded(),
               "distinct primary and secondary display edges form a valid observation");

    const TaskbarGeometryRecord hiddenRecord{
        true,
        {0, 1079, 1920, 1139},
        TaskbarRegionKind::simpleRegion,
        {0, 1, 1920, 60},
        {},
        autoHide.id,
        yuki::windows::TaskbarDockEdge::bottom,
        false};
    test.check(yuki::windows::ValidateTaskbarGeometryObservation(
                   std::vector{hiddenRecord}, autoHideTopology)
                   .succeeded(),
               "a no-carrier auto-hide row remains a valid non-empty raw observation");
    TaskbarGeometryRecord impossiblePopup = hiddenRecord;
    impossiblePopup.explicitlyVisibleAboveFullscreen = true;
    test.check(!yuki::windows::ValidateTaskbarGeometryObservation(
                    std::vector{impossiblePopup}, autoHideTopology)
                    .succeeded(),
               "fullscreen popup evidence cannot exist without a visible carrier");
}

void TestTaskbarFullscreenExposure(TestContext &test)
{
    using yuki::windows::TaskbarAutoHideRegistrationState;
    using yuki::windows::TaskbarDockEdge;
    using yuki::windows::TaskbarExposureState;
    using yuki::windows::TaskbarGeometryRecord;
    using yuki::windows::TaskbarRegionKind;
    using yuki::windows::TaskbarSnowSurfaceState;

    auto display = MakeDisplay(
        L"popup-secondary", {-1080, -324, 0, 1596}, 144, false);
    display.id = yuki::DisplayId{4100};

    const auto makeRecord = [&display](TaskbarDockEdge edge,
                                       RECT effective) {
        const bool horizontal = edge == TaskbarDockEdge::top ||
            edge == TaskbarDockEdge::bottom;
        const RECT local = horizontal ? RECT{0, 0, 1080, 60}
                                      : RECT{0, 0, 60, 1920};
        RECT outer = effective;
        switch (edge)
        {
        case TaskbarDockEdge::top:
            outer.top = effective.bottom - 60;
            break;
        case TaskbarDockEdge::bottom:
            outer.bottom = effective.top + 60;
            break;
        case TaskbarDockEdge::left:
            outer.left = effective.right - 60;
            break;
        case TaskbarDockEdge::right:
            outer.right = effective.left + 60;
            break;
        case TaskbarDockEdge::none:
            break;
        }
        return TaskbarGeometryRecord{false,
                                     outer,
                                     TaskbarRegionKind::simpleRegion,
                                     local,
                                     effective,
                                     display.id,
                                     edge,
                                     true,
                                     false};
    };
    const auto exposure = [&display](const TaskbarGeometryRecord &record) {
        return yuki::windows::EvaluateTaskbarFullscreenExposure(record,
                                                                 display);
    };

    const std::array edgeCases{
        std::tuple{TaskbarDockEdge::bottom,
                   RECT{-1080, 1536, 0, 1596},
                   RECT{-1080, 1595, 0, 1596},
                   RECT{-1080, 1594, 0, 1596},
                   RECT{-1080, 1566, 0, 1596},
                   RECT{-1080, 1537, 0, 1596},
                   RECT{-1080, 1538, 0, 1596}},
        std::tuple{TaskbarDockEdge::top,
                   RECT{-1080, -324, 0, -264},
                   RECT{-1080, -324, 0, -323},
                   RECT{-1080, -324, 0, -322},
                   RECT{-1080, -324, 0, -294},
                   RECT{-1080, -324, 0, -265},
                   RECT{-1080, -324, 0, -266}},
        std::tuple{TaskbarDockEdge::left,
                   RECT{-1080, -324, -1020, 1596},
                   RECT{-1080, -324, -1079, 1596},
                   RECT{-1080, -324, -1078, 1596},
                   RECT{-1080, -324, -1050, 1596},
                   RECT{-1080, -324, -1021, 1596},
                   RECT{-1080, -324, -1022, 1596}},
        std::tuple{TaskbarDockEdge::right,
                   RECT{-60, -324, 0, 1596},
                   RECT{-1, -324, 0, 1596},
                   RECT{-2, -324, 0, 1596},
                   RECT{-30, -324, 0, 1596},
                   RECT{-59, -324, 0, 1596},
                   RECT{-58, -324, 0, 1596}}};

    for (const auto &[edge,
                      full,
                      onePixel,
                      twoPixels,
                      partial,
                      roundedOne,
                      roundedTwo] :
         edgeCases)
    {
        const auto fullExposure = exposure(makeRecord(edge, full));
        const auto onePixelExposure = exposure(makeRecord(edge, onePixel));
        const auto twoPixelExposure = exposure(makeRecord(edge, twoPixels));
        const auto partialExposure = exposure(makeRecord(edge, partial));
        const auto roundedOneExposure = exposure(makeRecord(edge, roundedOne));
        const auto roundedTwoExposure = exposure(makeRecord(edge, roundedTwo));
        const auto snowSurface = [](TaskbarAutoHideRegistrationState state,
                                    const auto &geometry) {
            return yuki::windows::ClassifyTaskbarSnowSurface(
                state,
                true,
                geometry.fullyExposed());
        };
        test.check(fullExposure.fullyExposed() &&
                       fullExposure.nominalThicknessPixels == 60 &&
                       fullExposure.visibleThicknessPixels == 60,
                   "each dock edge accepts a completely exposed taskbar");
        test.check(onePixelExposure.state ==
                           TaskbarExposureState::hiddenWakeStrip &&
                       twoPixelExposure.state ==
                           TaskbarExposureState::hiddenWakeStrip,
                   "one- and two-pixel auto-hide wake strips are never popups");
        test.check(partialExposure.state ==
                       TaskbarExposureState::transitional,
                   "a partially expanded taskbar remains transitional");
        test.check(roundedOneExposure.fullyExposed() &&
                       roundedOneExposure.visibleThicknessPixels == 59 &&
                       roundedTwoExposure.fullyExposed() &&
                       roundedTwoExposure.visibleThicknessPixels == 58,
                   "one or two physical pixels of rounding loss are accepted");
        test.check(snowSurface(
                       TaskbarAutoHideRegistrationState::registeredAutoHide,
                       fullExposure) ==
                       TaskbarSnowSurfaceState::autoHideFullyExposed &&
                       snowSurface(
                           TaskbarAutoHideRegistrationState::
                               registeredAutoHide,
                           onePixelExposure) ==
                           TaskbarSnowSurfaceState::unavailable &&
                       snowSurface(
                           TaskbarAutoHideRegistrationState::
                               registeredAutoHide,
                           twoPixelExposure) ==
                           TaskbarSnowSurfaceState::unavailable &&
                       snowSurface(
                           TaskbarAutoHideRegistrationState::
                               registeredAutoHide,
                           partialExposure) ==
                           TaskbarSnowSurfaceState::unavailable,
                   "auto-hide wake strips and transition geometry never publish a snow carrier on any dock edge");
        test.check(snowSurface(TaskbarAutoHideRegistrationState::fixed,
                               fullExposure) ==
                       TaskbarSnowSurfaceState::fixedVisible &&
                       snowSurface(TaskbarAutoHideRegistrationState::fixed,
                                   partialExposure) ==
                           TaskbarSnowSurfaceState::unavailable &&
                       snowSurface(TaskbarAutoHideRegistrationState::unknown,
                                   fullExposure) ==
                           TaskbarSnowSurfaceState::unavailable,
                   "only a fully exposed proven fixed taskbar publishes fixed snow while AppBar uncertainty stays conservative");
    }

    const auto bottomThreePixelsShort = makeRecord(
        TaskbarDockEdge::bottom, {-1080, 1539, 0, 1596});
    test.check(exposure(bottomThreePixelsShort).state ==
                   TaskbarExposureState::transitional,
               "three missing physical pixels exceed the exposure tolerance");

    auto wrongDisplay = display;
    wrongDisplay.id = yuki::DisplayId{4101};
    test.check(yuki::windows::EvaluateTaskbarFullscreenExposure(
                   makeRecord(TaskbarDockEdge::bottom,
                              {-1080, 1536, 0, 1596}),
                   wrongDisplay)
                   .state == TaskbarExposureState::invalid,
               "popup exposure cannot cross DisplayId ownership");
    test.check(yuki::windows::EvaluateTaskbarFullscreenExposure(
                   makeRecord(TaskbarDockEdge::bottom,
                              {-1080, 1537, 0, 1596}),
                   display,
                   3)
                   .state == TaskbarExposureState::invalid,
               "the public seam cannot relax exposure beyond two physical pixels");

    const auto isPopup = [&display](const TaskbarGeometryRecord &record) {
        const auto expanded =
            yuki::windows::EvaluateTaskbarFullscreenExposure(record, display);
        return yuki::windows::IsExplicitTaskbarPopupAboveFullscreen(
            {true, true, record.hasCarrier, expanded.fullyExposed(), true, true});
    };
    const auto hidden = makeRecord(
        TaskbarDockEdge::bottom, {-1080, 1595, 0, 1596});
    const auto expanded = makeRecord(
        TaskbarDockEdge::bottom, {-1080, 1536, 0, 1596});
    test.check(!isPopup(hidden) && isPopup(expanded) && !isPopup(hidden),
               "hidden-expanded-hidden native geometry proves a 0-1-0 popup transition");

    auto invalidWakePopup = hidden;
    invalidWakePopup.explicitlyVisibleAboveFullscreen = true;
    invalidWakePopup.snowSurfaceState =
        TaskbarSnowSurfaceState::autoHideFullyExposed;
    auto invalidTransitionPopup = bottomThreePixelsShort;
    invalidTransitionPopup.explicitlyVisibleAboveFullscreen = true;
    invalidTransitionPopup.snowSurfaceState =
        TaskbarSnowSurfaceState::autoHideFullyExposed;
    auto validRoundedPopup = makeRecord(
        TaskbarDockEdge::bottom, {-1080, 1538, 0, 1596});
    validRoundedPopup.explicitlyVisibleAboveFullscreen = true;
    validRoundedPopup.snowSurfaceState =
        TaskbarSnowSurfaceState::autoHideFullyExposed;
    test.check(!yuki::windows::ValidateTaskbarGeometryObservation(
                    std::vector{invalidWakePopup}, std::vector{display})
                    .succeeded() &&
                   !yuki::windows::ValidateTaskbarGeometryObservation(
                    std::vector{invalidTransitionPopup},
                    std::vector{display})
                    .succeeded() &&
                   yuki::windows::ValidateTaskbarGeometryObservation(
                    std::vector{validRoundedPopup}, std::vector{display})
                    .succeeded(),
               "the atomic taskbar boundary rejects wake/transition popup bits and accepts proven exposure");

    const yuki::windows::TaskbarFullscreenPopupEvidence completeEvidence{
        true, true, true, true, true, true};
    test.check(yuki::windows::IsExplicitTaskbarPopupAboveFullscreen(
                   completeEvidence),
               "all six native facts are required for a fullscreen popup");
    for (std::size_t missing = 0; missing < 6U; ++missing)
    {
        auto incomplete = completeEvidence;
        bool *facts[] = {&incomplete.autoHideRegistered,
                         &incomplete.shellWindowVisible,
                         &incomplete.hasVisibleCarrier,
                         &incomplete.carrierFullyExposed,
                         &incomplete.foregroundCoversDisplay,
                         &incomplete.taskbarAboveForeground};
        *facts[missing] = false;
        test.check(!yuki::windows::IsExplicitTaskbarPopupAboveFullscreen(
                        incomplete),
                   "missing any popup evidence fact remains conservative");
    }
}

void TestShellTaskbarImplicitRegion(TestContext &test)
{
    using yuki::windows::TaskbarCarrierStatus;
    using yuki::windows::TaskbarDockEdge;
    using yuki::windows::TaskbarExposureState;
    using yuki::windows::TaskbarGeometryRecord;
    using yuki::windows::TaskbarRegionKind;

    const RECT bottomOuter{-1600, -60, 0, 0};
    const auto implicit = yuki::windows::ResolveShellTaskbarRegion(
        bottomOuter, ERROR, std::nullopt, true, true);
    test.check(implicit.succeeded() &&
                   implicit.kind == TaskbarRegionKind::implicitRectangle &&
                   implicit.localRegionRect.left == 0 &&
                   implicit.localRegionRect.top == 0 &&
                   implicit.localRegionRect.right == 1600 &&
                   implicit.localRegionRect.bottom == 60,
               "GetWindowRgn ERROR on a healthy trusted Shell observation resolves to the whole implicit local rectangle");

    const auto realFailure = yuki::windows::ResolveShellTaskbarRegion(
        bottomOuter, ERROR, std::nullopt, true, false);
    const auto untrustedWindow = yuki::windows::ResolveShellTaskbarRegion(
        bottomOuter, ERROR, std::nullopt, false, true);
    const auto missingSimpleBounds =
        yuki::windows::ResolveShellTaskbarRegion(
            bottomOuter, SIMPLEREGION, std::nullopt, true, true);
    const auto anomalousNativeResult =
        yuki::windows::ResolveShellTaskbarRegion(
            bottomOuter, 99, std::nullopt, true, true);
    test.check(!realFailure.succeeded() &&
                   realFailure.status == TaskbarCarrierStatus::regionError &&
                   !untrustedWindow.succeeded() &&
                   untrustedWindow.status ==
                       TaskbarCarrierStatus::regionError &&
                   !missingSimpleBounds.succeeded() &&
                   !anomalousNativeResult.succeeded(),
               "Region allocation, bounds, cleanup, and anomalous native failures cannot use the implicit rectangle path");

    const RECT nativeBounds{0, 4, 1600, 60};
    const auto simple = yuki::windows::ResolveShellTaskbarRegion(
        bottomOuter, SIMPLEREGION, nativeBounds, true, true);
    const auto nullRegion = yuki::windows::ResolveShellTaskbarRegion(
        bottomOuter, NULLREGION, std::nullopt, true, true);
    const auto complexRegion = yuki::windows::ResolveShellTaskbarRegion(
        bottomOuter, COMPLEXREGION, std::nullopt, true, true);
    test.check(simple.succeeded() &&
                   simple.kind == TaskbarRegionKind::simpleRegion &&
                   simple.localRegionRect.left == nativeBounds.left &&
                   simple.localRegionRect.top == nativeBounds.top &&
                   simple.localRegionRect.right == nativeBounds.right &&
                   simple.localRegionRect.bottom == nativeBounds.bottom &&
                   nullRegion.succeeded() &&
                   nullRegion.kind == TaskbarRegionKind::nullRegion &&
                   complexRegion.succeeded() &&
                   complexRegion.kind == TaskbarRegionKind::complexRegion,
               "native SIMPLE, NULL, and COMPLEX classifications remain distinct from the implicit Shell rectangle");

    const auto invalidOuter = yuki::windows::ResolveShellTaskbarRegion(
        RECT{0, 0, 0, 60}, ERROR, std::nullopt, true, true);
    const auto overflowOuter = yuki::windows::ResolveShellTaskbarRegion(
        RECT{(std::numeric_limits<LONG>::min)(),
             0,
             (std::numeric_limits<LONG>::max)(),
             60},
        ERROR,
        std::nullopt,
        true,
        true);
    test.check(invalidOuter.status == TaskbarCarrierStatus::invalidOuter &&
                   overflowOuter.status == TaskbarCarrierStatus::invalidOuter,
               "implicit local synthesis rejects empty and overflowing Shell outer rectangles");

    auto display = MakeDisplay(L"implicit-negative", {-1600, -900, 0, 0},
                               144, true);
    display.id = yuki::DisplayId{4200};
    const std::vector topology{display};
    struct EdgeCase
    {
        TaskbarDockEdge edge;
        RECT            expanded;
        RECT            wakeStrip;
        RECT            transitional;
    };
    const std::array edges{
        EdgeCase{TaskbarDockEdge::top,
                 {-1600, -900, 0, -840},
                 {-1600, -958, 0, -898},
                 {-1600, -930, 0, -870}},
        EdgeCase{TaskbarDockEdge::bottom,
                 {-1600, -60, 0, 0},
                 {-1600, -2, 0, 58},
                 {-1600, -30, 0, 30}},
        EdgeCase{TaskbarDockEdge::left,
                 {-1600, -900, -1540, 0},
                 {-1658, -900, -1598, 0},
                 {-1630, -900, -1570, 0}},
        EdgeCase{TaskbarDockEdge::right,
                 {-60, -900, 0, 0},
                 {-2, -900, 58, 0},
                 {-30, -900, 30, 0}}};

    for (const EdgeCase &edgeCase : edges)
    {
        const auto makeRecord = [&](RECT outer) {
            const auto region = yuki::windows::ResolveShellTaskbarRegion(
                outer, ERROR, std::nullopt, true, true);
            const auto carrier = yuki::windows::EvaluateTaskbarCarrierGeometry(
                outer, region.localRegionRect, region.kind, topology);
            return TaskbarGeometryRecord{true,
                                         outer,
                                         region.kind,
                                         region.localRegionRect,
                                         carrier.effectiveRect,
                                         carrier.displayId,
                                         carrier.edge,
                                         carrier.hasCarrier,
                                         false};
        };
        const TaskbarGeometryRecord hidden = makeRecord(edgeCase.wakeStrip);
        const TaskbarGeometryRecord expanded = makeRecord(edgeCase.expanded);
        const TaskbarGeometryRecord transitional =
            makeRecord(edgeCase.transitional);
        const auto hiddenExposure =
            yuki::windows::EvaluateTaskbarFullscreenExposure(hidden, display);
        const auto expandedExposure =
            yuki::windows::EvaluateTaskbarFullscreenExposure(expanded,
                                                               display);
        const auto transitionalExposure =
            yuki::windows::EvaluateTaskbarFullscreenExposure(transitional,
                                                               display);
        test.check(hidden.edge == edgeCase.edge && hidden.hasCarrier &&
                       hiddenExposure.state ==
                           TaskbarExposureState::hiddenWakeStrip &&
                       expanded.edge == edgeCase.edge &&
                       expandedExposure.fullyExposed() &&
                       transitional.edge == edgeCase.edge &&
                       transitionalExposure.state ==
                           TaskbarExposureState::transitional,
                   "implicit Shell geometry preserves wake, expanded, and transitional exposure on every negative-coordinate dock edge");

        const auto popup = [&](const TaskbarGeometryRecord &record) {
            const auto exposure =
                yuki::windows::EvaluateTaskbarFullscreenExposure(record,
                                                                   display);
            return yuki::windows::IsExplicitTaskbarPopupAboveFullscreen(
                {true,
                 true,
                 record.hasCarrier,
                 exposure.fullyExposed(),
                 true,
                 true});
        };
        test.check(!popup(hidden) && popup(expanded) && !popup(hidden),
                   "implicit Shell hidden-expanded-hidden geometry produces a bounded 0-1-0 fullscreen popup transition");
    }

    test.check(yuki::windows::EvaluateTaskbarCarrierGeometry(
                   bottomOuter,
                   RECT{0, 4, 1600, 60},
                   TaskbarRegionKind::implicitRectangle,
                   topology)
                       .status == TaskbarCarrierStatus::invalidObservation &&
                   yuki::windows::EvaluateTaskbarCarrierGeometry(
                       bottomOuter,
                       RECT{0, 0, 1600, 60},
                       TaskbarRegionKind::error,
                       topology)
                           .status == TaskbarCarrierStatus::regionError,
               "callers cannot fake an inset implicit rectangle or turn a real Region error into a carrier");

    const auto implicitCarrier =
        yuki::windows::EvaluateTaskbarCarrierGeometry(
            bottomOuter,
            implicit.localRegionRect,
            implicit.kind,
            topology);
    const TaskbarGeometryRecord implicitRecord{true,
                                                bottomOuter,
                                                implicit.kind,
                                                implicit.localRegionRect,
                                                implicitCarrier.effectiveRect,
                                                implicitCarrier.displayId,
                                                implicitCarrier.edge,
                                                implicitCarrier.hasCarrier,
                                                false};
    TaskbarGeometryRecord nativeRecord = implicitRecord;
    nativeRecord.regionKind = TaskbarRegionKind::simpleRegion;
    test.check(implicitCarrier.succeeded() &&
                   yuki::windows::ValidateTaskbarGeometryObservation(
                       std::vector{implicitRecord}, topology)
                       .succeeded() &&
                   !yuki::windows::TaskbarGeometrySetsEqual(
                       std::vector{implicitRecord},
                       std::vector{nativeRecord}),
               "implicit Region origin participates in validation and the atomic taskbar epoch");
}

void TestWindowsPlatformContracts(TestContext &test)
{
    using namespace yuki::windows;

    WindowsLogger logger;
    OverlayWindowHost overlayHost;
    WindowsOverlayBackendAdapter overlayAdapter(overlayHost, logger);
    yuki::platform::IOverlayBackend &overlay = overlayAdapter;
    const yuki::AppRuntime runtime;
    const yuki::WindowSceneSnapshot windowScene;
    test.check(overlay.areAllFullscreenOverlaysCleared(windowScene, true) &&
                   overlay.renderAll(runtime, windowScene, false),
               "overlay contract renders and clears an empty host");
    overlay.discardDeviceResources();
    overlay.destroyAll();

    TrayAndPowerMonitor monitor;
    const std::filesystem::path noSettingsFile;
    WindowsSystemServicesAdapter systemAdapter(monitor, noSettingsFile);
    yuki::platform::ISystemServices &system = systemAdapter;
    test.check(system.loadSettings() == yuki::AppSettings{} &&
                   !system.saveSettings(yuki::AppSettings{}) &&
                   !system.isSessionLocked(),
               "system contract delegates settings and session state");
    (void)monitor.handleSessionChange(WTS_SESSION_LOCK);
    test.check(system.isSessionLocked() && !system.openExternalUrl({}),
               "system contract observes session changes and rejects an empty URL");

    WindowsAppHost app;
    WindowsConsoleShellAdapter consoleAdapter(app);
    yuki::platform::IConsoleShell &console = consoleAdapter;
    test.check(!console.openOrFocusConsole(),
               "console contract requires a running Windows controller");
    console.notifyUpdateChecking();
    console.notifyUpdateResult(true, "v2.3.0", "Update available.");
    console.closeConsoleWithoutRollback();

    WindowsDesktopSceneBackendAdapter desktopAdapter(app);
    yuki::platform::IDesktopSceneBackend &desktop = desktopAdapter;
    const auto capture = desktop.captureScene(1234);
    test.check(capture.desktop.timestampNanoseconds == 1234 &&
                   capture.desktop.displays.size() == desktop.displayCount() &&
                   capture.windowScene == desktop.windowSceneSnapshot() &&
                   !capture.topologyRefreshInFlight && !desktop.refreshTopology(true),
               "desktop contract projects the host snapshot and requires a controller for refresh");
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
    if (!live.succeeded)
        std::cerr << "live enumeration error=" << live.error << '\n';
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

void TestWallpaperBackdropDetector(TestContext &test)
{
    const std::array<std::uint8_t, 16> whitePixels = {
        255, 255, 255, 255, 255, 255, 255, 255,
        255, 255, 255, 255, 255, 255, 255, 255};
    const float whiteLum =
        yuki::windows::ComputeBgraLuminance(whitePixels.data(), 4U);
    test.check(NearlyEqual(whiteLum, 1.0f, 0.005f) &&
                   yuki::windows::IsLightBackdropLuminance(whiteLum),
               "pure white BGRA pixels classify as light backdrop");

    const std::array<std::uint8_t, 16> blackPixels = {};
    const float blackLum =
        yuki::windows::ComputeBgraLuminance(blackPixels.data(), 4U);
    test.check(NearlyEqual(blackLum, 0.0f, 0.005f) &&
                   !yuki::windows::IsLightBackdropLuminance(blackLum),
               "pure black BGRA pixels classify as dark backdrop");

    const std::array<std::uint8_t, 16> navyPixels = {
        0x30, 0x20, 0x15, 0xFF, 0x30, 0x20, 0x15, 0xFF,
        0x30, 0x20, 0x15, 0xFF, 0x30, 0x20, 0x15, 0xFF};
    const float navyLum =
        yuki::windows::ComputeBgraLuminance(navyPixels.data(), 4U);
    test.check(navyLum < 0.2f &&
                   !yuki::windows::IsLightBackdropLuminance(navyLum),
               "twilight navy BGRA pixels classify as dark backdrop");

    const auto sample = yuki::windows::DetectDesktopWallpaperBackdrop();
    test.check(std::isfinite(sample.luminance) && sample.luminance >= 0.0f &&
                   sample.luminance <= 1.0f,
               "live wallpaper backdrop detector returns finite normalized luminance");
}

}  // namespace

int main()
{
    TestContext test;
    TestCoordinatesAndHalfOpenOwnership(test);
    TestDedupAndTopologyDiff(test);
    TestNativeEnumerationCommitIsAtomic(test);
    TestRollbackStateClassification(test);
    TestDisplayConfigSnapshotMergeIsAtomic(test);
    TestSourceAndFallbackIdentityContinuity(test);
    TestStableIdHistoryIsBounded(test);
    TestTransitions(test);
    TestTaskbarTopologyCoherence(test);
    TestTaskbarRegionGeometry(test);
    TestTaskbarFullscreenExposure(test);
    TestShellTaskbarImplicitRegion(test);
    TestWindowsPlatformContracts(test);
    TestWallpaperBackdropDetector(test);
    TestLiveEnumeration(test);
    return test.finish();
}
