#include "DesktopSceneProjector.h"
#include "yuki/runtime/SuspendPolicy.h"
#include "yuki/update/ReleaseUpdatePolicy.h"

#include <algorithm>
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
                      << " Windows scene adapter checks\n";
            return 1;
        }
        std::cout << "PASS: " << checks_
                  << " Windows scene adapter checks\n";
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

[[nodiscard]] bool NearlyEqual(yuki::Rect lhs, yuki::Rect rhs)
{
    return NearlyEqual(lhs.left, rhs.left) &&
           NearlyEqual(lhs.top, rhs.top) &&
           NearlyEqual(lhs.right, rhs.right) &&
           NearlyEqual(lhs.bottom, rhs.bottom);
}

[[nodiscard]] yuki::windows::NativeDisplayRecord MakeDisplay(
    std::wstring stableKey,
    RECT         monitorRect,
    UINT         dpi,
    bool         primary)
{
    const yuki::SceneUnit scale =
        static_cast<yuki::SceneUnit>(dpi) / 96.0f;
    yuki::windows::NativeDisplayRecord display;
    display.stableKey  = stableKey;
    display.deviceName = std::move(stableKey);
    display.monitorRect = monitorRect;
    display.workRect    = monitorRect;
    display.dpi         = dpi;
    display.scale       = scale;
    display.logicalSize = {
        static_cast<yuki::SceneUnit>(monitorRect.right - monitorRect.left) /
            scale,
        static_cast<yuki::SceneUnit>(monitorRect.bottom - monitorRect.top) /
            scale};
    display.primary = primary;
    return display;
}

[[nodiscard]] const yuki::windows::NativeDisplayRecord *FindDisplay(
    const yuki::windows::DisplayRegistry &registry,
    std::wstring_view                    key)
{
    const auto found = std::find_if(
        registry.records().begin(),
        registry.records().end(),
        [key](const yuki::windows::NativeDisplayRecord &display) {
            return display.stableKey == key;
        });
    return found == registry.records().end() ? nullptr : &*found;
}

[[nodiscard]] std::vector<const yuki::CarrierSurface *> CarriersFor(
    const yuki::DesktopSnapshot &snapshot,
    yuki::DisplayId             displayId)
{
    std::vector<const yuki::CarrierSurface *> carriers;
    for (const yuki::CarrierSurface &carrier : snapshot.carriers)
    {
        if (carrier.displayId == displayId)
            carriers.push_back(&carrier);
    }
    return carriers;
}

[[nodiscard]] std::size_t CountCarrierId(
    const yuki::DesktopSnapshot &snapshot,
    yuki::CarrierId             carrierId)
{
    return static_cast<std::size_t>(std::count_if(
        snapshot.carriers.begin(),
        snapshot.carriers.end(),
        [carrierId](const yuki::CarrierSurface &carrier) {
            return carrier.id == carrierId;
        }));
}

[[nodiscard]] const yuki::WindowSnowSupportSnapshot *FindWindowSnowSupport(
    const yuki::DesktopSnapshot &snapshot,
    yuki::WindowId              windowId,
    yuki::DisplayId             displayId)
{
    const auto found = std::find_if(
        snapshot.windowSnowSupports.begin(),
        snapshot.windowSnowSupports.end(),
        [windowId, displayId](const auto &support) {
            return support.windowId == windowId &&
                   support.displayId == displayId;
        });
    return found == snapshot.windowSnowSupports.end() ? nullptr : &*found;
}
}  // namespace

void TestPhysicalSupportAndMotion(TestContext &test)
{
    yuki::windows::DisplayRegistry registry;
    static_cast<void>(registry.reconcile({
        MakeDisplay(L"motion", RECT{0, 0, 1000, 800}, 96U, true)}));
    const auto displayId = registry.records().front().id;
    yuki::windows::NativeWindowSceneInput rear;
    rear.id = {301};
    rear.desktopBoundsPixels = {100.0f, 300.0f, 900.0f, 700.0f};
    rear.zOrder = 1;
    rear.role = yuki::WindowRole::application;
    yuki::windows::NativeWindowSceneInput front = rear;
    front.id = {302};
    front.desktopBoundsPixels = {300.0f, 200.0f, 700.0f, 350.0f};
    front.zOrder = 0;
    yuki::windows::DesktopSceneProjector adapter;
    const auto build = [&](std::vector<yuki::windows::NativeWindowSceneInput> windows) {
        yuki::windows::WindowSceneCapture capture;
        capture.health = yuki::SnapshotHealth::healthy;
        capture.enumerationSucceeded = true;
        capture.windows = std::move(windows);
        return adapter.BuildSnapshot(
            registry, yuki::windows::BuildWindowSceneSnapshot(registry, capture),
            {}, POINT{}, false, 1);
    };
    const auto partial = build({front, rear});
    const auto rearId = yuki::windows::MakeWindowTopCarrierId(rear.id, displayId);
    std::vector<const yuki::CarrierSurface *> rearSpans;
    for (const auto &carrier : partial.carriers)
    {
        if (carrier.id == rearId)
            rearSpans.push_back(&carrier);
    }
    const auto support = FindWindowSnowSupport(partial, rear.id, displayId);
    test.check(rearSpans.size() == 2U && support != nullptr &&
                   support->physicalHorizontal == yuki::Range{100.0f, 900.0f} &&
                   support->physicalTop == 300.0f &&
                   std::all_of(rearSpans.begin(), rearSpans.end(), [](const auto *c) {
                       return c->physicalHorizontal == yuki::Range{100.0f, 900.0f};
                   }),
               "partial occlusion retains one complete physical outline across both visible carriers");
    front.desktopBoundsPixels.bottom = 299.0f;
    const auto narrowGap = build({front, rear});
    test.check(std::any_of(narrowGap.carriers.begin(), narrowGap.carriers.end(),
                          [rearId](const auto &carrier) {
                              return carrier.id == rearId &&
                                  carrier.bounds.left == 300.0f &&
                                  carrier.bounds.right == 700.0f &&
                                  carrier.visibleHeightLimit == 1.0f;
                          }),
               "one-DIP clearance survives adaptation for exact snow clipping");
    rear.motionActive = true;
    const auto moving = build({front, rear});
    const auto movingSupport = FindWindowSnowSupport(moving, rear.id, displayId);
    test.check(movingSupport != nullptr && movingSupport->motionActive &&
                   movingSupport->state == yuki::WindowSnowSupportState::ineligible &&
                   movingSupport->physicalHorizontal == yuki::Range{100.0f, 900.0f} &&
                   CountCarrierId(moving, rearId) == 0U,
               "explicit native motion reaches an ineligible support fact and suppresses landing carriers");
    rear.motionActive = false;
    const auto stable = build({rear});
    const auto stableSupport = FindWindowSnowSupport(stable, rear.id, displayId);
    test.check(stableSupport != nullptr && !stableSupport->motionActive &&
                   stableSupport->state == yuki::WindowSnowSupportState::eligibleVisible &&
                   CountCarrierId(stable, rearId) == 1U,
               "stationary confirmation restores the same carrier identity");

    yuki::WindowFragment clipped;
    clipped.id = rear.id;
    clipped.displayId = displayId;
    clipped.frameLocal = rear.desktopBoundsPixels;
    clipped.coverageLocal = clipped.frameLocal;
    clipped.hasPhysicalTopEdge = true;
    clipped.visibleTopSpans = {{{0.0f, 1000.0f}, 17.0f}};
    yuki::DisplayWindowScene displayScene;
    displayScene.id = displayId;
    displayScene.fragments = {clipped};
    yuki::WindowSceneSnapshot oldSpanScene;
    oldSpanScene.health = yuki::SnapshotHealth::healthy;
    oldSpanScene.activeWindowIds = {rear.id};
    oldSpanScene.displays = {displayScene};
    const auto clippedSnapshot = adapter.BuildSnapshot(
        registry, oldSpanScene, {}, POINT{}, false, 2);
    const auto clippedCarrier = std::find_if(
        clippedSnapshot.carriers.begin(), clippedSnapshot.carriers.end(),
        [rearId](const auto &carrier) { return carrier.id == rearId; });
    test.check(clippedCarrier != clippedSnapshot.carriers.end() &&
                   clippedCarrier->bounds.left == 100.0f &&
                   clippedCarrier->bounds.right == 900.0f &&
                   clippedCarrier->visibleHeightLimit == 17.0f,
               "legacy wide spans are clipped to the physical owner edge before publication");

    // Regression: Windows 11 Snap Layouts / layered / tool / transparent overlays
    // spanning the upper screen during a window drag must NEVER enter windowOverhangs
    // (which drive DreamySnowRenderer's window cutout masks), while real opaque
    // application windows keep their windowOverhangs mask smoothly even during drag.
    yuki::windows::NativeWindowSceneInput snapBarOverlay;
    snapBarOverlay.id = {309};
    snapBarOverlay.desktopBoundsPixels = {0.0f, 0.0f, 1000.0f, 420.0f};
    snapBarOverlay.zOrder = 0;
    snapBarOverlay.role = yuki::WindowRole::tool;
    snapBarOverlay.occludesSnow = true;
    snapBarOverlay.canCarrySnow = false;
    snapBarOverlay.participatesInWindowMode = false;
    snapBarOverlay.accuracy = yuki::GeometryAccuracy::approximate;
    snapBarOverlay.approximationReason =
        yuki::ApproximationReason::toolWindow |
        yuki::ApproximationReason::layered;

    yuki::windows::NativeWindowSceneInput draggedApp = rear;
    draggedApp.motionActive = true;
    draggedApp.zOrder = 1;

    const auto dragWithSnapBar = build({snapBarOverlay, draggedApp});
    const bool snapBarMasked = std::any_of(
        dragWithSnapBar.windowOverhangs.begin(),
        dragWithSnapBar.windowOverhangs.end(),
        [&snapBarOverlay](const yuki::WindowOverhangRect &ov) {
            return ov.windowId == snapBarOverlay.id;
        });
    const bool draggedAppMasked = std::any_of(
        dragWithSnapBar.windowOverhangs.begin(),
        dragWithSnapBar.windowOverhangs.end(),
        [&draggedApp](const yuki::WindowOverhangRect &ov) {
            return ov.windowId == draggedApp.id;
        });
    test.check(!snapBarMasked && draggedAppMasked,
               "top-of-screen Snap Bar / non-application overlays never mask upper-screen snow while real dragged app windows stay masked");
}

void TestMultiMonitorFullscreenAndPowerPolicy(TestContext &test)
{
    yuki::WindowSceneSnapshot dualScene{};
    dualScene.health = yuki::SnapshotHealth::healthy;

    yuki::DisplayWindowScene primaryFs{};
    primaryFs.id   = yuki::DisplayId{1};
    primaryFs.mode = yuki::DisplaySceneMode::fullscreenGround;

    yuki::DisplayWindowScene secondaryNormal{};
    secondaryNormal.id   = yuki::DisplayId{2};
    secondaryNormal.mode = yuki::DisplaySceneMode::normal;

    dualScene.displays = {primaryFs, secondaryNormal};

    test.check(yuki::isDisplayFullscreenSuppressed(
                   yuki::DisplayId{1}, dualScene, true) &&
                   !yuki::isDisplayFullscreenSuppressed(
                       yuki::DisplayId{2}, dualScene, true),
               "multi-monitor fullscreen suppresses only the fullscreen display while secondary monitor keeps snowing");

    yuki::RuntimeSuspendInputs activeDual{};
    test.check(!yuki::shouldSuspendSnowSimulation(dualScene, activeDual) &&
                   !yuki::shouldIdleMainLoopCadence(dualScene, activeDual),
               "simulation and 60fps cadence stay active when at least one monitor is not fullscreen");

    test.check(!yuki::isDisplayFullscreenSuppressed(
                   yuki::DisplayId{1}, dualScene, false),
               "disabling pauseOnFullscreen allows snow over fullscreen displays");

    dualScene.displays[1].mode       = yuki::DisplaySceneMode::fullscreenGround;
    activeDual.allSuppressedCleared = false;
    test.check(yuki::shouldSuspendSnowSimulation(dualScene, activeDual) &&
                   !yuki::shouldIdleMainLoopCadence(dualScene, activeDual),
               "when all monitors enter fullscreen, cadence runs one clear pass before sleeping");

    activeDual.allSuppressedCleared = true;
    test.check(yuki::shouldIdleMainLoopCadence(dualScene, activeDual),
               "once all fullscreen overlays are cleared, main loop drops to zero-power idle cadence");

    dualScene.displays[0].mode = yuki::DisplaySceneMode::normal;
    dualScene.displays[1].mode = yuki::DisplaySceneMode::normal;
    yuki::RuntimeSuspendInputs lockedInputs{};
    lockedInputs.sessionLocked = true;
    test.check(yuki::shouldSuspendSnowSimulation(dualScene, lockedInputs) &&
                   yuki::shouldIdleMainLoopCadence(dualScene, lockedInputs),
               "session lock immediately suspends simulation and idles cadence");

    yuki::RuntimeSuspendInputs sleepInputs{};
    sleepInputs.displayPoweredOff = true;
    test.check(yuki::shouldSuspendSnowSimulation(dualScene, sleepInputs) &&
                   yuki::shouldIdleMainLoopCadence(dualScene, sleepInputs),
               "display power-off immediately suspends simulation and idles cadence");
}

int main()
{
    TestContext test;
    TestPhysicalSupportAndMotion(test);
    TestMultiMonitorFullscreenAndPowerPolicy(test);

    yuki::windows::DisplayRegistry registry;
    const auto secondary = MakeDisplay(
        L"secondary", RECT{-1920, -100, 0, 980}, 144U, false);
    const auto primary = MakeDisplay(
        L"primary", RECT{0, 0, 2560, 1440}, 120U, true);
    [[maybe_unused]] const yuki::windows::DisplayTopologyDiff initialDiff =
        registry.reconcile({secondary, primary});
    const yuki::windows::NativeDisplayRecord *secondaryDisplay =
        FindDisplay(registry, L"SECONDARY");
    const yuki::windows::NativeDisplayRecord *primaryDisplay =
        FindDisplay(registry, L"PRIMARY");
    test.check(secondaryDisplay != nullptr && primaryDisplay != nullptr,
               "synthetic mixed-DPI displays reconcile");
    if (secondaryDisplay == nullptr || primaryDisplay == nullptr)
        return test.finish();

    yuki::windows::WindowSceneCapture nativeCapture;
    nativeCapture.health = yuki::SnapshotHealth::healthy;
    nativeCapture.enumerationSucceeded = true;
    nativeCapture.workspaceVisibilityCapability =
        yuki::WorkspaceVisibilityCapability::available;
    yuki::windows::NativeWindowSceneInput spanningNative;
    spanningNative.id = {70};
    spanningNative.desktopBoundsPixels =
        {-150.0f, 150.0f, 250.0f, 600.0f};
    spanningNative.role = yuki::WindowRole::application;
    nativeCapture.windows.push_back(spanningNative);

    const auto projected = yuki::windows::ProjectNativeWindowScene(
        registry, nativeCapture.windows);
    const auto projectedSecondary = std::find_if(
        projected.begin(), projected.end(), [secondaryDisplay](const auto &w) {
            return w.id == yuki::WindowId{70} &&
                w.displayId == secondaryDisplay->id;
        });
    const auto projectedPrimary = std::find_if(
        projected.begin(), projected.end(), [primaryDisplay](const auto &w) {
            return w.id == yuki::WindowId{70} &&
                w.displayId == primaryDisplay->id;
        });
    test.check(projectedSecondary != projected.end() &&
                   projectedPrimary != projected.end() &&
                   NearlyEqual(projectedSecondary->frameLocal.left,
                               1180.0f) &&
                   NearlyEqual(projectedSecondary->coverageLocal.right,
                               1280.0f) &&
                   NearlyEqual(projectedPrimary->frameLocal.left, -120.0f) &&
                   NearlyEqual(projectedPrimary->coverageLocal.left, 0.0f),
               "Windows seam clips desktop pixels before independent 150/125% local projection");
    test.check(projectedSecondary != projected.end() &&
                   projectedPrimary != projected.end() &&
                   projectedSecondary->hasPhysicalTopEdge &&
                   projectedPrimary->hasPhysicalTopEdge &&
                   projectedSecondary->ownerTopRange01 ==
                       yuki::Range{0.0f, 0.375f} &&
                   projectedPrimary->ownerTopRange01 ==
                       yuki::Range{0.375f, 1.0f},
               "cross-display projection preserves physical-top provenance and normalized owner range");

    yuki::windows::NativeWindowSceneInput verticallyClipped = spanningNative;
    verticallyClipped.id = {71};
    verticallyClipped.desktopBoundsPixels =
        {-100.0f, -200.0f, 100.0f, 100.0f};
    const auto clippedScene = yuki::windows::BuildWindowSceneSnapshot(
        registry,
        yuki::windows::WindowSceneCapture{
            1,
            yuki::SnapshotHealth::healthy,
            {verticallyClipped},
            yuki::WorkspaceVisibilityCapability::available,
            true,
            false},
        {});
    bool inventedTop = false;
    for (const auto &display : clippedScene.displays)
    {
        for (const auto &fragment : display.fragments)
        {
            inventedTop = inventedTop || fragment.hasPhysicalTopEdge ||
                !fragment.visibleTopSpans.empty();
        }
    }
    test.check(!inventedTop,
               "negative-Y monitor clips never invent a physical owner top");

    yuki::windows::NativeWindowSceneInput oversized = spanningNative;
    oversized.id = {72};
    oversized.desktopBoundsPixels =
        {-2200.0f, -300.0f, 2800.0f, 1700.0f};
    yuki::windows::WindowSceneCapture oversizedCapture;
    oversizedCapture.health = yuki::SnapshotHealth::healthy;
    oversizedCapture.enumerationSucceeded = true;
    oversizedCapture.windows = {oversized};
    const auto oversizedScene =
        yuki::windows::BuildWindowSceneSnapshot(registry,
                                                oversizedCapture);
    test.check(oversizedScene.displays.size() == 2U &&
                   oversizedScene.displays[0].mode ==
                       yuki::DisplaySceneMode::fullscreenGround &&
                   oversizedScene.displays[1].mode ==
                       yuki::DisplaySceneMode::fullscreenGround,
               "oversized cross-screen frame is fullscreen on every display it truly covers");

    yuki::windows::NativeWindowSceneInput offscreen = spanningNative;
    offscreen.id = {73};
    offscreen.desktopBoundsPixels =
        {-8000.0f, -8000.0f, -7800.0f, -7700.0f};
    yuki::windows::WindowSceneCapture offscreenCapture;
    offscreenCapture.health = yuki::SnapshotHealth::healthy;
    offscreenCapture.enumerationSucceeded = true;
    offscreenCapture.windows = {offscreen};
    const auto offscreenScene = yuki::windows::BuildWindowSceneSnapshot(
        registry, offscreenCapture);
    yuki::windows::DesktopSceneProjector offscreenAdapter;
    const auto offscreenDesktop = offscreenAdapter.BuildSnapshot(
        registry, offscreenScene, {}, POINT{}, false, 1);
    test.check(offscreenScene.activeWindowIds ==
                       std::vector<yuki::WindowId>{{73}} &&
                   std::all_of(offscreenScene.displays.begin(),
                               offscreenScene.displays.end(),
                               [](const auto &display) {
                                   return display.fragments.empty();
                               }) &&
                   offscreenDesktop.windowStates ==
                       std::vector<yuki::WindowStateSnapshot>{
                           {{73}, yuki::WindowPresence::active}},
               "an offscreen live HWND retains active identity without manufacturing a display fragment");
    test.check(offscreenDesktop.windowSnowSupports.empty(),
               "an offscreen owner does not manufacture a per-display snow-support fact");

    yuki::windows::DesktopSceneProjector clippedAdapter;
    const auto clippedDesktop = clippedAdapter.BuildSnapshot(
        registry, clippedScene, {}, POINT{}, false, 1);
    const auto clippedPrimarySupport = FindWindowSnowSupport(
        clippedDesktop, verticallyClipped.id, primaryDisplay->id);
    const auto clippedSecondarySupport = FindWindowSnowSupport(
        clippedDesktop, verticallyClipped.id, secondaryDisplay->id);
    test.check(clippedPrimarySupport != nullptr &&
                   clippedSecondarySupport != nullptr &&
                   clippedPrimarySupport->state ==
                       yuki::WindowSnowSupportState::ineligible &&
                   clippedSecondarySupport->state ==
                       yuki::WindowSnowSupportState::ineligible,
               "a body-only display fragment without the physical owner top is explicitly ineligible rather than occluded");

    yuki::WindowFragment primaryWindow;
    primaryWindow.id            = {41};
    primaryWindow.displayId     = primaryDisplay->id;
    primaryWindow.frameLocal    = {100.0f, 200.0f, 900.0f, 700.0f};
    primaryWindow.coverageLocal = primaryWindow.frameLocal;
    primaryWindow.hasPhysicalTopEdge = true;
    primaryWindow.visibleTopSpans = {
        {{100.0f, 300.0f}, 400.0f},
        {{500.0f, 800.0f}, 250.0f}};

    yuki::WindowFragment nonCarrying = primaryWindow;
    nonCarrying.id = {42};
    nonCarrying.canCarrySnow = false;
    nonCarrying.visibleTopSpans = {{{300.0f, 500.0f}, 100.0f}};

    yuki::WindowFragment fullscreenWindow;
    fullscreenWindow.id            = {51};
    fullscreenWindow.displayId     = secondaryDisplay->id;
    fullscreenWindow.frameLocal    = {
        0.0f,
        0.0f,
        secondaryDisplay->logicalSize.width,
        secondaryDisplay->logicalSize.height};
    fullscreenWindow.coverageLocal = fullscreenWindow.frameLocal;
    fullscreenWindow.hasPhysicalTopEdge = true;
    fullscreenWindow.visibleTopSpans = {
        {{0.0f, secondaryDisplay->logicalSize.width}, 200.0f}};

    yuki::DisplayWindowScene primaryScene;
    primaryScene.id = primaryDisplay->id;
    primaryScene.mode = yuki::DisplaySceneMode::normal;
    primaryScene.fragments = {primaryWindow, nonCarrying};

    yuki::DisplayWindowScene secondaryScene;
    secondaryScene.id = secondaryDisplay->id;
    secondaryScene.mode = yuki::DisplaySceneMode::fullscreenGround;
    secondaryScene.fragments = {fullscreenWindow};

    yuki::WindowSceneSnapshot windowScene;
    windowScene.health = yuki::SnapshotHealth::healthy;
    windowScene.workspaceVisibilityCapability =
        yuki::WorkspaceVisibilityCapability::available;
    windowScene.activeWindowIds = {{41}, {42}, {51}};
    windowScene.workspaceHiddenWindowIds = {{61}, {61}};
    windowScene.displays = {primaryScene, secondaryScene};

    const std::vector<yuki::windows::SystemSceneObstacle> systemObstacles = {
        {1U,
         primaryDisplay->id,
         RECT{0, 1380, 2560, 1440},
         true},
        {1U,
         secondaryDisplay->id,
         RECT{-1920, 908, 0, 980},
         true},
        {0U,
         primaryDisplay->id,
         RECT{0, 0, 100, 100},
         true},
        {2U,
         yuki::DisplayId{9999U},
         RECT{0, 0, 100, 100},
         true}};

    yuki::windows::DesktopSceneProjector adapter;
    const yuki::DesktopSnapshot snapshot = adapter.BuildSnapshot(
        registry,
        windowScene,
        systemObstacles,
        POINT{100, 100},
        true,
        123456789);

    test.check(snapshot.revision == 1U &&
                   snapshot.timestampNanoseconds == 123456789,
               "adapter publishes one immutable revision and timestamp");
    test.check(snapshot.displays.size() == 2U,
               "adapter preserves the display topology");
    const auto primarySnapshotDisplay = std::find_if(
        snapshot.displays.begin(),
        snapshot.displays.end(),
        [primaryDisplay](const yuki::DisplaySnapshot &display) {
            return display.id == primaryDisplay->id;
        });
    const auto secondarySnapshotDisplay = std::find_if(
        snapshot.displays.begin(),
        snapshot.displays.end(),
        [secondaryDisplay](const yuki::DisplaySnapshot &display) {
            return display.id == secondaryDisplay->id;
        });
    test.check(primarySnapshotDisplay != snapshot.displays.end() &&
                   secondarySnapshotDisplay != snapshot.displays.end() &&
                   !primarySnapshotDisplay->windowCarriersSuppressed &&
                   secondarySnapshotDisplay->windowCarriersSuppressed,
               "window-carrier suppression is explicit and isolated per display mode");
    test.check(snapshot.windowObservationValid &&
                   snapshot.windowStates.size() == 4U &&
                   std::count_if(snapshot.windowStates.begin(),
                                 snapshot.windowStates.end(),
                                 [](const auto &state) {
                                     return state.id == yuki::WindowId{61} &&
                                         state.presence ==
                                             yuki::WindowPresence::workspaceHidden;
                                 }) == 1,
               "adapter publishes deduplicated active and workspace-hidden window identity state");
    const auto primaryWindowSupport = FindWindowSnowSupport(
        snapshot, primaryWindow.id, primaryDisplay->id);
    const auto nonCarryingSupport = FindWindowSnowSupport(
        snapshot, nonCarrying.id, primaryDisplay->id);
    const auto fullscreenWindowSupport = FindWindowSnowSupport(
        snapshot, fullscreenWindow.id, secondaryDisplay->id);
    test.check(snapshot.windowSnowSupports.size() == 3U &&
                   primaryWindowSupport != nullptr &&
                   primaryWindowSupport->state ==
                       yuki::WindowSnowSupportState::eligibleVisible &&
                   nonCarryingSupport != nullptr &&
                   nonCarryingSupport->state ==
                       yuki::WindowSnowSupportState::ineligible &&
                   fullscreenWindowSupport != nullptr &&
                   fullscreenWindowSupport->state ==
                       yuki::WindowSnowSupportState::eligibleSuppressed,
               "adapter publishes unique per-display visible, ineligible, and policy-suppressed window support facts");
    test.check(std::all_of(
                   snapshot.carriers.begin(),
                   snapshot.carriers.end(),
                   [&snapshot](const yuki::CarrierSurface &carrier) {
                       if (carrier.ownerWindowId.value == 0U)
                           return true;
                       const auto support = FindWindowSnowSupport(
                           snapshot,
                           carrier.ownerWindowId,
                           carrier.displayId);
                       return support != nullptr &&
                           support->state ==
                               yuki::WindowSnowSupportState::eligibleVisible;
                   }),
               "every published native window carrier has one matching eligible-visible pair fact");
    test.check(snapshot.pointer.valid &&
                   snapshot.pointer.displayId == primaryDisplay->id &&
                   NearlyEqual(snapshot.pointer.position.x, 80.0f) &&
                   NearlyEqual(snapshot.pointer.position.y, 80.0f),
               "pointer is converted to primary display-local DIP");

    const yuki::CarrierId windowCarrier =
        yuki::windows::MakeWindowTopCarrierId(primaryWindow.id,
                                               primaryDisplay->id);
    const yuki::CarrierId primarySystem =
        yuki::windows::MakeSystemCarrierId(primaryDisplay->id, 1U);
    const yuki::CarrierId primaryGround =
        yuki::windows::MakeScreenGroundCarrierId(primaryDisplay->id);
    const yuki::CarrierId secondaryGround =
        yuki::windows::MakeScreenGroundCarrierId(secondaryDisplay->id);
    test.check(windowCarrier.value != 0U &&
                   windowCarrier != primarySystem &&
                   windowCarrier != primaryGround &&
                   primarySystem != primaryGround &&
                   primaryGround != secondaryGround,
               "window, system, and per-display ground ID domains are distinct");
    test.check(CountCarrierId(snapshot, windowCarrier) == 2U,
               "disjoint spans from one window share one stable top CarrierId");

    const auto primaryCarriers = CarriersFor(snapshot, primaryDisplay->id);
    const auto secondaryCarriers = CarriersFor(snapshot,
                                                secondaryDisplay->id);
    test.check(primaryCarriers.size() == 4U,
               "normal display publishes system, two window spans, and ground");
    test.check(secondaryCarriers.size() == 1U &&
                   secondaryCarriers.front()->id == secondaryGround,
               "fullscreen display suppresses unproven taskbar/window tops and keeps only ground");
    test.check(CountCarrierId(
                   snapshot,
                   yuki::windows::MakeWindowTopCarrierId(
                       fullscreenWindow.id, secondaryDisplay->id)) == 0U,
               "fullscreen-ground never publishes a normal window carrier");
    test.check(CountCarrierId(
                   snapshot,
                   yuki::windows::MakeWindowTopCarrierId(
                       nonCarrying.id, primaryDisplay->id)) == 0U,
               "non-carrying occluder does not become a landing carrier");

    const auto firstWindowSpan = std::find_if(
        snapshot.carriers.begin(),
        snapshot.carriers.end(),
        [windowCarrier](const yuki::CarrierSurface &carrier) {
            return carrier.id == windowCarrier &&
                   NearlyEqual(carrier.bounds.left, 100.0f);
        });
    const auto secondWindowSpan = std::find_if(
        snapshot.carriers.begin(),
        snapshot.carriers.end(),
        [windowCarrier](const yuki::CarrierSurface &carrier) {
            return carrier.id == windowCarrier &&
                   NearlyEqual(carrier.bounds.left, 500.0f);
        });
    test.check(firstWindowSpan != snapshot.carriers.end() &&
                   NearlyEqual(firstWindowSpan->bounds.left, 100.0f) &&
                   NearlyEqual(firstWindowSpan->bounds.top, 200.0f) &&
                   NearlyEqual(firstWindowSpan->bounds.right, 300.0f) &&
                   firstWindowSpan->bounds.bottom ==
                       std::nextafter(200.0f,
                                      primaryDisplay->logicalSize.height),
               "first visible top span becomes only a flat landing surface");
    test.check(secondWindowSpan != snapshot.carriers.end() &&
                   NearlyEqual(secondWindowSpan->bounds.left, 500.0f) &&
                   NearlyEqual(secondWindowSpan->bounds.top, 200.0f) &&
                   NearlyEqual(secondWindowSpan->bounds.right, 800.0f) &&
                   secondWindowSpan->bounds.bottom ==
                       std::nextafter(200.0f,
                                      primaryDisplay->logicalSize.height),
               "second visible top span does not restore a full window rectangle");
    test.check(firstWindowSpan != snapshot.carriers.end() &&
                   secondWindowSpan != snapshot.carriers.end() &&
                   firstWindowSpan->ownerWindowId == primaryWindow.id &&
                   secondWindowSpan->ownerWindowId == primaryWindow.id,
               "normal window carriers retain their live owner identity for reversible suppression");

    const auto primarySystemCarrier = std::find_if(
        snapshot.carriers.begin(),
        snapshot.carriers.end(),
        [primarySystem](const yuki::CarrierSurface &carrier) {
            return carrier.id == primarySystem;
        });
    test.check(primarySystemCarrier != snapshot.carriers.end() &&
                   NearlyEqual(primarySystemCarrier->bounds,
                               {0.0f, 1104.0f, 2048.0f, 1152.0f}),
               "trusted taskbar pixels convert with the owning display DPI");
    const auto initialPrimaryGroundCarrier = std::find_if(
        snapshot.carriers.begin(),
        snapshot.carriers.end(),
        [primaryGround](const yuki::CarrierSurface &carrier) {
            return carrier.id == primaryGround;
        });
    test.check(primarySystemCarrier != snapshot.carriers.end() &&
                   initialPrimaryGroundCarrier != snapshot.carriers.end() &&
                   primarySystemCarrier->id !=
                       initialPrimaryGroundCarrier->id &&
                   primarySystemCarrier->ownerWindowId.value == 0U &&
                   initialPrimaryGroundCarrier->ownerWindowId.value == 0U,
               "fixed taskbar and screen ground remain independent supports without continuity migration");
    const yuki::CarrierId secondarySystem =
        yuki::windows::MakeSystemCarrierId(secondaryDisplay->id, 1U);
    const auto secondarySystemCarrier = std::find_if(
        snapshot.carriers.begin(),
        snapshot.carriers.end(),
        [secondarySystem](const yuki::CarrierSurface &carrier) {
            return carrier.id == secondarySystem;
        });
    test.check(secondarySystemCarrier == snapshot.carriers.end(),
               "fullscreen scene cannot treat a generic taskbar observation as a proven popup");

    std::vector<yuki::windows::SystemSceneObstacle> popupSystem =
        systemObstacles;
    yuki::windows::TaskbarGeometryRecord expandedTaskbar{
        false,
        RECT{-1920, 908, 0, 980},
        yuki::windows::TaskbarRegionKind::simpleRegion,
        RECT{0, 0, 1920, 72},
        RECT{-1920, 908, 0, 980},
        secondaryDisplay->id,
        yuki::windows::TaskbarDockEdge::bottom,
        true,
        false};
    const auto provePopup = [secondaryDisplay](
                                const yuki::windows::TaskbarGeometryRecord
                                    &geometry) {
        const auto exposure =
            yuki::windows::EvaluateTaskbarFullscreenExposure(
                geometry, *secondaryDisplay);
        return yuki::windows::IsExplicitTaskbarPopupAboveFullscreen(
            {true,
             true,
             geometry.hasCarrier,
             exposure.fullyExposed(),
             true,
             true});
    };
    popupSystem[1].explicitlyVisibleAboveFullscreen =
        provePopup(expandedTaskbar);
    const yuki::DesktopSnapshot popupSnapshot = adapter.BuildSnapshot(
        registry,
        windowScene,
        popupSystem,
        POINT{},
        false,
        123456790);
    test.check(CountCarrierId(popupSnapshot, secondarySystem) == 1U &&
                   CountCarrierId(
                       popupSnapshot,
                       yuki::windows::MakeWindowTopCarrierId(
                           fullscreenWindow.id, secondaryDisplay->id)) == 0U,
               "fullscreen-ground publishes only an explicitly proven auto-hide taskbar popup plus ground");
    const auto popupSecondarySystem = std::find_if(
        popupSnapshot.carriers.begin(),
        popupSnapshot.carriers.end(),
        [secondarySystem](const yuki::CarrierSurface &carrier) {
            return carrier.id == secondarySystem;
        });
    const auto popupSecondaryGround = std::find_if(
        popupSnapshot.carriers.begin(),
        popupSnapshot.carriers.end(),
        [secondaryGround](const yuki::CarrierSurface &carrier) {
            return carrier.id == secondaryGround;
        });
    test.check(popupSecondarySystem != popupSnapshot.carriers.end() &&
                   popupSecondaryGround != popupSnapshot.carriers.end() &&
                   popupSecondarySystem->id != popupSecondaryGround->id &&
                   popupSecondarySystem->ownerWindowId.value == 0U &&
                   popupSecondaryGround->ownerWindowId.value == 0U,
               "expanded auto-hide taskbar and permanent ground remain independent landing supports");
    test.check(CountCarrierId(popupSnapshot, primarySystem) == 1U,
               "a proven secondary popup does not alter the normal primary display system carrier");

    yuki::windows::TaskbarGeometryRecord hiddenWakeStrip = expandedTaskbar;
    hiddenWakeStrip.outerRect = {-1920, 978, 0, 1050};
    hiddenWakeStrip.effectiveCarrierRect = {-1920, 978, 0, 980};
    std::vector<yuki::windows::SystemSceneObstacle> hiddenSystem =
        popupSystem;
    hiddenSystem[1].desktopRect = hiddenWakeStrip.effectiveCarrierRect;
    hiddenSystem[1].explicitlyVisibleAboveFullscreen =
        provePopup(hiddenWakeStrip);
    const yuki::DesktopSnapshot hiddenAgain = adapter.BuildSnapshot(
        registry,
        windowScene,
        hiddenSystem,
        POINT{},
        false,
        123456791);
    test.check(CountCarrierId(hiddenAgain, secondarySystem) == 0U,
               "popup-to-hidden transition removes the fullscreen taskbar carrier on the next atomic snapshot");
    test.check(CountCarrierId(hiddenAgain, primarySystem) == 1U,
               "popup evidence is isolated by DisplayId and the normal primary remains unchanged");
    test.check(CountCarrierId(snapshot, secondarySystem) == 0U &&
                   CountCarrierId(popupSnapshot, secondarySystem) == 1U &&
                   CountCarrierId(hiddenAgain, secondarySystem) == 0U &&
                   CountCarrierId(snapshot, secondaryGround) == 1U &&
                   CountCarrierId(popupSnapshot, secondaryGround) == 1U &&
                   CountCarrierId(hiddenAgain, secondaryGround) == 1U,
               "hidden-expanded-hidden popup toggles only its independent System carrier while ground remains stable");

    yuki::windows::DesktopSceneProjector suppressionAdapter;
    yuki::WindowSceneSnapshot temporaryFullscreenScene = windowScene;
    temporaryFullscreenScene.displays[0].mode =
        yuki::DisplaySceneMode::fullscreenGround;
    const yuki::DesktopSnapshot suppressedWindows =
        suppressionAdapter.BuildSnapshot(registry,
                                         temporaryFullscreenScene,
                                         {},
                                         POINT{},
                                         false,
                                         1);
    const yuki::DesktopSnapshot restoredWindows =
        suppressionAdapter.BuildSnapshot(registry,
                                         windowScene,
                                         {},
                                         POINT{},
                                         false,
                                         2);
    const auto ownerRemainsActive = [](const yuki::DesktopSnapshot &candidate,
                                       yuki::WindowId owner) {
        return std::any_of(candidate.windowStates.begin(),
                           candidate.windowStates.end(),
                           [owner](const auto &state) {
                               return state.id == owner &&
                                   state.presence ==
                                       yuki::WindowPresence::active;
                           });
    };
    test.check(CountCarrierId(suppressedWindows, windowCarrier) == 0U &&
                   ownerRemainsActive(suppressedWindows, primaryWindow.id) &&
                   CountCarrierId(restoredWindows, windowCarrier) == 2U &&
                   ownerRemainsActive(restoredWindows, primaryWindow.id),
               "fullscreen helper suppresses window carriers by policy while preserving active owner identity for normal-mode restoration");

    yuki::WindowFragment exactTouchWindow = primaryWindow;
    exactTouchWindow.id = {90};
    exactTouchWindow.visibleTopSpans = {
        {{100.0f, 900.0f}, 100.0f}};
    const auto buildSingleWindowSnapshot =
        [&registry, primaryDisplay](
            yuki::windows::DesktopSceneProjector &supportAdapter,
            const yuki::WindowFragment       &fragment,
            std::int64_t                      timestamp) {
            yuki::DisplayWindowScene displayScene;
            displayScene.id = primaryDisplay->id;
            displayScene.mode = yuki::DisplaySceneMode::normal;
            displayScene.fragments = {fragment};
            yuki::WindowSceneSnapshot scene;
            scene.health = yuki::SnapshotHealth::healthy;
            scene.activeWindowIds = {fragment.id};
            scene.displays = {displayScene};
            return supportAdapter.BuildSnapshot(registry,
                                                scene,
                                                {},
                                                POINT{},
                                                false,
                                                timestamp);
        };
    yuki::windows::DesktopSceneProjector exactTouchAdapter;
    const yuki::DesktopSnapshot beforeExactTouch =
        buildSingleWindowSnapshot(exactTouchAdapter,
                                  exactTouchWindow,
                                  20);
    yuki::WindowFragment zeroHeightWindow = exactTouchWindow;
    zeroHeightWindow.visibleTopSpans = {
        {{100.0f, 500.0f}, 0.0f},
        {{500.0f, 900.0f}, 0.0f}};
    const yuki::DesktopSnapshot duringExactTouch =
        buildSingleWindowSnapshot(exactTouchAdapter,
                                  zeroHeightWindow,
                                  21);
    const yuki::DesktopSnapshot afterExactTouch =
        buildSingleWindowSnapshot(exactTouchAdapter,
                                  exactTouchWindow,
                                  22);
    const auto beforeExactTouchSupport = FindWindowSnowSupport(
        beforeExactTouch, exactTouchWindow.id, primaryDisplay->id);
    const auto duringExactTouchSupport = FindWindowSnowSupport(
        duringExactTouch, exactTouchWindow.id, primaryDisplay->id);
    const auto afterExactTouchSupport = FindWindowSnowSupport(
        afterExactTouch, exactTouchWindow.id, primaryDisplay->id);
    const yuki::CarrierId exactTouchCarrier =
        yuki::windows::MakeWindowTopCarrierId(exactTouchWindow.id,
                                               primaryDisplay->id);
    test.check(beforeExactTouchSupport != nullptr &&
                   beforeExactTouchSupport->state ==
                       yuki::WindowSnowSupportState::eligibleVisible &&
                   duringExactTouchSupport != nullptr &&
                   duringExactTouchSupport->state ==
                       yuki::WindowSnowSupportState::eligibleOccluded &&
                   afterExactTouchSupport != nullptr &&
                   afterExactTouchSupport->state ==
                       yuki::WindowSnowSupportState::eligibleVisible &&
                   CountCarrierId(beforeExactTouch,
                                  exactTouchCarrier) == 1U &&
                   CountCarrierId(duringExactTouch,
                                  exactTouchCarrier) == 0U &&
                   CountCarrierId(afterExactTouch,
                                  exactTouchCarrier) == 1U,
               "one exact owner/display pair transitions visible to valid zero-height occluded and back without becoming ineligible");

    yuki::WindowFragment negativeHeightWindow = exactTouchWindow;
    negativeHeightWindow.id = {91};
    negativeHeightWindow.visibleTopSpans = {
        {{100.0f, 900.0f}, -1.0f}};
    yuki::WindowFragment nanHeightWindow = exactTouchWindow;
    nanHeightWindow.id = {92};
    nanHeightWindow.visibleTopSpans = {
        {{100.0f, 900.0f},
         (std::numeric_limits<yuki::SceneUnit>::quiet_NaN)()}};
    yuki::WindowFragment badRangeWindow = exactTouchWindow;
    badRangeWindow.id = {93};
    badRangeWindow.visibleTopSpans = {
        {{900.0f, 100.0f}, 0.0f}};
    yuki::WindowFragment mixedMalformedWindow = exactTouchWindow;
    mixedMalformedWindow.id = {94};
    mixedMalformedWindow.visibleTopSpans = {
        {{100.0f, 500.0f}, 100.0f},
        {{500.0f, 900.0f}, -1.0f}};
    yuki::DisplayWindowScene malformedDisplayScene;
    malformedDisplayScene.id = primaryDisplay->id;
    malformedDisplayScene.mode = yuki::DisplaySceneMode::normal;
    malformedDisplayScene.fragments = {negativeHeightWindow,
                                       nanHeightWindow,
                                       badRangeWindow,
                                       mixedMalformedWindow};
    yuki::WindowSceneSnapshot malformedSpanScene;
    malformedSpanScene.health = yuki::SnapshotHealth::healthy;
    malformedSpanScene.activeWindowIds = {{91}, {92}, {93}, {94}};
    malformedSpanScene.displays = {malformedDisplayScene};
    const yuki::DesktopSnapshot malformedSpanSnapshot =
        exactTouchAdapter.BuildSnapshot(registry,
                                        malformedSpanScene,
                                        {},
                                        POINT{},
                                        false,
                                        23);
    const auto isIneligibleWithoutCarrier =
        [&malformedSpanSnapshot, primaryDisplay](yuki::WindowId id) {
            const auto support = FindWindowSnowSupport(
                malformedSpanSnapshot, id, primaryDisplay->id);
            return support != nullptr &&
                support->state ==
                    yuki::WindowSnowSupportState::ineligible &&
                CountCarrierId(
                    malformedSpanSnapshot,
                    yuki::windows::MakeWindowTopCarrierId(
                        id, primaryDisplay->id)) == 0U;
        };
    test.check(isIneligibleWithoutCarrier(negativeHeightWindow.id) &&
                   isIneligibleWithoutCarrier(nanHeightWindow.id) &&
                   isIneligibleWithoutCarrier(badRangeWindow.id) &&
                   isIneligibleWithoutCarrier(mixedMalformedWindow.id),
               "negative, NaN, reversed, or mixed malformed spans fail closed as ineligible instead of imitating zero-height occlusion");

    yuki::WindowFragment duplicateVisible = exactTouchWindow;
    duplicateVisible.id = {95};
    yuki::WindowFragment duplicateIneligible = duplicateVisible;
    duplicateIneligible.canCarrySnow = false;
    const auto buildDuplicatePairSnapshot =
        [&registry, primaryDisplay](
            yuki::windows::DesktopSceneProjector &supportAdapter,
            std::vector<yuki::WindowFragment> fragments,
            std::int64_t timestamp) {
            yuki::DisplayWindowScene displayScene;
            displayScene.id = primaryDisplay->id;
            displayScene.mode = yuki::DisplaySceneMode::normal;
            displayScene.fragments = std::move(fragments);
            yuki::WindowSceneSnapshot scene;
            scene.health = yuki::SnapshotHealth::healthy;
            scene.activeWindowIds = {{95}};
            scene.displays = {std::move(displayScene)};
            return supportAdapter.BuildSnapshot(registry,
                                                scene,
                                                {},
                                                POINT{},
                                                false,
                                                timestamp);
        };
    const yuki::DesktopSnapshot duplicateVisibleFirst =
        buildDuplicatePairSnapshot(exactTouchAdapter,
                                   {duplicateVisible,
                                    duplicateIneligible},
                                   24);
    const yuki::DesktopSnapshot duplicateIneligibleFirst =
        buildDuplicatePairSnapshot(exactTouchAdapter,
                                   {duplicateIneligible,
                                    duplicateVisible},
                                   25);
    const auto duplicatePairIsConservative =
        [primaryDisplay](const yuki::DesktopSnapshot &candidate) {
            const auto support = FindWindowSnowSupport(
                candidate, {95}, primaryDisplay->id);
            const auto factCount = std::count_if(
                candidate.windowSnowSupports.begin(),
                candidate.windowSnowSupports.end(),
                [primaryDisplay](const auto &fact) {
                    return fact.windowId == yuki::WindowId{95} &&
                        fact.displayId == primaryDisplay->id;
                });
            return factCount == 1 && support != nullptr &&
                support->state ==
                    yuki::WindowSnowSupportState::ineligible &&
                CountCarrierId(
                    candidate,
                    yuki::windows::MakeWindowTopCarrierId(
                        {95}, primaryDisplay->id)) == 0U;
        };
    test.check(duplicatePairIsConservative(duplicateVisibleFirst) &&
                   duplicatePairIsConservative(duplicateIneligibleFirst),
               "a conflicting duplicate pair normalizes to one ineligible fact and no carrier independent of fragment order");

    yuki::windows::NativeWindowSceneInput spanningRear;
    spanningRear.id = {80};
    spanningRear.desktopBoundsPixels =
        {-500.0f, 200.0f, 500.0f, 700.0f};
    spanningRear.zOrder = 1U;
    spanningRear.role = yuki::WindowRole::application;
    yuki::windows::NativeWindowSceneInput primaryOccluder;
    primaryOccluder.id = {81};
    primaryOccluder.desktopBoundsPixels =
        {0.0f, 150.0f, 500.0f, 450.0f};
    primaryOccluder.zOrder = 0U;
    primaryOccluder.role = yuki::WindowRole::application;

    yuki::windows::WindowSceneCapture spanningCapture;
    spanningCapture.health = yuki::SnapshotHealth::healthy;
    spanningCapture.enumerationSucceeded = true;
    spanningCapture.workspaceVisibilityCapability =
        yuki::WorkspaceVisibilityCapability::available;
    spanningCapture.windows = {primaryOccluder, spanningRear};
    const yuki::WindowSceneSnapshot spanningScene =
        yuki::windows::BuildWindowSceneSnapshot(registry, spanningCapture);
    yuki::windows::DesktopSceneProjector spanningAdapter;
    const yuki::DesktopSnapshot spanningSnapshot =
        spanningAdapter.BuildSnapshot(registry,
                                      spanningScene,
                                      {},
                                      POINT{},
                                      false,
                                      10);
    const auto rearPrimarySupport = FindWindowSnowSupport(
        spanningSnapshot, spanningRear.id, primaryDisplay->id);
    const auto rearSecondarySupport = FindWindowSnowSupport(
        spanningSnapshot, spanningRear.id, secondaryDisplay->id);
    const yuki::CarrierId rearPrimaryCarrier =
        yuki::windows::MakeWindowTopCarrierId(spanningRear.id,
                                               primaryDisplay->id);
    const yuki::CarrierId rearSecondaryCarrier =
        yuki::windows::MakeWindowTopCarrierId(spanningRear.id,
                                               secondaryDisplay->id);
    test.check(rearPrimarySupport != nullptr &&
                   rearPrimarySupport->state ==
                       yuki::WindowSnowSupportState::eligibleOccluded &&
                   rearSecondarySupport != nullptr &&
                   rearSecondarySupport->state ==
                       yuki::WindowSnowSupportState::eligibleVisible &&
                   CountCarrierId(spanningSnapshot, rearPrimaryCarrier) == 0U &&
                   CountCarrierId(spanningSnapshot,
                                  rearSecondaryCarrier) == 1U,
               "one spanning WindowId independently reports an occluded primary top and a visible secondary top");
    test.check(std::count_if(
                   spanningSnapshot.windowSnowSupports.begin(),
                   spanningSnapshot.windowSnowSupports.end(),
                   [&spanningRear](const auto &support) {
                       return support.windowId == spanningRear.id;
                   }) == 2,
               "spanning support facts remain unique by WindowId plus DisplayId");

    yuki::windows::NativeWindowSceneInput ineligibleRear = spanningRear;
    ineligibleRear.zOrder = 0U;
    ineligibleRear.role = yuki::WindowRole::tool;
    ineligibleRear.canCarrySnow = false;
    ineligibleRear.participatesInWindowMode = false;
    ineligibleRear.accuracy = yuki::GeometryAccuracy::approximate;
    ineligibleRear.approximationReason =
        yuki::ApproximationReason::layered |
        yuki::ApproximationReason::toolWindow |
        yuki::ApproximationReason::nonRectangular;
    yuki::windows::WindowSceneCapture ineligibleCapture = spanningCapture;
    ineligibleCapture.windows = {ineligibleRear};
    const yuki::WindowSceneSnapshot ineligibleScene =
        yuki::windows::BuildWindowSceneSnapshot(registry,
                                                ineligibleCapture);
    const yuki::DesktopSnapshot ineligibleSnapshot =
        spanningAdapter.BuildSnapshot(registry,
                                      ineligibleScene,
                                      {},
                                      POINT{},
                                      false,
                                      11);
    const auto ineligiblePrimary = FindWindowSnowSupport(
        ineligibleSnapshot, ineligibleRear.id, primaryDisplay->id);
    const auto ineligibleSecondary = FindWindowSnowSupport(
        ineligibleSnapshot, ineligibleRear.id, secondaryDisplay->id);
    test.check(ineligiblePrimary != nullptr &&
                   ineligibleSecondary != nullptr &&
                   ineligiblePrimary->state ==
                       yuki::WindowSnowSupportState::ineligible &&
                   ineligibleSecondary->state ==
                       yuki::WindowSnowSupportState::ineligible &&
                   CountCarrierId(ineligibleSnapshot,
                                  rearPrimaryCarrier) == 0U &&
                   CountCarrierId(ineligibleSnapshot,
                                  rearSecondaryCarrier) == 0U &&
                   ownerRemainsActive(ineligibleSnapshot,
                                      ineligibleRear.id),
               "an active layered/tool/complex transition is explicitly ineligible on both displays instead of looking transiently occluded");

    yuki::WindowSceneSnapshot normalSystemScene = windowScene;
    normalSystemScene.displays[1].mode = yuki::DisplaySceneMode::normal;
    normalSystemScene.displays[1].fragments.clear();
    const yuki::DesktopSnapshot normalSystemSnapshot = adapter.BuildSnapshot(
        registry,
        normalSystemScene,
        systemObstacles,
        POINT{},
        false,
        123456792);
    const auto mappedSecondarySystem = std::find_if(
        normalSystemSnapshot.carriers.begin(),
        normalSystemSnapshot.carriers.end(),
        [secondarySystem](const yuki::CarrierSurface &carrier) {
            return carrier.id == secondarySystem;
        });
    test.check(mappedSecondarySystem != normalSystemSnapshot.carriers.end() &&
                   NearlyEqual(mappedSecondarySystem->bounds,
                               {0.0f, 672.0f, 1280.0f, 720.0f}),
               "negative-desktop taskbar pixels use only secondary local DIP in normal mode");

    const auto primaryGroundCarrier = std::find_if(
        snapshot.carriers.begin(),
        snapshot.carriers.end(),
        [primaryGround](const yuki::CarrierSurface &carrier) {
            return carrier.id == primaryGround;
        });
    test.check(primaryGroundCarrier != snapshot.carriers.end() &&
                   primaryGroundCarrier->bounds.top <
                       primaryDisplay->logicalSize.height &&
                   primaryGroundCarrier->bounds.bottom ==
                       primaryDisplay->logicalSize.height &&
                   std::nextafter(primaryDisplay->logicalSize.height, 0.0f) ==
                       primaryGroundCarrier->bounds.top,
               "screen ground is the closest representable support to the display bottom");

    yuki::WindowSceneSnapshot failedScene = windowScene;
    failedScene.health = yuki::SnapshotHealth::failed;
    for (yuki::DisplayWindowScene &display : failedScene.displays)
        display.mode = yuki::DisplaySceneMode::groundFallback;
    const yuki::DesktopSnapshot fallback = adapter.BuildSnapshot(
        registry,
        failedScene,
        popupSystem,
        POINT{},
        false,
        223456789);
    test.check(fallback.revision == 5U && !fallback.pointer.valid,
               "later failed capture advances revision and clears invalid pointer");
    test.check(!fallback.windowObservationValid &&
                   fallback.windowStates.empty() &&
                   fallback.windowSnowSupports.empty(),
               "failed window capture never retires or republishes partial identity state");
    test.check(fallback.carriers.size() == 2U &&
                   CountCarrierId(fallback, windowCarrier) == 0U,
               "ground-fallback publishes only one screen ground per display");
    test.check(std::all_of(
                   fallback.displays.begin(),
                   fallback.displays.end(),
                   [](const yuki::DisplaySnapshot &display) {
                       return display.windowCarriersSuppressed;
                   }),
               "ground-fallback marks window carriers intentionally suppressed on every display");
    test.check(CountCarrierId(fallback, primarySystem) == 0U,
               "ground-fallback suppresses even a caller-supplied system carrier");
    test.check(CountCarrierId(fallback, primaryGround) == 1U &&
                   CountCarrierId(fallback, secondaryGround) == 1U,
               "ground identities remain stable across healthy and fallback snapshots");

    std::vector<yuki::windows::SystemSceneObstacle> movedSystem = {
        {1U,
         primaryDisplay->id,
         RECT{0, 1360, 2560, 1440},
         true}};
    const yuki::DesktopSnapshot moved = adapter.BuildSnapshot(
        registry,
        windowScene,
        movedSystem,
        POINT{},
        false,
        323456789);
    test.check(CountCarrierId(moved, primarySystem) == 1U,
               "system CarrierId remains stable when its rectangle moves");
    test.check(CountCarrierId(moved, windowCarrier) == 2U,
               "window CarrierId remains stable across complete scene rebuilds");

    const auto vCurrent = yuki::parseSemanticVersion("v2.2.0");
    const auto vHigher  = yuki::parseSemanticVersion("V2.3");
    const auto vPatch   = yuki::parseSemanticVersion("2.2.1-beta");
    const auto vInvalid = yuki::parseSemanticVersion("latest");
    test.check(vCurrent.has_value() && vHigher.has_value() &&
                   vPatch.has_value() && !vInvalid.has_value() &&
                   *vCurrent == yuki::SemanticVersion{2, 2, 0} &&
                   *vHigher == yuki::SemanticVersion{2, 3, 0} &&
                   *vPatch > *vCurrent && *vHigher > *vPatch,
               "parseSemanticVersion handles v/V prefixes, 2-part tags, and three-way SemVer ordering");

    constexpr std::string_view kGiteeReleaseJson =
        R"({"id":1434412,"tag_name":"v2.4.0","target_commitish":"master","name":"Yuki v2.4.0","body":"1. Taskbar minimize\r\n2. Dual-source update","author":{"id":8704721,"login":"kisarakira","name":"kisara","html_url":"https://gitee.com/kisarakira"},"assets":[{"browser_download_url":"https://gitee.com/kisarakira/Yuki/releases/download/v2.4.0/Yuki-Windows-x64-Portable.zip","name":"Yuki-Windows-x64-Portable.zip"}]})";
    const auto giteeParsed =
        yuki::parseReleaseJsonPayload(kGiteeReleaseJson);
    test.check(giteeParsed.has_value() && giteeParsed->tagName == "v2.4.0" &&
                   giteeParsed->version > *vCurrent &&
                   giteeParsed->title == "Yuki v2.4.0" &&
                   giteeParsed->htmlUrl.empty() &&
                   giteeParsed->notes == "1. Taskbar minimize\n2. Dual-source update",
               "parseReleaseJsonPayload extracts root Gitee API v5 fields without leaking nested author.html_url");

    const auto giteeCheck = yuki::checkDualSourceReleases(
        [](const char *host, const char *, void *) -> yuki::HttpFetchResponse {
            if (std::string_view(host) == "gitee.com")
                return {true, 200U, std::string(kGiteeReleaseJson)};
            return {false, 0U, {}};
        });
    test.check(giteeCheck.status == yuki::UpdateCheckStatus::updateAvailable &&
                   giteeCheck.downloadUrl ==
                       "https://gitee.com/kisarakira/Yuki/releases/tag/v2.4.0",
               "Gitee update result synthesizes the repository release tag URL instead of opening author.html_url");

    constexpr std::string_view kGitHubReleaseJson =
        R"({"html_url":"https://github.com/kisaramei/Yuki/releases/tag/v2.4.1","tag_name":"v2.4.1","name":"Release 2.4.1","body":"Zero-CRT portable release"})";
    const auto githubParsed =
        yuki::parseReleaseJsonPayload(kGitHubReleaseJson);
    test.check(githubParsed.has_value() &&
                   githubParsed->version ==
                       yuki::SemanticVersion{2, 4, 1} &&
                   githubParsed->htmlUrl ==
                       "https://github.com/kisaramei/Yuki/releases/tag/v2.4.1",
               "parseReleaseJsonPayload extracts GitHub REST API html_url and tag_name");

    return test.finish();
}
