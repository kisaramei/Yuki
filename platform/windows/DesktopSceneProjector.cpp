#include "DesktopSceneProjector.h"

#include <algorithm>
#include <cmath>
#include <optional>

namespace yuki::windows
{
namespace
{
constexpr std::uint64_t kHashOffset = 14695981039346656037ULL;
constexpr std::uint64_t kHashPrime  = 1099511628211ULL;
constexpr std::uint64_t kWindowTopDomain = 0x57494E544F500001ULL;
constexpr std::uint64_t kSystemDomain    = 0x53595354454D0002ULL;
constexpr std::uint64_t kGroundDomain    = 0x47524F554E440003ULL;

[[nodiscard]] constexpr std::uint64_t Mix(std::uint64_t hash,
                                          std::uint64_t value) noexcept
{
    for (unsigned byte = 0; byte < 8U; ++byte)
    {
        hash ^= value & 0xFFU;
        hash *= kHashPrime;
        value >>= 8U;
    }
    return hash;
}

[[nodiscard]] constexpr CarrierId MakeCarrierId(std::uint64_t domain,
                                                 std::uint64_t first,
                                                 std::uint64_t second) noexcept
{
    std::uint64_t value = Mix(Mix(Mix(kHashOffset, domain), first), second);
    if (value == 0U)
        value = 1U;
    return {value};
}

[[nodiscard]] const DisplayWindowScene *FindDisplayScene(
    const WindowSceneSnapshot &scene,
    DisplayId                  displayId) noexcept
{
    const auto found = std::find_if(
        scene.displays.begin(),
        scene.displays.end(),
        [displayId](const DisplayWindowScene &display) {
            return display.id == displayId;
        });
    return found == scene.displays.end() ? nullptr : &*found;
}

[[nodiscard]] TaskbarSnapshotHealth FindTaskbarHealth(
    DisplayId displayId,
    std::span<const DisplayTaskbarSceneState> states) noexcept
{
    const auto found = std::find_if(
        states.begin(), states.end(), [displayId](const auto &state) {
            return state.id == displayId;
        });
    return found == states.end() ? TaskbarSnapshotHealth::ready
                                 : found->health;
}

[[nodiscard]] Rect DisplayPixels(const NativeDisplayRecord &display) noexcept
{
    return {static_cast<SceneUnit>(display.monitorRect.left),
            static_cast<SceneUnit>(display.monitorRect.top),
            static_cast<SceneUnit>(display.monitorRect.right),
            static_cast<SceneUnit>(display.monitorRect.bottom)};
}

[[nodiscard]] Rect ProjectRect(const NativeDisplayRecord &display,
                               Rect desktopPixels) noexcept
{
    const SceneUnit left = static_cast<SceneUnit>(display.monitorRect.left);
    const SceneUnit top  = static_cast<SceneUnit>(display.monitorRect.top);
    return {(desktopPixels.left - left) / display.scale,
            (desktopPixels.top - top) / display.scale,
            (desktopPixels.right - left) / display.scale,
            (desktopPixels.bottom - top) / display.scale};
}

[[nodiscard]] bool HasSnowEligiblePhysicalTop(
    const NativeDisplayRecord &display,
    const WindowFragment      &fragment) noexcept
{
    return fragment.id.value != 0U &&
           fragment.displayId == display.id && fragment.canCarrySnow &&
           fragment.hasPhysicalTopEdge && isFinite(fragment.frameLocal) &&
           !fragment.frameLocal.empty() &&
           isFinite(fragment.coverageLocal) &&
           !fragment.coverageLocal.empty() &&
           std::isfinite(display.logicalSize.width) &&
           display.logicalSize.width > 0.0f &&
           std::isfinite(display.logicalSize.height) &&
           display.logicalSize.height > 0.0f &&
           fragment.frameLocal.top >= 0.0f &&
           fragment.frameLocal.top < display.logicalSize.height;
}

[[nodiscard]] std::optional<Rect> WindowTopCarrierBounds(
    const NativeDisplayRecord &display,
    const WindowFragment      &fragment,
    const VisibleTopSpan      &span) noexcept
{
    if (!HasSnowEligiblePhysicalTop(display, fragment) ||
        !isFinite(span.horizontal) || span.horizontal.empty() ||
        !std::isfinite(span.visibleHeightLimit) ||
        !(span.visibleHeightLimit > 0.0f))
    {
        return std::nullopt;
    }

    const SceneUnit left = std::max({span.horizontal.begin,
                                     fragment.frameLocal.left, 0.0f});
    const SceneUnit right = std::min({span.horizontal.end,
                                      fragment.frameLocal.right,
                                      display.logicalSize.width});
    const SceneUnit top = fragment.frameLocal.top;
    const SceneUnit bottom = std::nextafter(
        top, display.logicalSize.height);
    if (!(left < right && top < bottom))
        return std::nullopt;
    return Rect{left, top, right, bottom};
}

[[nodiscard]] bool IsValidWindowTopSpan(
    const NativeDisplayRecord &display,
    const VisibleTopSpan      &span) noexcept
{
    if (!isFinite(span.horizontal) || span.horizontal.empty() ||
        !std::isfinite(span.visibleHeightLimit) ||
        span.visibleHeightLimit < 0.0f)
    {
        return false;
    }
    const SceneUnit left = std::clamp(
        span.horizontal.begin, 0.0f, display.logicalSize.width);
    const SceneUnit right = std::clamp(
        span.horizontal.end, 0.0f, display.logicalSize.width);
    return left < right;
}

[[nodiscard]] bool HasPublishableWindowTopCarrier(
    const NativeDisplayRecord &display,
    const WindowFragment      &fragment) noexcept
{
    return std::any_of(
        fragment.visibleTopSpans.begin(),
        fragment.visibleTopSpans.end(),
        [&display, &fragment](const VisibleTopSpan &span) {
            return WindowTopCarrierBounds(display, fragment, span)
                .has_value();
        });
}

[[nodiscard]] WindowSnowSupportState ClassifyWindowSnowSupport(
    const NativeDisplayRecord &display,
    const DisplayWindowScene  &displayScene,
    const WindowFragment      &fragment) noexcept
{
    // Eligibility is a per-window/per-display native fact. It deliberately
    // wins over a broad fullscreen suppression policy so a layered, tool, or
    // shaped window cannot keep previously landed snow dormant forever.
    if (fragment.motionActive || !HasSnowEligiblePhysicalTop(display, fragment))
        return WindowSnowSupportState::ineligible;

    if (displayScene.mode == DisplaySceneMode::fullscreenGround)
        return WindowSnowSupportState::eligibleSuppressed;

    if (displayScene.mode != DisplaySceneMode::normal)
        return WindowSnowSupportState::ineligible;

    bool hasPositiveHeight = false;
    for (const VisibleTopSpan &span : fragment.visibleTopSpans)
    {
        if (!IsValidWindowTopSpan(display, span))
            return WindowSnowSupportState::ineligible;
        hasPositiveHeight = hasPositiveHeight ||
            span.visibleHeightLimit > 0.0f;
    }

    // Empty means the physical edge itself is covered. A non-empty set whose
    // structurally valid spans all have an exact zero height limit is the
    // adjacent-edge form of the same complete occlusion. Negative, NaN, or
    // out-of-display span geometry was rejected above rather than being
    // allowed to manufacture dormancy.
    return hasPositiveHeight
        ? WindowSnowSupportState::eligibleVisible
        : WindowSnowSupportState::eligibleOccluded;
}

[[nodiscard]] constexpr unsigned WindowSnowSupportPriority(
    WindowSnowSupportState state) noexcept
{
    switch (state)
    {
    case WindowSnowSupportState::ineligible:
        return 3U;
    case WindowSnowSupportState::eligibleVisible:
        return 2U;
    case WindowSnowSupportState::eligibleSuppressed:
        return 1U;
    case WindowSnowSupportState::eligibleOccluded:
        return 0U;
    }
    return 3U;
}

void NormalizeWindowSnowSupports(DesktopSnapshot &snapshot)
{
    std::sort(
        snapshot.windowSnowSupports.begin(),
        snapshot.windowSnowSupports.end(),
        [](const WindowSnowSupportSnapshot &lhs,
           const WindowSnowSupportSnapshot &rhs) {
            return lhs.windowId.value < rhs.windowId.value ||
                   (lhs.windowId == rhs.windowId &&
                    lhs.displayId.value < rhs.displayId.value);
        });

    std::vector<WindowSnowSupportSnapshot> unique;
    unique.reserve(snapshot.windowSnowSupports.size());
    for (const WindowSnowSupportSnapshot support :
         snapshot.windowSnowSupports)
    {
        if (!unique.empty() &&
            unique.back().windowId == support.windowId &&
            unique.back().displayId == support.displayId)
        {
            if (support.motionActive ||
                WindowSnowSupportPriority(support.state) >
                WindowSnowSupportPriority(unique.back().state))
            {
                unique.back() = support;
            }
            continue;
        }
        unique.push_back(support);
    }
    snapshot.windowSnowSupports = std::move(unique);
}

[[nodiscard]] bool HasVisibleWindowSnowSupport(
    const DesktopSnapshot &snapshot,
    WindowId               windowId,
    DisplayId              displayId) noexcept
{
    const auto found = std::lower_bound(
        snapshot.windowSnowSupports.begin(),
        snapshot.windowSnowSupports.end(),
        WindowSnowSupportSnapshot{windowId, displayId, {}},
        [](const WindowSnowSupportSnapshot &lhs,
           const WindowSnowSupportSnapshot &rhs) {
            return lhs.windowId.value < rhs.windowId.value ||
                   (lhs.windowId == rhs.windowId &&
                    lhs.displayId.value < rhs.displayId.value);
        });
    return found != snapshot.windowSnowSupports.end() &&
           found->windowId == windowId && found->displayId == displayId &&
           found->state == WindowSnowSupportState::eligibleVisible;
}

void EnforceWindowCarrierSupportFacts(DesktopSnapshot &snapshot)
{
    snapshot.carriers.erase(
        std::remove_if(
            snapshot.carriers.begin(),
            snapshot.carriers.end(),
            [&snapshot](const CarrierSurface &carrier) {
                return carrier.ownerWindowId.value != 0U &&
                       !HasVisibleWindowSnowSupport(
                           snapshot,
                           carrier.ownerWindowId,
                           carrier.displayId);
            }),
        snapshot.carriers.end());
}

void AppendSystemCarriers(
    DesktopSnapshot                       &snapshot,
    const NativeDisplayRecord             &display,
    std::span<const SystemSceneObstacle> systemObstacles,
    bool requireExplicitFullscreenPopup)
{
    for (const SystemSceneObstacle &obstacle : systemObstacles)
    {
        if (obstacle.stableKey == 0U ||
            !(obstacle.displayId == display.id) ||
            (requireExplicitFullscreenPopup &&
             !obstacle.explicitlyVisibleAboveFullscreen))
        {
            continue;
        }
        const std::optional<Rect> local =
            ClipDesktopRectToLocal(display, obstacle.desktopRect);
        if (!local || !isFinite(*local) || local->empty())
            continue;
        snapshot.carriers.push_back(
            {MakeSystemCarrierId(display.id, obstacle.stableKey),
             display.id,
             *local,
             obstacle.canCarrySnow,
             {}});
    }
}

void AppendWindowTopCarriers(DesktopSnapshot          &snapshot,
                             const NativeDisplayRecord &display,
                             const DisplayWindowScene  &displayScene)
{
    if (displayScene.mode != DisplaySceneMode::normal)
        return;

    for (const WindowFragment &fragment : displayScene.fragments)
    {
        if (fragment.motionActive ||
            !HasPublishableWindowTopCarrier(display, fragment))
            continue;

        const CarrierId carrierId =
            MakeWindowTopCarrierId(fragment.id, display.id);
        for (const VisibleTopSpan &span : fragment.visibleTopSpans)
        {
            const std::optional<Rect> bounds =
                WindowTopCarrierBounds(display, fragment, span);
            if (!bounds)
                continue;
            // CarrierSurface is still the flat M2 support representation. A
            // one-ULP depth keeps it non-empty without reintroducing the old
            // full-window collision rectangle. The M4 fragment retains the
            // independent upward visibleHeightLimit for M5 rendering/piles.
            snapshot.carriers.push_back(
                {carrierId,
                 display.id,
                 *bounds,
                 true,
                 fragment.id,
                 {std::clamp(fragment.frameLocal.left,
                             0.0f, display.logicalSize.width),
                  std::clamp(fragment.frameLocal.right,
                             0.0f, display.logicalSize.width)},
                 span.visibleHeightLimit});
        }
    }
}

void AppendScreenGround(DesktopSnapshot           &snapshot,
                        const NativeDisplayRecord &display)
{
    const SceneUnit width  = display.logicalSize.width;
    const SceneUnit height = display.logicalSize.height;
    if (!(std::isfinite(width) && std::isfinite(height) && width > 0.0f &&
          height > 0.0f))
    {
        return;
    }

    // SnowSimulation currently models carriers as non-empty rectangles and
    // treats top >= display height as outside the scene. The predecessor of h
    // is therefore the exact representable support line closest to the screen
    // bottom without inventing a visible one-DIP inset.
    const SceneUnit groundTop = std::nextafter(height, 0.0f);
    if (!(groundTop < height))
        return;
    snapshot.carriers.push_back(
        {MakeScreenGroundCarrierId(display.id),
         display.id,
         {0.0f, groundTop, width, height},
         true});
}
}  // namespace

std::vector<DisplaySceneInput> BuildDisplaySceneInputs(
    const DisplayRegistry &displays,
    std::span<const DisplayTaskbarSceneState> taskbarStates)
{
    std::vector<DisplaySceneInput> result;
    result.reserve(displays.records().size());
    for (const NativeDisplayRecord &display : displays.records())
    {
        result.push_back({display.id,
                          display.logicalSize,
                          FindTaskbarHealth(display.id, taskbarStates)});
    }
    return result;
}

std::vector<WindowSceneInput> ProjectNativeWindowScene(
    const DisplayRegistry &displays,
    std::span<const NativeWindowSceneInput> nativeWindows)
{
    std::vector<WindowSceneInput> result;
    result.reserve(nativeWindows.size());
    for (const NativeWindowSceneInput &native : nativeWindows)
    {
        if (native.id.value == 0U ||
            !isFinite(native.desktopBoundsPixels) ||
            native.desktopBoundsPixels.empty())
        {
            continue;
        }

        const SceneUnit ownerWidth = native.desktopBoundsPixels.width();
        if (!(std::isfinite(ownerWidth) && ownerWidth > 0.0f))
            continue;

        for (const NativeDisplayRecord &display : displays.records())
        {
            if (!(std::isfinite(display.scale) && display.scale > 0.0f))
                continue;
            const Rect monitorPixels = DisplayPixels(display);
            const Rect clipped = intersection(native.desktopBoundsPixels,
                                              monitorPixels);
            if (clipped.empty())
                continue;

            WindowSceneInput local;
            local.id = native.id;
            local.displayId = display.id;
            local.frameLocal = ProjectRect(display,
                                           native.desktopBoundsPixels);
            local.coverageLocal = ProjectRect(display, clipped);
            local.hasPhysicalTopEdge =
                native.desktopBoundsPixels.top >= monitorPixels.top &&
                native.desktopBoundsPixels.top < monitorPixels.bottom;
            local.ownerTopRange01 = {
                std::clamp((clipped.left - native.desktopBoundsPixels.left) /
                               ownerWidth,
                           0.0f,
                           1.0f),
                std::clamp((clipped.right - native.desktopBoundsPixels.left) /
                               ownerWidth,
                           0.0f,
                           1.0f)};
            local.zOrder = native.zOrder;
            local.role = native.role;
            local.workspaceHidden = native.workspaceHidden;
            local.occludesSnow = native.occludesSnow;
            local.canCarrySnow = native.canCarrySnow;
            local.motionActive = native.motionActive;
            local.participatesInWindowMode =
                native.participatesInWindowMode;
            local.foreground = native.foreground;
            local.accuracy = native.accuracy;
            local.approximationReason = native.approximationReason;
            result.push_back(local);
        }
    }
    return result;
}

WindowSceneSnapshot BuildWindowSceneSnapshot(
    const DisplayRegistry &displays,
    const WindowSceneCapture &capture,
    std::span<const DisplayTaskbarSceneState> taskbarStates)
{
    WindowSceneSnapshot snapshot = BuildWindowScene(
        BuildDisplaySceneInputs(displays, taskbarStates),
        ProjectNativeWindowScene(displays, capture.windows),
        capture.health,
        capture.workspaceVisibilityCapability);
    if (capture.health == SnapshotHealth::failed)
        return snapshot;

    for (const NativeWindowSceneInput &window : capture.windows)
    {
        if (window.id.value == 0U)
            continue;
        auto &ids = window.workspaceHidden
            ? snapshot.workspaceHiddenWindowIds
            : snapshot.activeWindowIds;
        ids.push_back(window.id);
    }
    const auto normalizeIds = [](std::vector<WindowId> &ids) {
        std::sort(ids.begin(), ids.end(), [](WindowId lhs, WindowId rhs) {
            return lhs.value < rhs.value;
        });
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    };
    normalizeIds(snapshot.activeWindowIds);
    normalizeIds(snapshot.workspaceHiddenWindowIds);
    snapshot.activeWindowIds.erase(
        std::remove_if(snapshot.activeWindowIds.begin(),
                       snapshot.activeWindowIds.end(),
                       [&snapshot](WindowId id) {
                           return std::binary_search(
                               snapshot.workspaceHiddenWindowIds.begin(),
                               snapshot.workspaceHiddenWindowIds.end(),
                               id,
                               [](WindowId lhs, WindowId rhs) {
                                   return lhs.value < rhs.value;
                               });
                       }),
        snapshot.activeWindowIds.end());
    return snapshot;
}

CarrierId MakeWindowTopCarrierId(WindowId  windowId,
                                 DisplayId displayId) noexcept
{
    return MakeCarrierId(kWindowTopDomain,
                         windowId.value,
                         displayId.value);
}

CarrierId MakeSystemCarrierId(DisplayId     displayId,
                              std::uint64_t stableKey) noexcept
{
    return MakeCarrierId(kSystemDomain, displayId.value, stableKey);
}

CarrierId MakeScreenGroundCarrierId(DisplayId displayId) noexcept
{
    return MakeCarrierId(kGroundDomain, displayId.value, 0U);
}

DesktopSnapshot DesktopSceneProjector::BuildSnapshot(
    const DisplayRegistry               &displays,
    const WindowSceneSnapshot           &windowScene,
    std::span<const SystemSceneObstacle> systemObstacles,
    POINT                                pointerPosition,
    bool                                 pointerValid,
    std::int64_t                         timestampNanoseconds)
{
    DesktopSnapshot snapshot;
    snapshot.revision             = ++revision_;
    snapshot.timestampNanoseconds = timestampNanoseconds;
    snapshot.displays           = displays.snapshots();
    snapshot.displayTransitions = displays.transitions();
    snapshot.windowObservationValid =
        windowScene.health != SnapshotHealth::failed;
    if (snapshot.windowObservationValid)
    {
        for (WindowId id : windowScene.activeWindowIds)
            snapshot.windowStates.push_back({id, WindowPresence::active});
        for (WindowId id : windowScene.workspaceHiddenWindowIds)
        {
            snapshot.windowStates.push_back(
                {id, WindowPresence::workspaceHidden});
        }
        std::sort(snapshot.windowStates.begin(),
                  snapshot.windowStates.end(),
                  [](const WindowStateSnapshot &lhs,
                     const WindowStateSnapshot &rhs) {
                      return lhs.id.value < rhs.id.value ||
                          (lhs.id.value == rhs.id.value &&
                           lhs.presence < rhs.presence);
                  });
        std::vector<WindowStateSnapshot> uniqueStates;
        uniqueStates.reserve(snapshot.windowStates.size());
        for (const WindowStateSnapshot state : snapshot.windowStates)
        {
            if (!uniqueStates.empty() &&
                uniqueStates.back().id == state.id)
            {
                // workspaceHidden is ordered after active and is therefore
                // the conservative winner if a malformed input duplicates an
                // identity in both sets.
                uniqueStates.back() = state;
            }
            else
            {
                uniqueStates.push_back(state);
            }
        }
        snapshot.windowStates = std::move(uniqueStates);
    }

    std::size_t visibleSpanCount = 0;
    for (const DisplayWindowScene &display : windowScene.displays)
    {
        for (const WindowFragment &fragment : display.fragments)
            visibleSpanCount += fragment.visibleTopSpans.size();
    }
    snapshot.carriers.reserve(systemObstacles.size() + visibleSpanCount +
                              displays.records().size());
    snapshot.windowSnowSupports.reserve(visibleSpanCount);

    for (const NativeDisplayRecord &display : displays.records())
    {
        const DisplayWindowScene *displayScene =
            FindDisplayScene(windowScene, display.id);
        const bool groundFallback =
            windowScene.health == SnapshotHealth::failed ||
            displayScene == nullptr ||
            displayScene->mode == DisplaySceneMode::groundFallback;
        const auto publishedDisplay = std::find_if(
            snapshot.displays.begin(),
            snapshot.displays.end(),
            [&display](const DisplaySnapshot &candidate) {
                return candidate.id == display.id;
            });
        if (publishedDisplay != snapshot.displays.end())
        {
            publishedDisplay->windowCarriersSuppressed =
                groundFallback ||
                displayScene->mode != DisplaySceneMode::normal;
        }
        if (snapshot.windowObservationValid && displayScene != nullptr &&
            displayScene->mode != DisplaySceneMode::groundFallback)
        {
            for (const WindowFragment &fragment : displayScene->fragments)
            {
                if (fragment.id.value == 0U ||
                    !(fragment.displayId == display.id))
                {
                    continue;
                }
                snapshot.windowSnowSupports.push_back(
                    {fragment.id,
                     display.id,
                     ClassifyWindowSnowSupport(display,
                                               *displayScene,
                                               fragment),
                     fragment.motionActive,
                     {std::clamp(fragment.frameLocal.left,
                                 0.0f, display.logicalSize.width),
                      std::clamp(fragment.frameLocal.right,
                                 0.0f, display.logicalSize.width)},
                     fragment.frameLocal.top});
            }
        }
        if (!groundFallback &&
            displayScene->mode == DisplaySceneMode::normal)
        {
            // System carriers are supplied only after the outer readiness
            // policy accepts them. Normal mode does not need the stricter
            // fullscreen popup proof.
            AppendSystemCarriers(snapshot,
                                 display,
                                 systemObstacles,
                                 false);
            AppendWindowTopCarriers(snapshot, display, *displayScene);
            for (const WindowFragment &fragment : displayScene->fragments)
            {
                // Only genuine opaque rectangular application windows may cut out
                // airborne snow or shield ground. Transparent/layered/tool/SnapBar
                // overlays (canCarrySnow == false) must never mask out upper-screen
                // snow during window drags, while real application windows remain
                // smoothly masked even while moving.
                if (fragment.id.value == 0U ||
                    !(fragment.displayId == display.id) ||
                    !fragment.occludesSnow || !fragment.canCarrySnow ||
                    fragment.role != WindowRole::application ||
                    !isFinite(fragment.coverageLocal) ||
                    fragment.coverageLocal.empty())
                {
                    continue;
                }
                snapshot.windowOverhangs.push_back(
                    {fragment.id, display.id, fragment.coverageLocal});
            }
        }
        else if (!groundFallback &&
                 displayScene->mode == DisplaySceneMode::fullscreenGround)
        {
            // A taskbar is the sole fullscreen exception, and only when the
            // native Shell/AppBar capture atomically proves that an auto-hide
            // surface is actually exposed above this display's fullscreen
            // foreground. Ordinary taskbars and window carriers stay hidden.
            AppendSystemCarriers(snapshot,
                                 display,
                                 systemObstacles,
                                 true);
        }

        // Every trusted display has a permanent fallback support. This is
        // also the only carrier at all in ground-fallback mode.
        AppendScreenGround(snapshot, display);
    }

    NormalizeWindowSnowSupports(snapshot);
    EnforceWindowCarrierSupportFacts(snapshot);

    if (pointerValid)
    {
        const std::optional<DisplayLocalPoint> local =
            displays.locateDesktopPoint(pointerPosition);
        if (local)
        {
            snapshot.pointer.valid     = true;
            snapshot.pointer.displayId = local->displayId;
            snapshot.pointer.position  = local->position;
        }
    }
    return snapshot;
}
}  // namespace yuki::windows
