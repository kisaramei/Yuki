#pragma once

#include "yuki/geometry/Types.h"

#include <cstdint>
#include <vector>

namespace yuki
{

struct DisplayId
{
    std::uint64_t value = 0;

    friend constexpr bool operator==(const DisplayId &,
                                     const DisplayId &) = default;
};

// A platform provider owns the lifetime rules behind this value. A native
// handle alone is not stable because operating systems may reuse it after a
// window is destroyed.
struct WindowId
{
    std::uint64_t value = 0;

    friend constexpr bool operator==(const WindowId &,
                                     const WindowId &) = default;
};

struct CarrierId
{
    std::uint64_t value = 0;

    friend constexpr bool operator==(const CarrierId &,
                                     const CarrierId &) = default;
};

struct DisplaySnapshot
{
    DisplayId id;
    Size      logicalSize;
    Size      pixelSize;
    Vec2      devicePixelsPerLogicalUnit{1.0f, 1.0f};
    // True when the current scene policy intentionally withholds every
    // ordinary window carrier on this display (for example,
    // fullscreen-ground). This is transient scene state, not topology, and
    // must not trigger particle redistribution by itself.
    bool      windowCarriersSuppressed = false;
};

enum class DisplayEdge : std::uint8_t
{
    left,
    top,
    right,
    bottom,
};

struct Transform2D
{
    Vec2 scale{1.0f, 1.0f};
    Vec2 translation;

    [[nodiscard]] constexpr Vec2 apply(Vec2 point) const noexcept
    {
        return {point.x * scale.x + translation.x,
                point.y * scale.y + translation.y};
    }

    friend constexpr bool operator==(const Transform2D &,
                                     const Transform2D &) = default;
};

struct DisplayTransition
{
    DisplayId  sourceDisplayId;
    DisplayId  targetDisplayId;
    DisplayEdge sourceEdge = DisplayEdge::left;
    Range       sourceEdgeRange;
    DisplayEdge targetEdge = DisplayEdge::right;
    Range       targetEdgeRange;
    Transform2D sourceLocalToTargetLocal;
};

// M2 deliberately carries a rectangle without interpreting native window
// identity, visibility fragments, DPI, or global-to-display coordinate maps.
struct CarrierSurface
{
    CarrierId id;
    DisplayId displayId;
    Rect      bounds;
    bool      canCarrySnow = true;
    // Non-zero only for a window-top carrier. It lets the simulation retain
    // landed snow without rendering or melting it while an otherwise-live
    // owner has all of its top spans suppressed by fullscreen or complete
    // occlusion policy. A retired owner still releases its snow normally.
    WindowId  ownerWindowId{};
};

struct PointerSample
{
    bool      valid = false;
    DisplayId displayId;
    Vec2      position;
};

enum class WindowPresence : std::uint8_t
{
    active,
    workspaceHidden,
    retired,
};

struct WindowStateSnapshot
{
    WindowId id;
    WindowPresence presence = WindowPresence::active;

    friend constexpr bool operator==(const WindowStateSnapshot &,
                                     const WindowStateSnapshot &) = default;
};

struct DesktopSnapshot
{
    std::uint64_t               revision             = 0;
    // Monotonic nanoseconds in any process-local epoch. Only differences
    // between consecutive snapshots are observed.
    std::int64_t                timestampNanoseconds = 0;
    std::vector<DisplaySnapshot> displays;
    std::vector<DisplayTransition> displayTransitions;
    // The M2 legacy provider supplies carriers front-to-back. SceneTracker
    // preserves that order one-to-one.
    std::vector<CarrierSurface>  carriers;
    // False means the platform failed to produce an atomic window
    // observation; consumers must retain their last-known identity state.
    bool                         windowObservationValid = false;
    std::vector<WindowStateSnapshot> windowStates;
    PointerSample                pointer;
};

struct PointerState
{
    bool      valid  = false;
    bool      moving = false;
    DisplayId displayId;
    Vec2      position;
    Vec2      velocityPerSecond;
};

struct TrackedScene
{
    std::uint64_t                revision             = 0;
    std::int64_t                 timestampNanoseconds = 0;
    std::vector<DisplaySnapshot> displays;
    std::vector<DisplayTransition> displayTransitions;
    std::vector<CarrierSurface>  carriers;
    bool                         windowObservationValid = false;
    std::vector<WindowStateSnapshot> windowStates;
    PointerState                 pointer;
};

}  // namespace yuki
