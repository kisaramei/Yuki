#include "LegacySceneAdapter.h"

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
}  // namespace

int main()
{
    TestContext test;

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
    yuki::windows::LegacySceneAdapter offscreenAdapter;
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

    yuki::WindowFragment primaryWindow;
    primaryWindow.id            = {41};
    primaryWindow.displayId     = primaryDisplay->id;
    primaryWindow.frameLocal    = {100.0f, 200.0f, 900.0f, 700.0f};
    primaryWindow.coverageLocal = primaryWindow.frameLocal;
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

    yuki::windows::LegacySceneAdapter adapter;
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

    yuki::windows::LegacySceneAdapter suppressionAdapter;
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
                   fallback.windowStates.empty(),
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

    return test.finish();
}
