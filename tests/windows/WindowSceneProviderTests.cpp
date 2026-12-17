#include "WindowSceneProvider.h"

#include <windows.h>
#include <dwmapi.h>

#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <span>
#include <string_view>
#include <vector>

namespace
{
using yuki::ApproximationReason;
using yuki::GeometryAccuracy;
using yuki::SnapshotHealth;
using yuki::WorkspaceVisibilityCapability;
using yuki::WindowRole;
using yuki::windows::ClassifyNativeWindow;
using yuki::windows::HasWindowSceneEventReason;
using yuki::windows::NativeWindowEvent;
using yuki::windows::NativeWindowEventKind;
using yuki::windows::NativeWindowObservation;
using yuki::windows::NativeWindowRegionKind;
using yuki::windows::NativeWindowSceneInput;
using yuki::windows::TaskbarEventRefreshGate;
using yuki::windows::WindowExclusionReason;
using yuki::windows::WindowIdentityObservation;
using yuki::windows::WindowIdentityRegistry;
using yuki::windows::WindowSceneEventReason;
using yuki::windows::WindowSceneProvider;
using yuki::windows::WindowSceneProviderLimits;
using yuki::windows::WindowSceneRefreshScheduler;

int g_checks = 0;
int g_failures = 0;

void Expect(bool condition, std::string_view message)
{
    ++g_checks;
    if (!condition)
    {
        ++g_failures;
        std::cerr << "FAIL: " << message << '\n';
    }
}

[[nodiscard]] bool HasReason(ApproximationReason value,
                             ApproximationReason reason) noexcept
{
    return (static_cast<std::uint32_t>(value) &
            static_cast<std::uint32_t>(reason)) != 0U;
}

[[nodiscard]] NativeWindowObservation MakeObservation(
    std::uint64_t token,
    std::uint32_t processId,
    std::uint64_t creationTime,
    std::uint32_t zOrder = 0)
{
    NativeWindowObservation result;
    result.identity.nativeToken = token;
    result.identity.processId = processId;
    result.identity.processCreationTime = creationTime;
    result.identity.processCreationTimeKnown = true;
    result.desktopBoundsPixels = {10.0F, 20.0F, 410.0F, 320.0F};
    result.zOrder = zOrder;
    return result;
}

void TestClassificationAndFiltering()
{
    constexpr std::uint32_t self = 77;
    NativeWindowObservation normal = MakeObservation(1, 10, 100);
    const auto normalClass = ClassifyNativeWindow(normal, self);
    Expect(normalClass.included, "normal application is included");
    Expect(normalClass.role == WindowRole::application,
           "normal application role");
    Expect(normalClass.occludesSnow && normalClass.canCarrySnow &&
               normalClass.participatesInWindowMode,
           "normal application has three independent roles");
    Expect(normalClass.accuracy == GeometryAccuracy::exact,
           "normal DWM rectangle is exact");

    auto visibilityUnknown = normal;
    visibilityUnknown.visibilityMetadataKnown = false;
    Expect(ClassifyNativeWindow(visibilityUnknown, self).exclusionReason ==
               WindowExclusionReason::visibilityUnknown,
           "unknown visibility is safely excluded");

    auto hidden = normal;
    hidden.visible = false;
    Expect(ClassifyNativeWindow(hidden, self).exclusionReason ==
               WindowExclusionReason::hidden,
           "hidden window is filtered");
    auto minimized = normal;
    minimized.minimized = true;
    Expect(ClassifyNativeWindow(minimized, self).exclusionReason ==
               WindowExclusionReason::minimized,
           "minimized window is filtered");
    auto cloaked = normal;
    cloaked.cloaked = true;
    Expect(ClassifyNativeWindow(cloaked, self).exclusionReason ==
               WindowExclusionReason::cloaked,
           "cloaked window is filtered");
    auto cloakUnknown = normal;
    cloakUnknown.cloakMetadataKnown = false;
    Expect(ClassifyNativeWindow(cloakUnknown, self).exclusionReason ==
               WindowExclusionReason::cloakUnknown,
           "unknown DWM cloak state is safely excluded");
    auto empty = normal;
    empty.desktopBoundsPixels.right = empty.desktopBoundsPixels.left;
    Expect(ClassifyNativeWindow(empty, self).exclusionReason ==
               WindowExclusionReason::invalidBounds,
           "empty bounds are filtered");
    auto own = normal;
    own.identity.processId = self;
    Expect(ClassifyNativeWindow(own, self).exclusionReason ==
               WindowExclusionReason::currentProcess,
           "all current-process windows are filtered by PID");
    auto ownWhitelisted = own;
    ownWhitelisted.explicitlyIncludedSelfWindow = true;
    const auto ownWhitelistedClass = ClassifyNativeWindow(ownWhitelisted, self);
    Expect(ownWhitelistedClass.included &&
               ownWhitelistedClass.role == WindowRole::application &&
               ownWhitelistedClass.occludesSnow &&
               ownWhitelistedClass.canCarrySnow,
           "explicitly included self-process window participates in occlusion and snow support");
    auto ignored = normal;
    ignored.explicitlyIgnored = true;
    Expect(ClassifyNativeWindow(ignored, self).exclusionReason ==
               WindowExclusionReason::explicitlyIgnored,
           "explicit native token is filtered");
    auto desktop = normal;
    desktop.desktopHost = true;
    Expect(ClassifyNativeWindow(desktop, self).exclusionReason ==
               WindowExclusionReason::desktopHost,
           "Progman/WorkerW classification is filtered");
    auto taskbar = normal;
    taskbar.taskbar = true;
    Expect(ClassifyNativeWindow(taskbar, self).exclusionReason ==
               WindowExclusionReason::taskbarOwnedByLegacyPath,
           "taskbar stays owned by readiness path");

    auto tool = normal;
    tool.toolWindow = true;
    const auto toolClass = ClassifyNativeWindow(tool, self);
    Expect(toolClass.included && toolClass.role == WindowRole::tool,
           "tool window remains a visible occluder");
    Expect(toolClass.occludesSnow && !toolClass.canCarrySnow &&
               !toolClass.participatesInWindowMode,
           "tool roles are conservative and independent");
    Expect(toolClass.accuracy == GeometryAccuracy::approximate &&
               HasReason(toolClass.approximationReason,
                         ApproximationReason::toolWindow),
           "tool classification is explicit approximate");

    auto layered = normal;
    layered.layered = true;
    const auto layeredClass = ClassifyNativeWindow(layered, self);
    Expect(layeredClass.occludesSnow && !layeredClass.canCarrySnow &&
               !layeredClass.participatesInWindowMode,
           "unknown layered alpha uses conservative occlusion only");
    Expect(HasReason(layeredClass.approximationReason,
                     ApproximationReason::layered),
           "layered reason is exposed");

    layered.alphaKnown = true;
    layered.alpha = 0;
    const auto zeroAlpha = ClassifyNativeWindow(layered, self);
    Expect(!zeroAlpha.occludesSnow && !zeroAlpha.canCarrySnow &&
               !zeroAlpha.participatesInWindowMode,
           "known alpha-zero window has no scene role");
    Expect(zeroAlpha.role == WindowRole::overlay &&
               HasReason(zeroAlpha.approximationReason,
                         ApproximationReason::transparent),
           "known alpha-zero reason is explicit");

    auto transparent = normal;
    transparent.transparent = true;
    const auto transparentClass = ClassifyNativeWindow(transparent, self);
    Expect(transparentClass.occludesSnow &&
               !transparentClass.canCarrySnow,
           "WS_EX_TRANSPARENT does not masquerade as alpha zero");
    Expect(HasReason(transparentClass.approximationReason,
                     ApproximationReason::transparent),
           "transparent style is approximate");

    auto menu = normal;
    menu.menu = true;
    const auto menuClass = ClassifyNativeWindow(menu, self);
    Expect(menuClass.role == WindowRole::menu && menuClass.occludesSnow &&
               !menuClass.canCarrySnow,
           "menu is short-lived occlusion only");
    Expect(HasReason(menuClass.approximationReason,
                     ApproximationReason::classificationHeuristic),
           "menu heuristic is reported");

    auto notification = normal;
    notification.notification = true;
    const auto notificationClass =
        ClassifyNativeWindow(notification, self);
    Expect(notificationClass.role == WindowRole::notification &&
               !notificationClass.canCarrySnow,
           "notification is not a carrier");

    auto simple = normal;
    simple.regionKind = NativeWindowRegionKind::simpleRectangle;
    const auto simpleClass = ClassifyNativeWindow(simple, self);
    Expect(simpleClass.included && simpleClass.occludesSnow &&
               simpleClass.canCarrySnow &&
               simpleClass.participatesInWindowMode,
           "an explicit SIMPLE region remains a rectangular carrier");

    auto shaped = normal;
    shaped.regionKind = NativeWindowRegionKind::complexShape;
    const auto shapedClass = ClassifyNativeWindow(shaped, self);
    Expect(shapedClass.occludesSnow && !shapedClass.canCarrySnow &&
               !shapedClass.participatesInWindowMode,
           "non-rectangular approximation is conservative");
    Expect(HasReason(shapedClass.approximationReason,
                     ApproximationReason::nonRectangular),
           "non-rectangular reason is exposed");

    auto emptyRegion = normal;
    emptyRegion.regionKind = NativeWindowRegionKind::empty;
    const auto emptyRegionClass = ClassifyNativeWindow(emptyRegion, self);
    Expect(!emptyRegionClass.included &&
               emptyRegionClass.exclusionReason ==
                   WindowExclusionReason::emptyRegion &&
               !emptyRegionClass.occludesSnow &&
               !emptyRegionClass.canCarrySnow &&
               !emptyRegionClass.participatesInWindowMode,
           "a NULLREGION has no occlusion, carrier, or fullscreen role");

    auto regionUnknown = normal;
    regionUnknown.regionKind = NativeWindowRegionKind::metadataUnknown;
    const auto regionUnknownClass =
        ClassifyNativeWindow(regionUnknown, self);
    Expect(regionUnknownClass.included && regionUnknownClass.occludesSnow &&
               !regionUnknownClass.canCarrySnow &&
               !regionUnknownClass.participatesInWindowMode &&
               regionUnknownClass.role == WindowRole::unknown,
           "an unknown Region query remains a conservative occluder only");

    auto fallbackBounds = normal;
    fallbackBounds.boundsFromDwm = false;
    const auto fallbackClass = ClassifyNativeWindow(fallbackBounds, self);
    Expect(fallbackClass.canCarrySnow &&
               fallbackClass.accuracy == GeometryAccuracy::approximate,
           "GetWindowRect fallback remains useful but approximate");
    Expect(HasReason(fallbackClass.approximationReason,
                     ApproximationReason::dwmBoundsUnavailable),
           "DWM fallback reason is exposed");

    auto classificationUnknown = normal;
    classificationUnknown.classificationMetadataKnown = false;
    const auto unknownClass =
        ClassifyNativeWindow(classificationUnknown, self);
    Expect(unknownClass.included && unknownClass.occludesSnow &&
               !unknownClass.canCarrySnow &&
               !unknownClass.participatesInWindowMode &&
               unknownClass.role == WindowRole::unknown,
           "unknown class/style/region remains conservative occlusion only");
    Expect(unknownClass.accuracy == GeometryAccuracy::approximate &&
               HasReason(unknownClass.approximationReason,
                         ApproximationReason::unknown),
           "unknown classification confidence is explicit");
}

void TestStableIdentityAndBounds()
{
    WindowIdentityRegistry registry(4);
    registry.beginEnumeration();
    const auto first = registry.assign({100, 7, 900, true});
    registry.finishEnumeration();
    registry.beginEnumeration();
    const auto repeated = registry.assign({100, 7, 900, true});
    registry.finishEnumeration();
    Expect(first.id == repeated.id,
           "continuous HWND+PID+creation tuple keeps WindowId");
    Expect(!first.approximate, "known process creation identity is exact");

    registry.beginEnumeration();
    const auto otherProcess = registry.assign({100, 8, 901, true});
    registry.finishEnumeration();
    Expect(otherProcess.id != first.id, "same token with new PID gets new ID");

    registry.beginEnumeration();
    const auto reusedProcess = registry.assign({100, 7, 999, true});
    registry.finishEnumeration();
    Expect(reusedProcess.id != first.id,
           "same HWND+PID with new process creation time gets new ID");

    WindowIdentityRegistry unknownRegistry(4);
    unknownRegistry.beginEnumeration();
    const auto unknown = unknownRegistry.assign({200, 9, 0, false});
    unknownRegistry.finishEnumeration();
    Expect(unknown.approximate &&
               unknown.approximationReason ==
                   ApproximationReason::identityUnverified,
           "inaccessible process identity degrades explicitly");
    unknownRegistry.beginEnumeration();
    const auto learned = unknownRegistry.assign({200, 9, 1234, true});
    unknownRegistry.finishEnumeration();
    Expect(learned.id == unknown.id,
           "later verification does not churn continuous identity");

    const NativeWindowEvent destroy{
        NativeWindowEventKind::destroy, 200, 9, 10};
    unknownRegistry.applyIdentityHints(std::span(&destroy, 1), false);
    unknownRegistry.beginEnumeration();
    const auto recreated = unknownRegistry.assign({200, 9, 1234, true});
    unknownRegistry.finishEnumeration();
    Expect(recreated.id != learned.id,
           "ordered destroy hint defeats HWND reuse");

    const NativeWindowEvent create{
        NativeWindowEventKind::create, 200, 9, 11};
    unknownRegistry.applyIdentityHints(std::span(&create, 1), false);
    unknownRegistry.beginEnumeration();
    const auto createdAgain = unknownRegistry.assign({200, 9, 1234, true});
    unknownRegistry.finishEnumeration();
    Expect(createdAgain.id != recreated.id,
           "ordered create hint also opens a new generation");

    WindowIdentityRegistry tokenWide(4);
    tokenWide.beginEnumeration();
    const auto tokenPid1 = tokenWide.assign({300, 1, 1, true});
    const auto tokenPid2 = tokenWide.assign({300, 2, 2, true});
    tokenWide.finishEnumeration();
    const NativeWindowEvent pidUnknownDestroy{
        NativeWindowEventKind::destroy, 300, 0, 12};
    tokenWide.applyIdentityHints(std::span(&pidUnknownDestroy, 1), false);
    tokenWide.beginEnumeration();
    const auto tokenPid1New = tokenWide.assign({300, 1, 1, true});
    const auto tokenPid2New = tokenWide.assign({300, 2, 2, true});
    tokenWide.finishEnumeration();
    Expect(tokenPid1New.id != tokenPid1.id &&
               tokenPid2New.id != tokenPid2.id,
           "hook hint without PID invalidates every binding for token");

    WindowIdentityRegistry bounded(2);
    bounded.beginEnumeration();
    static_cast<void>(bounded.assign({1, 1, 1, true}));
    static_cast<void>(bounded.assign({2, 2, 2, true}));
    static_cast<void>(bounded.assign({3, 3, 3, true}));
    bounded.finishEnumeration();
    Expect(bounded.size() == 2 && bounded.capacity() == 2,
           "identity history has a hard bound");
    Expect(bounded.capacityPressure(),
           "identity capacity pressure is observable");
    bounded.applyIdentityHints({}, true);
    Expect(bounded.size() == 0,
           "uncertain ordered hint history invalidates all bindings");
}

void TestCaptureAtomicityAndHealth()
{
    WindowSceneProvider provider({}, 999);
    const auto empty = provider.captureSynthetic({}, true);
    Expect(empty.enumerationSucceeded &&
               empty.health == SnapshotHealth::healthy &&
               empty.windows.empty(),
           "successful empty desktop is healthy, not capture failure");

    const NativeWindowObservation one = MakeObservation(1, 10, 100, 3);
    const auto failed = provider.captureSynthetic(
        std::span(&one, 1),
        false);
    Expect(!failed.enumerationSucceeded &&
               failed.health == SnapshotHealth::failed &&
               failed.windows.empty(),
           "failed enumeration rejects every partial observation atomically");
    Expect(failed.revision == empty.revision + 1,
           "failed capture still has monotonic revision");

    const auto success = provider.captureSynthetic(std::span(&one, 1), true);
    Expect(success.health == SnapshotHealth::healthy &&
               success.windows.size() == 1,
           "valid synthetic enumeration commits one input");
    if (!success.windows.empty())
    {
        const auto &window = success.windows.front();
        Expect(window.desktopBoundsPixels == one.desktopBoundsPixels &&
                   window.zOrder == 3,
               "capture preserves physical bounds and front-to-back Z");
        Expect(window.occludesSnow && window.canCarrySnow &&
                   window.participatesInWindowMode,
               "capture preserves independent classification roles");
    }

    const auto repeated = provider.captureSynthetic(std::span(&one, 1), true);
    Expect(repeated.windows.size() == 1 &&
               repeated.windows.front().id == success.windows.front().id,
           "full captures preserve stable identity");

    auto workspaceHidden = one;
    workspaceHidden.identity.nativeToken = 2;
    workspaceHidden.workspaceVisibilityKnown = true;
    workspaceHidden.workspaceHidden = true;
    workspaceHidden.visible = false;
    workspaceHidden.minimized = true;
    workspaceHidden.cloaked = true;
    WindowSceneProvider workspaceProvider({}, 999);
    const auto hiddenWorkspaceCapture = workspaceProvider.captureSynthetic(
        std::span(&workspaceHidden, 1),
        true,
        false,
        nullptr,
        WorkspaceVisibilityCapability::available);
    Expect(hiddenWorkspaceCapture.health == SnapshotHealth::healthy &&
               hiddenWorkspaceCapture.workspaceVisibilityCapability ==
                   WorkspaceVisibilityCapability::available &&
               hiddenWorkspaceCapture.windows.size() == 1U &&
               hiddenWorkspaceCapture.windows.front().workspaceHidden,
           "synthetic workspace capability keeps hidden identity for local projection filtering");

    const auto degradedWorkspaceCapture = workspaceProvider.captureSynthetic(
        std::span(&one, 1),
        true,
        true,
        nullptr,
        WorkspaceVisibilityCapability::degraded);
    Expect(degradedWorkspaceCapture.health == SnapshotHealth::degraded &&
               degradedWorkspaceCapture.workspaceVisibilityCapability ==
                   WorkspaceVisibilityCapability::degraded &&
               !degradedWorkspaceCapture.windows.front().workspaceHidden,
           "failed workspace query degrades capability and conservatively includes the window");

    const auto failedBetween = provider.captureSynthetic({}, false);
    const auto afterFailed = provider.captureSynthetic(std::span(&one, 1), true);
    Expect(failedBetween.health == SnapshotHealth::failed &&
               afterFailed.windows.front().id == repeated.windows.front().id,
           "failed full enumeration does not retire stable bindings");

    yuki::windows::WindowSceneRefreshRequest failedHintRequest;
    failedHintRequest.identityHints.push_back(
        {NativeWindowEventKind::destroy, 1, 10, 50});
    const auto failedWithHint = provider.captureSynthetic(
        {},
        false,
        false,
        &failedHintRequest);
    const auto afterFailedHint = provider.captureSynthetic(
        std::span(&one, 1),
        true);
    Expect(failedWithHint.health == SnapshotHealth::failed &&
               afterFailedHint.windows.front().id ==
                   afterFailed.windows.front().id,
           "failed enumeration does not partially commit identity hints");

    const auto absent = provider.captureSynthetic({}, true);
    Expect(absent.health == SnapshotHealth::healthy && absent.windows.empty(),
           "successful empty reconcile retires absent native bindings");
    const auto reusedAfterAbsence = provider.captureSynthetic(
        std::span(&one, 1),
        true);
    Expect(reusedAfterAbsence.windows.front().id !=
               repeated.windows.front().id,
           "same HWND+PID after an absent full reconcile gets new WindowId");

    WindowSceneProvider filteredContinuity({}, 999);
    auto visible = one;
    const auto visibleCapture = filteredContinuity.captureSynthetic(
        std::span(&visible, 1),
        true);
    auto unknownWorkspaceHidden = visible;
    unknownWorkspaceHidden.visible = false;
    const auto unknownWorkspaceHiddenCapture = filteredContinuity.captureSynthetic(
        std::span(&unknownWorkspaceHidden, 1),
        true);
    auto hiddenObservation = visible;
    hiddenObservation.visible = false;
    hiddenObservation.workspaceVisibilityKnown = true;
    hiddenObservation.desktopBoundsPixels = {};
    const auto hiddenCapture = filteredContinuity.captureSynthetic(
        std::span(&hiddenObservation, 1),
        true);
    auto minimizedObservation = visible;
    minimizedObservation.minimized = true;
    minimizedObservation.workspaceVisibilityKnown = true;
    minimizedObservation.desktopBoundsPixels = {};
    const auto minimizedCapture = filteredContinuity.captureSynthetic(
        std::span(&minimizedObservation, 1),
        true);
    auto cloakedObservation = visible;
    cloakedObservation.cloaked = true;
    cloakedObservation.workspaceVisibilityKnown = true;
    cloakedObservation.desktopBoundsPixels = {};
    const auto cloakedCapture = filteredContinuity.captureSynthetic(
        std::span(&cloakedObservation, 1),
        true);
    const auto restoredCapture = filteredContinuity.captureSynthetic(
        std::span(&visible, 1),
        true);
    Expect(unknownWorkspaceHiddenCapture.windows.empty() &&
               hiddenCapture.windows.empty() && minimizedCapture.windows.empty() &&
               cloakedCapture.windows.empty(),
           "filtered native observations emit no scene windows");
    Expect(restoredCapture.windows.front().id ==
               visibleCapture.windows.front().id,
           "identity-only hidden/minimized/cloaked observations keep identity alive");

    auto own = one;
    own.identity.processId = 999;
    own.desktopBoundsPixels = {};
    const auto ownOnly = provider.captureSynthetic(std::span(&own, 1), true);
    Expect(ownOnly.health == SnapshotHealth::healthy &&
               ownOnly.windows.empty(),
           "identity-only self enumeration is a valid empty scene");

    const auto degradedNative = provider.captureSynthetic(
        std::span(&one, 1),
        true,
        true);
    Expect(degradedNative.health == SnapshotHealth::degraded,
           "native query fallback is explicitly degraded");

    auto unknownIdentity = one;
    unknownIdentity.identity.processCreationTimeKnown = false;
    const auto degradedIdentity = provider.captureSynthetic(
        std::span(&unknownIdentity, 1),
        true);
    Expect(degradedIdentity.health == SnapshotHealth::degraded &&
               degradedIdentity.windows.front().accuracy ==
                   GeometryAccuracy::approximate,
           "unverified identity degrades capture and window accuracy");
    Expect(HasReason(degradedIdentity.windows.front().approximationReason,
                     ApproximationReason::identityUnverified),
           "capture publishes identity degradation reason");

    WindowSceneProviderLimits truncateLimits;
    truncateLimits.capturedWindowCapacity = 2;
    truncateLimits.identityBindingCapacity = 8;
    WindowSceneProvider truncatedProvider(truncateLimits, 999);
    const std::vector<NativeWindowObservation> three{
        MakeObservation(1, 1, 1, 0),
        MakeObservation(2, 2, 2, 1),
        MakeObservation(3, 3, 3, 2)};
    const auto truncated = truncatedProvider.captureSynthetic(three, true);
    Expect(truncated.health == SnapshotHealth::failed &&
               truncated.windows.empty(),
           "snapshot capacity rejects incomplete Z/occlusion atomically");

    WindowSceneProviderLimits identityLimits;
    identityLimits.identityBindingCapacity = 2;
    identityLimits.capturedWindowCapacity = 4;
    WindowSceneProvider pressuredProvider(identityLimits, 999);
    const auto pressured = pressuredProvider.captureSynthetic(three, true);
    Expect(pressured.identityCapacityPressure &&
               pressured.health == SnapshotHealth::failed &&
               pressured.windows.empty(),
           "identity cap never publishes IDs evicted in same capture");

    WindowSceneProviderLimits atomicCapacityLimits;
    atomicCapacityLimits.identityBindingCapacity = 1;
    atomicCapacityLimits.capturedWindowCapacity = 4;
    WindowSceneProvider atomicCapacityProvider(atomicCapacityLimits, 999);
    const NativeWindowObservation original = MakeObservation(70, 7, 7);
    const auto originalCapture = atomicCapacityProvider.captureSynthetic(
        std::span(&original, 1),
        true);
    const std::vector<NativeWindowObservation> overflowing{
        MakeObservation(71, 8, 8), MakeObservation(72, 9, 9)};
    const auto failedCapacity = atomicCapacityProvider.captureSynthetic(
        overflowing,
        true);
    const auto afterCapacity = atomicCapacityProvider.captureSynthetic(
        std::span(&original, 1),
        true);
    Expect(failedCapacity.health == SnapshotHealth::failed &&
               failedCapacity.windows.empty() &&
               afterCapacity.windows.front().id ==
                   originalCapture.windows.front().id,
           "identity capacity failure preserves last-known-good bindings");

    WindowSceneProvider reuseProvider({}, 999);
    const auto before = reuseProvider.captureSynthetic(std::span(&one, 1), true);
    WindowSceneRefreshScheduler hints;
    static_cast<void>(hints.record(
        {NativeWindowEventKind::destroy, 1, 10, 100}));
    static_cast<void>(hints.record(
        {NativeWindowEventKind::create, 1, 10, 101}));
    const auto hintRequest = hints.beginRefresh(113);
    Expect(hintRequest.has_value() &&
               hintRequest->identityHints.size() == 2,
           "destroy/create order survives event coalescing");
    const auto after = reuseProvider.captureSynthetic(
        std::span(&one, 1),
        true,
        false,
        hintRequest ? &*hintRequest : nullptr);
    Expect(after.windows.front().id != before.windows.front().id,
           "capture consumes ordered identity hints before assignment");
}

void TestEventCoalescingAndPeriodicReconcile()
{
    WindowSceneRefreshScheduler scheduler(3, 12, 1000);
    Expect(scheduler.millisecondsUntilDue(0) == 0,
           "initial full reconcile is immediately due");
    const auto initial = scheduler.beginRefresh(0);
    Expect(initial.has_value() && initial->periodic &&
               HasWindowSceneEventReason(initial->reasons,
                                         WindowSceneEventReason::calibration),
           "initial refresh is explicit calibration");
    Expect(scheduler.inFlight() &&
               scheduler.millisecondsUntilDue(0) ==
                   (std::numeric_limits<std::uint64_t>::max)(),
           "only one capture may be in flight");
    scheduler.finishRefresh(true, 5);
    Expect(!scheduler.inFlight() &&
               scheduler.millisecondsUntilDue(1004) == 1 &&
               scheduler.millisecondsUntilDue(1005) == 0,
           "periodic reconcile seam is deterministic");

    Expect(scheduler.record(
               {NativeWindowEventKind::location, 10, 1, 100}),
           "clean-to-dirty event requests one wake");
    Expect(!scheduler.record(
               {NativeWindowEventKind::location, 10, 1, 101}),
           "location storm coalesces wake messages");
    Expect(!scheduler.record(
               {NativeWindowEventKind::foreground, 11, 2, 99}),
           "different reasons still share one coalesced batch");
    Expect(scheduler.millisecondsUntilDue(110) == 1 &&
               scheduler.millisecondsUntilDue(111) == 0,
           "coalescing is anchored at earliest observed event");
    const auto batch = scheduler.beginRefresh(111);
    Expect(batch.has_value() && !batch->periodic &&
               batch->firstObservedAtMilliseconds == 99,
           "event batch keeps earliest arrival and is not periodic");
    Expect(HasWindowSceneEventReason(batch->reasons,
                                     WindowSceneEventReason::geometry) &&
               HasWindowSceneEventReason(batch->reasons,
                                         WindowSceneEventReason::foreground) &&
               HasWindowSceneEventReason(batch->reasons,
                                         WindowSceneEventReason::zOrder),
           "coalesced batch merges exact reasons");

    Expect(scheduler.record(
               {NativeWindowEventKind::hide, 12, 3, 112}),
           "event during capture starts one follow-up batch");
    Expect(!scheduler.record(
               {NativeWindowEventKind::show, 12, 3, 113}),
           "multiple in-flight events merge once");
    scheduler.finishRefresh(true, 114);
    Expect(scheduler.dirty() && scheduler.millisecondsUntilDue(123) == 1,
           "successful capture does not swallow in-flight event");
    const auto followUp = scheduler.beginRefresh(124);
    Expect(followUp.has_value() &&
               followUp->firstObservedAtMilliseconds == 112,
           "follow-up retains event arrival time");
    scheduler.finishRefresh(true, 125);
    Expect(!scheduler.dirty(), "follow-up success fully settles queue");

    WindowSceneRefreshScheduler bounded(2, 0, 1000);
    static_cast<void>(bounded.beginRefresh(0));
    bounded.finishRefresh(true, 0);
    static_cast<void>(bounded.record(
        {NativeWindowEventKind::destroy, 1, 1, 1}));
    static_cast<void>(bounded.record(
        {NativeWindowEventKind::create, 1, 1, 2}));
    static_cast<void>(bounded.record(
        {NativeWindowEventKind::destroy, 2, 2, 3}));
    Expect(bounded.overflowed() && bounded.queuedIdentityHintCount() == 0,
           "identity event overflow discards unsafe partial history");
    const auto overflow = bounded.beginRefresh(3);
    Expect(overflow.has_value() && overflow->identityHistoryUncertain &&
               overflow->identityHints.empty(),
           "overflow requests bounded global identity invalidation");
    bounded.finishRefresh(true, 4);

    WindowSceneRefreshScheduler failed(4, 0, 1000);
    static_cast<void>(failed.beginRefresh(0));
    failed.finishRefresh(true, 0);
    static_cast<void>(failed.record(
        {NativeWindowEventKind::destroy, 9, 9, 10}));
    const auto failedRequest = failed.beginRefresh(10);
    Expect(failedRequest.has_value() &&
               failedRequest->identityHints.size() == 1,
           "failed batch begins with one ordered identity hint");
    failed.finishRefresh(false, 11);
    Expect(failed.dirty() && failed.queuedIdentityHintCount() == 1 &&
               failed.millisecondsUntilDue(1010) == 1 &&
               failed.millisecondsUntilDue(1011) == 0,
           "capture failure preserves hints and waits for low-frequency retry");
    Expect(!failed.beginRefresh(1010).has_value(),
           "failed capture cannot create a high-frequency EnumWindows loop");
    const auto retry = failed.beginRefresh(1011);
    Expect(retry.has_value() && retry->identityHints.size() == 1 &&
               HasWindowSceneEventReason(retry->reasons,
                                         WindowSceneEventReason::calibration),
           "failure retry is full reconcile with transactional identity hint");
    failed.finishRefresh(true, 1012);

    WindowSceneRefreshScheduler forcedFailure(4, 12, 1000);
    static_cast<void>(forcedFailure.beginRefresh(0));
    forcedFailure.finishRefresh(true, 0);
    static_cast<void>(forcedFailure.record(
        {NativeWindowEventKind::destroy, 19, 9, 10}));
    const auto forcedFailureRequest = forcedFailure.beginRefresh(22);
    Expect(forcedFailureRequest.has_value(),
           "failed immediate seam begins with one normal event capture");
    forcedFailure.finishRefresh(false, 23);
    const auto topologyOverride = forcedFailure.beginImmediateRefresh(24);
    Expect(topologyOverride.has_value() &&
               topologyOverride->identityHints.size() == 1,
           "topology commit bypasses failure cooldown without losing hints");
    forcedFailure.finishRefresh(true, 25);

    WindowSceneRefreshScheduler immediate(8, 12, 1000);
    static_cast<void>(immediate.beginRefresh(0));
    immediate.finishRefresh(true, 0);
    static_cast<void>(immediate.record(
        {NativeWindowEventKind::destroy, 41, 4, 100}));
    static_cast<void>(immediate.record(
        {NativeWindowEventKind::location, 42, 5, 101}));
    Expect(!immediate.beginRefresh(101).has_value(),
           "ordinary refresh still observes 12ms coalesce");
    const auto forced = immediate.beginImmediateRefresh(101);
    Expect(forced.has_value() && forced->identityHints.size() == 1 &&
               forced->firstObservedAtMilliseconds == 100,
           "topology force promotes pending hints and earliest arrival now");
    Expect(HasWindowSceneEventReason(forced->reasons,
                                     WindowSceneEventReason::identity) &&
               HasWindowSceneEventReason(forced->reasons,
                                         WindowSceneEventReason::geometry) &&
               HasWindowSceneEventReason(forced->reasons,
                                         WindowSceneEventReason::calibration),
           "immediate topology refresh preserves merged reasons");
    Expect(!immediate.beginImmediateRefresh(101).has_value(),
           "immediate topology path keeps one in-flight capture");
    immediate.finishRefresh(true, 102);

    WindowSceneProviderLimits providerLimits;
    providerLimits.eventCoalesceMilliseconds = 12;
    WindowSceneProvider provider(providerLimits, 999);
    const auto providerInitial = provider.beginScheduledRefresh(0);
    Expect(providerInitial.has_value(),
           "provider exposes initial scheduled full reconcile");
    provider.finishScheduledRefresh(true, 0);
    static_cast<void>(provider.recordEvent(
        {NativeWindowEventKind::create, 51, 5, 200}));
    static_cast<void>(provider.recordEvent(
        {NativeWindowEventKind::location, 51, 5, 201}));
    const auto providerForced = provider.beginImmediateRefresh(201);
    Expect(providerForced.has_value() &&
               providerForced->identityHints.size() == 1 &&
               provider.queuedIdentityHintCount() == 1,
           "provider immediate wrapper atomically promotes merged batch");
    Expect(!provider.beginImmediateRefresh(201).has_value(),
           "provider immediate wrapper rejects a second in-flight capture");
    provider.finishScheduledRefresh(true, 202);
}

void TestExplicitMoveSizeLifecycle()
{
    WindowSceneProvider provider({}, 999);
    std::vector<NativeWindowObservation> windows{
        MakeObservation(50, 5, 500), MakeObservation(60, 6, 600)};
    const auto captureAt = [&](std::uint64_t now, bool succeeds = true) {
        const auto request = provider.beginImmediateRefresh(now);
        const auto capture = provider.captureSynthetic(
            windows, succeeds, false, request ? &*request : nullptr,
            WorkspaceVisibilityCapability::available, now);
        provider.finishScheduledRefresh(capture.health != SnapshotHealth::failed,
                                        now);
        return capture;
    };
    const auto initial = captureAt(0);
    const auto firstId = initial.windows.front().id;
    provider.recordEvent({NativeWindowEventKind::location, 50, 5, 10});
    provider.recordEvent({NativeWindowEventKind::moveSizeEnd, 50, 5, 11});
    Expect(!captureAt(11).windows.front().motionActive,
           "location or END without START never infers an interactive move");

    provider.recordEvent({NativeWindowEventKind::moveSizeStart, 50, 5, 20});
    Expect(provider.millisecondsUntilScheduledRefresh(20) == 0,
           "explicit START requests an immediate scene refresh");
    const auto moving = captureAt(20);
    Expect(moving.windows[0].motionActive &&
               !moving.windows[1].motionActive &&
               moving.windows[0].id == firstId,
           "START suppresses only its stable window owner");
    provider.recordEvent({NativeWindowEventKind::moveSizeEnd, 50, 5, 100});
    Expect(captureAt(100).windows[0].motionActive &&
               provider.millisecondsUntilScheduledRefresh(199) == 1,
           "END keeps support inactive until 100 ms of stable geometry");
    provider.recordEvent({NativeWindowEventKind::location, 50, 5, 150});
    Expect(captureAt(162).windows[0].motionActive &&
               provider.millisecondsUntilScheduledRefresh(249) == 1,
           "a settling location update extends the stability deadline");
    const auto settledRequest = provider.beginScheduledRefresh(250);
    Expect(settledRequest.has_value(),
           "settling expiry wakes capture before periodic reconciliation");
    const auto settled = provider.captureSynthetic(
        windows, true, false, settledRequest ? &*settledRequest : nullptr,
        WorkspaceVisibilityCapability::available, 250);
    provider.finishScheduledRefresh(true, 250);
    Expect(!settled.windows[0].motionActive &&
               settled.windows[0].id == firstId,
           "a stable successful capture resumes the same window after END");

    provider.recordEvent({NativeWindowEventKind::moveSizeStart, 50, 5, 300});
    static_cast<void>(captureAt(300));
    const auto failed = captureAt(400, false);
    Expect(failed.health == SnapshotHealth::failed && failed.windows.empty() &&
               captureAt(500).windows[0].motionActive,
           "capture failure neither invents an END nor expires an active move");
    provider.recordEvent({NativeWindowEventKind::moveSizeEnd, 50, 5, 510});
    static_cast<void>(captureAt(510));
    static_cast<void>(captureAt(610, false));
    Expect(provider.millisecondsUntilScheduledRefresh(611) == 999,
           "failed settling capture respects retry cooldown instead of busy polling");
    Expect(!captureAt(710).windows[0].motionActive,
           "only a successful post-settle observation republishes stationary support");

    provider.recordEvent({NativeWindowEventKind::moveSizeStart, 50, 5, 800});
    static_cast<void>(captureAt(800));
    provider.recordEvent({NativeWindowEventKind::destroy, 50, 5, 810});
    provider.recordEvent({NativeWindowEventKind::create, 50, 5, 811});
    const auto reused = captureAt(823);
    Expect(reused.windows[0].id != firstId &&
               !reused.windows[0].motionActive,
           "destroy/create clears motion before a recycled HWND gains a new identity");
    provider.recordEvent({NativeWindowEventKind::moveSizeStart, 50, 5, 900});
    static_cast<void>(captureAt(900));
    windows[0].identity.processCreationTime = 999;
    Expect(!captureAt(920).windows[0].motionActive,
           "process-identity reuse cannot inherit a prior owner's move state");
    provider.recordEvent({NativeWindowEventKind::moveSizeStart, 60, 6, 1000});
    static_cast<void>(captureAt(1000));
    windows.pop_back();
    static_cast<void>(captureAt(1010));
    windows.push_back(MakeObservation(60, 6, 600));
    Expect(!captureAt(1020).windows[1].motionActive,
           "successful native absence retires orphaned motion state");
    provider.recordEvent({NativeWindowEventKind::moveSizeStart, 50, 5, 1100});
    provider.recordEvent({NativeWindowEventKind::moveSizeEnd, 50, 5, 1110});
    Expect(captureAt(1300).windows[0].motionActive &&
               captureAt(1301).windows[0].motionActive &&
               provider.millisecondsUntilScheduledRefresh(1399) == 1 &&
               !captureAt(1400).windows[0].motionActive,
           "a late short move survives a second capture until its stable publication window completes");

    WindowSceneProviderLimits boundedLimits;
    boundedLimits.capturedWindowCapacity = 1;
    WindowSceneProvider bounded(boundedLimits, 999);
    for (std::uint64_t token = 1; token <= 20; ++token)
        bounded.recordEvent({NativeWindowEventKind::moveSizeStart, token, 5, 1});
    Expect(bounded.motionBindingCount() == 1U,
           "motion event storage obeys the captured-window capacity");
    const auto boundedObservation = MakeObservation(1, 5, 500);
    const auto boundedCapture = bounded.captureSynthetic(
        std::span(&boundedObservation, 1), true, false, nullptr,
        WorkspaceVisibilityCapability::available, 2);
    Expect(boundedCapture.health == SnapshotHealth::degraded &&
               boundedCapture.windows.front().motionActive,
           "motion overload is degraded without evicting the confirmed owner");
    static_cast<void>(bounded.captureSynthetic({}, true));
    Expect(bounded.motionBindingCount() == 0U,
           "a successful empty observation clears bounded motion history");
}

void TestTaskbarEventRefreshGate()
{
    TaskbarEventRefreshGate gate;
    gate.request(100);
    Expect(gate.pending() && !gate.due(279) && gate.due(280),
           "taskbar gate anchors the default 180ms deadline");
    gate.request(150);
    gate.request(279);
    Expect(gate.takeIfDue(280) && !gate.pending() &&
               !gate.takeIfDue(280),
           "taskbar event storm produces exactly one take without extending due");
    gate.request(500);
    gate.clear();
    Expect(!gate.pending() && !gate.due(1000),
           "taskbar gate clear cancels pending refresh");
    Expect(180U + 33U < 250U,
           "taskbar debounce plus one render tick stays below 250ms");

    gate.request(1000);
    Expect(!gate.shouldRunPeriodic(1033, 0) &&
               !gate.shouldRunPeriodic(1166, 0) &&
               !gate.takeIfDue(1179) && gate.takeIfDue(1180),
           "an idle periodic scan cannot preempt the 180ms popup settle gate");
    Expect(!gate.shouldRunPeriodic(1180, 1180) &&
               gate.shouldRunPeriodic(1681, 1180),
           "periodic taskbar scanning resumes only after the settled capture");
}

void TestDeterministicReplay()
{
    const std::vector<NativeWindowEvent> events{
        {NativeWindowEventKind::location, 1, 1, 30},
        {NativeWindowEventKind::hide, 2, 2, 31},
        {NativeWindowEventKind::destroy, 3, 3, 32},
        {NativeWindowEventKind::create, 3, 3, 33},
        {NativeWindowEventKind::foreground, 4, 4, 34},
    };
    WindowSceneRefreshScheduler lhs(8, 12, 1000);
    WindowSceneRefreshScheduler rhs(8, 12, 1000);
    static_cast<void>(lhs.beginRefresh(0));
    static_cast<void>(rhs.beginRefresh(0));
    lhs.finishRefresh(true, 0);
    rhs.finishRefresh(true, 0);
    for (const NativeWindowEvent &event : events)
    {
        static_cast<void>(lhs.record(event));
        static_cast<void>(rhs.record(event));
    }
    const auto left = lhs.beginRefresh(46);
    const auto right = rhs.beginRefresh(46);
    Expect(left.has_value() && right.has_value(),
           "deterministic replay produces refresh in both schedulers");
    if (left && right)
    {
        Expect(left->firstObservedAtMilliseconds ==
                   right->firstObservedAtMilliseconds &&
                   left->reasons == right->reasons &&
                   left->identityHistoryUncertain ==
                       right->identityHistoryUncertain,
               "deterministic replay produces identical batch metadata");
        Expect(left->identityHints.size() == right->identityHints.size() &&
                   left->identityHints[0].kind ==
                       right->identityHints[0].kind &&
                   left->identityHints[1].kind ==
                       right->identityHints[1].kind,
               "deterministic replay preserves identity hint order");
    }
}

LRESULT CALLBACK FixtureWindowProc(HWND window,
                                   UINT message,
                                   WPARAM wordParameter,
                                   LPARAM longParameter)
{
    return DefWindowProcW(window, message, wordParameter, longParameter);
}

[[nodiscard]] bool BoundsNear(const yuki::Rect &actual,
                              const yuki::Rect &expected) noexcept
{
    constexpr yuki::SceneUnit tolerance = 2.0F;
    return std::fabs(actual.left - expected.left) <= tolerance &&
        std::fabs(actual.top - expected.top) <= tolerance &&
        std::fabs(actual.right - expected.right) <= tolerance &&
        std::fabs(actual.bottom - expected.bottom) <= tolerance;
}

[[nodiscard]] const NativeWindowSceneInput *FindByBounds(
    const yuki::windows::WindowSceneCapture &capture,
    const yuki::Rect &bounds) noexcept
{
    for (const NativeWindowSceneInput &window : capture.windows)
    {
        if (BoundsNear(window.desktopBoundsPixels, bounds))
        {
            return &window;
        }
    }
    return nullptr;
}

[[nodiscard]] bool ContainsId(
    const yuki::windows::WindowSceneCapture &capture,
    yuki::WindowId id) noexcept
{
    for (const NativeWindowSceneInput &window : capture.windows)
    {
        if (window.id == id)
        {
            return true;
        }
    }
    return false;
}

void TestRealHwndFixture()
{
    constexpr wchar_t className[] = L"YukiM4WindowSceneProviderFixture";
    HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = static_cast<UINT>(sizeof(windowClass));
    windowClass.lpfnWndProc = &FixtureWindowProc;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = className;
    const ATOM atom = RegisterClassExW(&windowClass);
    Expect(atom != 0, "real HWND fixture registers a private class");
    if (atom == 0)
    {
        return;
    }

    const int originX = GetSystemMetrics(SM_XVIRTUALSCREEN) + 37;
    const int originY = GetSystemMetrics(SM_YVIRTUALSCREEN) + 41;
    constexpr int rearWidth = 211;
    constexpr int rearHeight = 137;
    constexpr int frontWidth = 173;
    constexpr int frontHeight = 109;
    HWND rear = CreateWindowExW(WS_EX_NOACTIVATE,
                                className,
                                L"",
                                WS_POPUP,
                                originX,
                                originY,
                                rearWidth,
                                rearHeight,
                                nullptr,
                                nullptr,
                                instance,
                                nullptr);
    HWND front = CreateWindowExW(WS_EX_NOACTIVATE,
                                 className,
                                 L"",
                                 WS_POPUP,
                                 originX + 19,
                                 originY + 17,
                                 frontWidth,
                                 frontHeight,
                                 nullptr,
                                 nullptr,
                                 instance,
                                 nullptr);
    Expect(rear != nullptr && front != nullptr,
           "real HWND fixture creates two top-level windows");
    if (rear == nullptr || front == nullptr)
    {
        if (front != nullptr)
            static_cast<void>(DestroyWindow(front));
        if (rear != nullptr)
            static_cast<void>(DestroyWindow(rear));
        static_cast<void>(UnregisterClassW(className, instance));
        return;
    }

    static_cast<void>(SetWindowPos(rear,
                                   HWND_TOP,
                                   originX,
                                   originY,
                                   rearWidth,
                                   rearHeight,
                                   SWP_NOACTIVATE | SWP_SHOWWINDOW));
    static_cast<void>(SetWindowPos(front,
                                   HWND_TOP,
                                   originX + 19,
                                   originY + 17,
                                   frontWidth,
                                   frontHeight,
                                   SWP_NOACTIVATE | SWP_SHOWWINDOW));
    static_cast<void>(DwmFlush());

    RECT rearNative{};
    RECT frontNative{};
    const HRESULT rearBoundsResult = DwmGetWindowAttribute(
        rear,
        DWMWA_EXTENDED_FRAME_BOUNDS,
        &rearNative,
        static_cast<DWORD>(sizeof(rearNative)));
    const HRESULT frontBoundsResult = DwmGetWindowAttribute(
        front,
        DWMWA_EXTENDED_FRAME_BOUNDS,
        &frontNative,
        static_cast<DWORD>(sizeof(frontNative)));
    Expect(SUCCEEDED(rearBoundsResult) && SUCCEEDED(frontBoundsResult),
           "real fixture obtains authoritative DWM frame bounds");

    const std::uint32_t actualProcessId = GetCurrentProcessId();
    const std::uint32_t nonSelfProcessId = actualProcessId ^ 0x80000000U;
    WindowSceneProvider provider({}, nonSelfProcessId);
    const auto first = provider.capture({});
    const yuki::Rect expectedRear{
        static_cast<yuki::SceneUnit>(rearNative.left),
        static_cast<yuki::SceneUnit>(rearNative.top),
        static_cast<yuki::SceneUnit>(rearNative.right),
        static_cast<yuki::SceneUnit>(rearNative.bottom)};
    const yuki::Rect expectedFront{
        static_cast<yuki::SceneUnit>(frontNative.left),
        static_cast<yuki::SceneUnit>(frontNative.top),
        static_cast<yuki::SceneUnit>(frontNative.right),
        static_cast<yuki::SceneUnit>(frontNative.bottom)};
    const NativeWindowSceneInput *rearInput = FindByBounds(first, expectedRear);
    const NativeWindowSceneInput *frontInput = FindByBounds(first, expectedFront);
    Expect(first.health == SnapshotHealth::degraded,
           "native capture without installed WinEvent hooks is degraded");
    if (rearInput != nullptr && frontInput != nullptr)
    {
        Expect(HasReason(rearInput->approximationReason,
                         ApproximationReason::identityUnverified) &&
                   HasReason(frontInput->approximationReason,
                             ApproximationReason::identityUnverified),
               "native capture without hooks marks identity history unverified");
    }
    if (rearInput == nullptr || frontInput == nullptr)
    {
        DWORD rearCloaked = 0;
        DWORD frontCloaked = 0;
        static_cast<void>(DwmGetWindowAttribute(
            rear,
            DWMWA_CLOAKED,
            &rearCloaked,
            static_cast<DWORD>(sizeof(rearCloaked))));
        static_cast<void>(DwmGetWindowAttribute(
            front,
            DWMWA_CLOAKED,
            &frontCloaked,
            static_cast<DWORD>(sizeof(frontCloaked))));
        std::cerr << "fixture diagnostic capture_health="
                  << static_cast<unsigned>(first.health)
                  << " capture_count=" << first.windows.size()
                  << " rear_visible=" << IsWindowVisible(rear)
                  << " rear_cloaked=" << rearCloaked
                  << " rear_rect=" << rearNative.left << ','
                  << rearNative.top << ',' << rearNative.right << ','
                  << rearNative.bottom << " front_visible="
                  << IsWindowVisible(front)
                  << " front_cloaked=" << frontCloaked
                  << " front_rect=" << frontNative.left << ','
                  << frontNative.top << ',' << frontNative.right << ','
                  << frontNative.bottom << '\n';
    }
    Expect(first.enumerationSucceeded,
           "real EnumWindows capture succeeds");
    Expect(rearInput != nullptr && frontInput != nullptr,
           "real EnumWindows/DWM capture finds both fixture windows");
    yuki::WindowId rearId{};
    yuki::WindowId frontId{};
    if (rearInput != nullptr && frontInput != nullptr)
    {
        rearId = rearInput->id;
        frontId = frontInput->id;
        Expect(frontInput->zOrder < rearInput->zOrder,
               "real EnumWindows capture preserves front-to-back Z order");
        Expect(frontInput->accuracy == GeometryAccuracy::approximate &&
                   rearInput->accuracy == GeometryAccuracy::approximate &&
                   HasReason(frontInput->approximationReason,
                             ApproximationReason::identityUnverified) &&
                   !HasReason(frontInput->approximationReason,
                              ApproximationReason::dwmBoundsUnavailable),
               "real DWM bounds stay authoritative while missing hooks make identity approximate");
    }

    const int movedX = originX + 311;
    const int movedY = originY + 223;
    static_cast<void>(SetWindowPos(rear,
                                   HWND_TOP,
                                   movedX,
                                   movedY,
                                   rearWidth,
                                   rearHeight,
                                   SWP_NOACTIVATE));
    static_cast<void>(DwmFlush());
    const auto moved = provider.capture({});
    RECT movedNative{};
    const HRESULT movedBoundsResult = DwmGetWindowAttribute(
        rear,
        DWMWA_EXTENDED_FRAME_BOUNDS,
        &movedNative,
        static_cast<DWORD>(sizeof(movedNative)));
    Expect(SUCCEEDED(movedBoundsResult),
           "moved fixture obtains authoritative DWM frame bounds");
    const yuki::Rect expectedMoved{
        static_cast<yuki::SceneUnit>(movedNative.left),
        static_cast<yuki::SceneUnit>(movedNative.top),
        static_cast<yuki::SceneUnit>(movedNative.right),
        static_cast<yuki::SceneUnit>(movedNative.bottom)};
    const NativeWindowSceneInput *movedInput = FindByBounds(moved, expectedMoved);
    Expect(movedInput != nullptr && movedInput->id == rearId,
           "real HWND move changes DWM bounds without changing WindowId");

    ShowWindow(front, SW_HIDE);
    static_cast<void>(DwmFlush());
    const auto hidden = provider.capture({});
    Expect(!ContainsId(hidden, frontId),
           "real hidden HWND is absent from committed capture");
    ShowWindow(front, SW_SHOWNOACTIVATE);
    static_cast<void>(DwmFlush());
    const auto restored = provider.capture({});
    Expect(ContainsId(restored, frontId),
           "real show restores continuously bound WindowId");

    static_cast<void>(DestroyWindow(front));
    front = nullptr;
    static_cast<void>(DwmFlush());
    const auto destroyed = provider.capture({});
    Expect(!ContainsId(destroyed, frontId),
           "destroyed real HWND is absent from next full reconcile");

    WindowSceneProvider selfFilteringProvider({}, actualProcessId);
    const auto selfFiltered = selfFilteringProvider.capture({});
    Expect(FindByBounds(selfFiltered, expectedMoved) == nullptr,
           "production self PID filtering excludes fixture HWND exactly");
    const yuki::windows::NativeWindowToken selfConsoleWhitelist[] = {
        static_cast<yuki::windows::NativeWindowToken>(
            reinterpret_cast<std::uintptr_t>(rear))};
    const auto selfIncluded =
        selfFilteringProvider.capture({}, nullptr, selfConsoleWhitelist);
    const auto *whitelistedRear = FindByBounds(selfIncluded, expectedMoved);
    Expect(whitelistedRear != nullptr &&
               whitelistedRear->role == WindowRole::application &&
               whitelistedRear->occludesSnow && whitelistedRear->canCarrySnow,
           "whitelisted self-process console HWND is captured at live Z-order");
    const auto ignoredOverridesInclude = selfFilteringProvider.capture(
        selfConsoleWhitelist, nullptr, selfConsoleWhitelist);
    Expect(FindByBounds(ignoredOverridesInclude, expectedMoved) == nullptr,
           "explicit ignore overrides self-process inclusion");

    WindowSceneProvider hookProvider({}, actualProcessId);
    const bool hookStarted = hookProvider.startEventMonitoring(nullptr, nullptr);
    Expect(hookStarted && hookProvider.eventMonitoringActive(),
           "real WinEvent hooks install successfully");
    hookProvider.stopEventMonitoring();
    Expect(!hookProvider.eventMonitoringActive(),
           "real WinEvent hooks unhook cleanly");

    static_cast<void>(DestroyWindow(rear));
    static_cast<void>(UnregisterClassW(className, instance));
}

}  // namespace

int main(int argumentCount, char **arguments)
{
    TestClassificationAndFiltering();
    TestStableIdentityAndBounds();
    TestCaptureAtomicityAndHealth();
    TestEventCoalescingAndPeriodicReconcile();
    TestExplicitMoveSizeLifecycle();
    TestTaskbarEventRefreshGate();
    TestDeterministicReplay();
    if (argumentCount != 2 ||
        std::string_view(arguments[1]) != "--synthetic-only")
    {
        TestRealHwndFixture();
    }

    if (g_failures != 0)
    {
        std::cerr << g_failures << " of " << g_checks
                  << " WindowSceneProvider checks failed\n";
        return 1;
    }
    std::cout << "PASS: " << g_checks
              << " WindowSceneProvider checks\n";
    return 0;
}
