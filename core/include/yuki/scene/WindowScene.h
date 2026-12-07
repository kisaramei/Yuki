#pragma once

#include "yuki/scene/SceneTypes.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

namespace yuki
{

enum class WindowRole : std::uint8_t
{
    application,
    desktop,
    taskbar,
    tool,
    menu,
    notification,
    overlay,
    unknown,
};

enum class GeometryAccuracy : std::uint8_t
{
    exact,
    approximate,
};

// Reasons are flags because one window may, for example, be both layered and
// transparent.  `none` is the only exact value.
enum class ApproximationReason : std::uint32_t
{
    none           = 0,
    layered        = 1U << 0U,
    transparent    = 1U << 1U,
    toolWindow     = 1U << 2U,
    nonRectangular = 1U << 3U,
    accessDenied   = 1U << 4U,
    unknown        = 1U << 5U,
    dwmBoundsUnavailable   = 1U << 6U,
    classificationHeuristic = 1U << 7U,
    identityUnverified       = 1U << 8U,
};

[[nodiscard]] constexpr ApproximationReason operator|(
    ApproximationReason lhs,
    ApproximationReason rhs) noexcept
{
    return static_cast<ApproximationReason>(
        static_cast<std::uint32_t>(lhs) |
        static_cast<std::uint32_t>(rhs));
}

[[nodiscard]] constexpr bool hasApproximationReason(
    ApproximationReason reasons,
    ApproximationReason reason) noexcept
{
    return (static_cast<std::uint32_t>(reasons) &
            static_cast<std::uint32_t>(reason)) != 0U;
}

enum class SnapshotHealth : std::uint8_t
{
    healthy,
    degraded,
    failed,
};

enum class DisplaySceneMode : std::uint8_t
{
    normal,
    fullscreenGround,
    groundFallback,
};

// Taskbar observation is an independent input: a healthy window enumeration
// must never make a pending/stale taskbar carrier look ready (or vice versa).
enum class TaskbarSnapshotHealth : std::uint8_t
{
    ready,
    pending,
    recovered,
};

// Whether the platform can distinguish windows on another virtual workspace.
// `unavailable` is an explicit capability result, never an assertion that the
// hidden set is empty.
enum class WorkspaceVisibilityCapability : std::uint8_t
{
    unavailable,
    degraded,
    available,
};

// Core accepts display-local SceneUnit/DIP only. Desktop origins, native
// pixels and platform scale factors are deliberately owned by the platform
// projection layer.
struct DisplaySceneInput
{
    DisplayId id;
    Size      logicalSize;
    TaskbarSnapshotHealth taskbarHealth = TaskbarSnapshotHealth::ready;

    friend constexpr bool operator==(const DisplaySceneInput &,
                                     const DisplaySceneInput &) = default;
};

struct VisibleTopSpan
{
    // Horizontal half-open interval [begin, end), in display-local DIP.
    Range horizontal;
    // Available height above the physical top edge, in DIP.  Snow grows in
    // the negative-Y direction: a higher-Z window above this edge shortens
    // the limit, one covering the edge removes the span, and one below the
    // edge has no effect.
    SceneUnit visibleHeightLimit = 0.0f;

    friend constexpr bool operator==(const VisibleTopSpan &,
                                     const VisibleTopSpan &) = default;
};

// One platform-projected fragment on one display, entirely in display-local
// SceneUnit/DIP. zOrder zero is frontmost. frameLocal retains the complete
// native frame projected through this display, while coverageLocal is clipped
// to this display.
struct WindowSceneInput
{
    WindowId id;
    DisplayId displayId;
    Rect     frameLocal;
    Rect     coverageLocal;
    // True only when frameLocal.top is the native owner's physical top edge,
    // rather than a display clip boundary.
    bool hasPhysicalTopEdge = false;
    // Horizontal coverage on the complete owner top edge, normalized to
    // [0,1]. This survives mixed-DPI projection for later owner-edge sampling.
    Range ownerTopRange01{0.0f, 1.0f};
    std::uint32_t zOrder = 0;
    WindowRole role      = WindowRole::unknown;
    bool workspaceHidden          = false;
    bool occludesSnow             = true;
    bool canCarrySnow             = true;
    bool participatesInWindowMode = true;
    bool foreground               = false;
    GeometryAccuracy accuracy     = GeometryAccuracy::exact;
    ApproximationReason approximationReason = ApproximationReason::none;

    friend constexpr bool operator==(const WindowSceneInput &,
                                     const WindowSceneInput &) = default;
    bool motionActive = false;
};

struct WindowFragment
{
    WindowId  id;
    DisplayId displayId;
    // The complete native frame converted to this display's local DIP space.
    // It may be negative or extend beyond the display and therefore retains
    // the distinction between a physical window edge and a monitor clip.
    Rect frameLocal;
    // The frame clipped to this display, in the same local DIP space.
    Rect coverageLocal;
    bool hasPhysicalTopEdge = false;
    Range ownerTopRange01;
    // Sorted, disjoint spans on the real physical edge y=frameLocal.top.
    std::vector<VisibleTopSpan> visibleTopSpans;
    std::uint32_t zOrder = 0;
    WindowRole role      = WindowRole::unknown;
    bool occludesSnow             = true;
    bool canCarrySnow             = true;
    bool participatesInWindowMode = true;
    bool foreground               = false;
    GeometryAccuracy accuracy     = GeometryAccuracy::exact;
    ApproximationReason approximationReason = ApproximationReason::none;

    friend bool operator==(const WindowFragment &,
                           const WindowFragment &) = default;
    bool motionActive = false;
};

struct DisplayWindowScene
{
    DisplayId id;
    DisplaySceneMode mode = DisplaySceneMode::normal;
    TaskbarSnapshotHealth taskbarHealth = TaskbarSnapshotHealth::ready;
    // Front-to-back.  Non-carrying fragments stay in this collection so they
    // can occlude lower carrying edges.
    std::vector<WindowFragment> fragments;

    friend bool operator==(const DisplayWindowScene &,
                           const DisplayWindowScene &) = default;
};

struct WindowSceneSnapshot
{
    SnapshotHealth health = SnapshotHealth::healthy;
    WorkspaceVisibilityCapability workspaceVisibilityCapability =
        WorkspaceVisibilityCapability::unavailable;
    // Sorted and unique identities observed in the current workspace. This
    // includes windows that are currently outside every display, so a move
    // offscreen is not misreported as destruction by SceneTracker.
    std::vector<WindowId> activeWindowIds;
    // Sorted and unique. IDs remain observable for diagnostics even though
    // hidden windows never participate in display fragments.
    std::vector<WindowId> workspaceHiddenWindowIds;
    std::vector<DisplayWindowScene> displays;

    friend bool operator==(const WindowSceneSnapshot &,
                           const WindowSceneSnapshot &) = default;
};

inline constexpr SceneUnit kFullscreenEdgeTolerance = 2.0f;
inline constexpr float kFullscreenMinimumCoverageRatio = 0.99f;

[[nodiscard]] inline std::vector<Range> NormalizeTopEdgeRanges(
    std::vector<Range> ranges)
{
    ranges.erase(
        std::remove_if(ranges.begin(),
                       ranges.end(),
                       [](Range range) {
                           return !isFinite(range) || range.empty();
                       }),
        ranges.end());
    std::sort(ranges.begin(), ranges.end(), [](Range lhs, Range rhs) {
        return lhs.begin < rhs.begin ||
               (lhs.begin == rhs.begin && lhs.end < rhs.end);
    });

    std::vector<Range> normalized;
    normalized.reserve(ranges.size());
    for (const Range range : ranges)
    {
        if (normalized.empty() || range.begin > normalized.back().end)
        {
            normalized.push_back(range);
            continue;
        }
        normalized.back().end = std::max(normalized.back().end, range.end);
    }
    return normalized;
}

// Subtracts any covered half-open intervals without manufacturing contact at
// a shared endpoint.  Inputs need not be sorted or normalized.
[[nodiscard]] inline std::vector<Range> SubtractTopEdgeRanges(
    std::vector<Range> visible,
    std::vector<Range> covered)
{
    visible = NormalizeTopEdgeRanges(std::move(visible));
    covered = NormalizeTopEdgeRanges(std::move(covered));
    for (const Range blocker : covered)
    {
        std::vector<Range> remainder;
        remainder.reserve(visible.size() + 1U);
        for (const Range candidate : visible)
        {
            const Range overlap = intersection(candidate, blocker);
            if (overlap.empty())
            {
                remainder.push_back(candidate);
                continue;
            }
            if (candidate.begin < overlap.begin)
                remainder.push_back({candidate.begin, overlap.begin});
            if (overlap.end < candidate.end)
                remainder.push_back({overlap.end, candidate.end});
        }
        visible = std::move(remainder);
        if (visible.empty())
            break;
    }
    return NormalizeTopEdgeRanges(std::move(visible));
}

namespace window_scene_detail
{
[[nodiscard]] inline bool validDisplay(const DisplaySceneInput &display)
{
    return display.id.value != 0U && isFinite(display.logicalSize) &&
           display.logicalSize.width > 0.0f &&
           display.logicalSize.height > 0.0f;
}

[[nodiscard]] inline bool coversDisplay(const WindowFragment &fragment,
                                        const DisplaySceneInput &display)
{
    const SceneUnit width  = display.logicalSize.width;
    const SceneUnit height = display.logicalSize.height;
    // A spanning or intentionally oversized foreground window can cover a
    // display without any of its four physical edges lying on that display.
    const bool edgesContain =
        fragment.frameLocal.left <= kFullscreenEdgeTolerance &&
        fragment.frameLocal.top <= kFullscreenEdgeTolerance &&
        fragment.frameLocal.right >= width - kFullscreenEdgeTolerance &&
        fragment.frameLocal.bottom >= height - kFullscreenEdgeTolerance;
    const SceneUnit displayArea = width * height;
    const SceneUnit coveredArea = fragment.coverageLocal.width() *
                                  fragment.coverageLocal.height();
    return edgesContain && displayArea > 0.0f &&
           coveredArea / displayArea >= kFullscreenMinimumCoverageRatio;
}

[[nodiscard]] inline std::vector<VisibleTopSpan> visibleTopSpans(
    const WindowFragment &fragment,
    const std::vector<WindowFragment> &higherFragments)
{
    const SceneUnit top = fragment.frameLocal.top;
    const SceneUnit maximumHeight = top;
    if (maximumHeight < 0.0f)
        return {};

    std::vector<SceneUnit> boundaries = {fragment.coverageLocal.left,
                                         fragment.coverageLocal.right};
    for (const WindowFragment &higher : higherFragments)
    {
        if (!higher.occludesSnow || higher.coverageLocal.top > top)
        {
            continue;
        }
        const Range horizontalOverlap = intersection(
            Range{fragment.coverageLocal.left,
                  fragment.coverageLocal.right},
            Range{higher.coverageLocal.left,
                  higher.coverageLocal.right});
        if (!horizontalOverlap.empty())
        {
            boundaries.push_back(horizontalOverlap.begin);
            boundaries.push_back(horizontalOverlap.end);
        }
    }
    std::sort(boundaries.begin(), boundaries.end());
    boundaries.erase(std::unique(boundaries.begin(), boundaries.end()),
                     boundaries.end());

    std::vector<VisibleTopSpan> spans;
    for (std::size_t index = 1; index < boundaries.size(); ++index)
    {
        const Range horizontal{boundaries[index - 1U], boundaries[index]};
        if (horizontal.empty())
            continue;

        SceneUnit heightLimit = maximumHeight;
        bool edgeCovered = false;
        for (const WindowFragment &higher : higherFragments)
        {
            if (!higher.occludesSnow ||
                intersection(horizontal,
                             Range{higher.coverageLocal.left,
                                   higher.coverageLocal.right})
                    .empty() ||
                higher.coverageLocal.top > top)
            {
                continue;
            }
            if (top < higher.coverageLocal.bottom)
            {
                edgeCovered = true;
                break;
            }
            heightLimit = std::min(
                heightLimit, top - higher.coverageLocal.bottom);
        }
        if (edgeCovered)
            continue;

        if (!spans.empty() &&
            spans.back().horizontal.end == horizontal.begin &&
            spans.back().visibleHeightLimit == heightLimit)
        {
            spans.back().horizontal.end = horizontal.end;
        }
        else
        {
            spans.push_back({horizontal, heightLimit});
        }
    }
    return spans;
}
}  // namespace window_scene_detail

// Builds one immutable-value snapshot from geometry already projected into
// each owning display's local coordinates. Platform clipping and DPI
// conversion are intentionally outside this core contract.
[[nodiscard]] inline WindowSceneSnapshot BuildWindowScene(
    const std::vector<DisplaySceneInput> &displays,
    const std::vector<WindowSceneInput> &windows,
    SnapshotHealth health,
    WorkspaceVisibilityCapability workspaceVisibilityCapability =
        WorkspaceVisibilityCapability::unavailable)
{
    WindowSceneSnapshot snapshot;
    snapshot.health = health;
    snapshot.workspaceVisibilityCapability = workspaceVisibilityCapability;

    if (health != SnapshotHealth::failed)
    {
        for (const WindowSceneInput &window : windows)
        {
            if (window.id.value == 0U)
                continue;
            if (window.workspaceHidden)
                snapshot.workspaceHiddenWindowIds.push_back(window.id);
            else
                snapshot.activeWindowIds.push_back(window.id);
        }
    }
    const auto normalizeIds = [](std::vector<WindowId> &ids) {
        std::sort(ids.begin(), ids.end(), [](WindowId lhs, WindowId rhs) {
            return lhs.value < rhs.value;
        });
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    };
    normalizeIds(snapshot.activeWindowIds);
    std::sort(snapshot.workspaceHiddenWindowIds.begin(),
              snapshot.workspaceHiddenWindowIds.end(),
              [](WindowId lhs, WindowId rhs) {
                  return lhs.value < rhs.value;
              });
    snapshot.workspaceHiddenWindowIds.erase(
        std::unique(snapshot.workspaceHiddenWindowIds.begin(),
                    snapshot.workspaceHiddenWindowIds.end()),
        snapshot.workspaceHiddenWindowIds.end());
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

    std::vector<const WindowSceneInput *> ordered;
    ordered.reserve(windows.size());
    for (const WindowSceneInput &window : windows)
    {
        if (window.id.value != 0U && window.displayId.value != 0U &&
            !window.workspaceHidden && isFinite(window.frameLocal) &&
            !window.frameLocal.empty() && isFinite(window.coverageLocal) &&
            !window.coverageLocal.empty() &&
            isFinite(window.ownerTopRange01) &&
            !window.ownerTopRange01.empty() &&
            window.ownerTopRange01.begin >= 0.0f &&
            window.ownerTopRange01.end <= 1.0f)
        {
            ordered.push_back(&window);
        }
    }
    std::sort(ordered.begin(),
              ordered.end(),
              [](const WindowSceneInput *lhs,
                 const WindowSceneInput *rhs) {
                  return lhs->zOrder < rhs->zOrder ||
                         (lhs->zOrder == rhs->zOrder &&
                          lhs->id.value < rhs->id.value);
              });

    snapshot.displays.reserve(displays.size());
    for (const DisplaySceneInput &display : displays)
    {
        if (!window_scene_detail::validDisplay(display))
            continue;

        DisplayWindowScene displayScene;
        displayScene.id            = display.id;
        displayScene.taskbarHealth = display.taskbarHealth;
        if (health == SnapshotHealth::failed)
        {
            displayScene.mode = DisplaySceneMode::groundFallback;
            snapshot.displays.push_back(std::move(displayScene));
            continue;
        }

        displayScene.fragments.reserve(ordered.size());
        for (const WindowSceneInput *window : ordered)
        {
            if (!(window->displayId == display.id))
                continue;

            WindowFragment fragment;
            fragment.id          = window->id;
            fragment.displayId   = display.id;
            fragment.frameLocal  = window->frameLocal;
            fragment.coverageLocal = window->coverageLocal;
            fragment.hasPhysicalTopEdge = window->hasPhysicalTopEdge;
            fragment.ownerTopRange01 = window->ownerTopRange01;
            fragment.zOrder      = window->zOrder;
            fragment.role        = window->role;
            fragment.occludesSnow = window->occludesSnow;
            fragment.canCarrySnow = window->canCarrySnow;
            fragment.motionActive = window->motionActive;
            fragment.participatesInWindowMode =
                window->participatesInWindowMode;
            fragment.foreground          = window->foreground;
            fragment.accuracy            = window->accuracy;
            fragment.approximationReason = window->approximationReason;

            if (fragment.hasPhysicalTopEdge)
            {
                fragment.visibleTopSpans =
                    window_scene_detail::visibleTopSpans(
                        fragment, displayScene.fragments);
            }
            displayScene.fragments.push_back(std::move(fragment));
        }

        // Only the first eligible fragment is a fullscreen candidate.
        // Foreground metadata must not jump over a higher Z-order window.
        const WindowFragment *candidate = nullptr;
        for (const WindowFragment &fragment : displayScene.fragments)
        {
            if (fragment.participatesInWindowMode && fragment.occludesSnow)
            {
                candidate = &fragment;
                break;
            }
        }

        if (candidate != nullptr &&
            window_scene_detail::coversDisplay(*candidate, display))
        {
            displayScene.mode = DisplaySceneMode::fullscreenGround;
            // Fullscreen-ground intentionally has no window-top landing
            // surfaces; the display bottom remains its sole ground.
            for (WindowFragment &fragment : displayScene.fragments)
                fragment.visibleTopSpans.clear();
        }
        snapshot.displays.push_back(std::move(displayScene));
    }
    return snapshot;
}

}  // namespace yuki
