#pragma once

#include "yuki/geometry/Types.h"

#include <cstdint>
#include <limits>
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
    // Complete physical support extent, independent of its visible spans.
    // An empty range preserves the legacy bounds-only contract.
    Range     physicalHorizontal{};
    SceneUnit visibleHeightLimit =
        (std::numeric_limits<SceneUnit>::infinity)();
};

struct PointerSample
{
    bool      valid = false;
    DisplayId displayId;
    Vec2      position;
};

struct WindowOverhangRect
{
    WindowId  windowId;
    DisplayId displayId;
    Rect      bounds;

    friend constexpr bool operator==(const WindowOverhangRect &,
                                     const WindowOverhangRect &) = default;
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

// One authoritative snow-support disposition for one native owner on one
// display.  A CarrierSurface describes currently publishable geometry; it is
// deliberately not used to infer why geometry is absent.  In particular, a
// live window can have no carrier because its top is fully occluded or because
// scene policy temporarily suppresses window carriers, while an ineligible or
// off-display owner must release previously landed snow.
enum class WindowSnowSupportState : std::uint8_t
{
    eligibleVisible,
    eligibleOccluded,
    eligibleSuppressed,
    ineligible,
};

struct WindowSnowSupportSnapshot
{
    WindowId               windowId;
    DisplayId              displayId;
    WindowSnowSupportState state = WindowSnowSupportState::ineligible;
    bool                   motionActive = false;
    Range                  physicalHorizontal{};
    SceneUnit              physicalTop =
        (std::numeric_limits<SceneUnit>::quiet_NaN)();

    friend constexpr bool operator==(
        const WindowSnowSupportSnapshot &lhs,
        const WindowSnowSupportSnapshot &rhs)
    {
        return lhs.windowId == rhs.windowId && lhs.displayId == rhs.displayId &&
            lhs.state == rhs.state && lhs.motionActive == rhs.motionActive &&
            lhs.physicalHorizontal == rhs.physicalHorizontal &&
            (lhs.physicalTop == rhs.physicalTop ||
             (lhs.physicalTop != lhs.physicalTop &&
              rhs.physicalTop != rhs.physicalTop));
    }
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
    // Valid atomically with windowStates.  At most one record may exist for
    // each (windowId, displayId) pair.
    std::vector<WindowSnowSupportSnapshot> windowSnowSupports;
    std::vector<WindowOverhangRect>        windowOverhangs;
    PointerSample                          pointer;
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
    std::uint64_t                          revision             = 0;
    std::int64_t                           timestampNanoseconds = 0;
    std::vector<DisplaySnapshot>           displays;
    std::vector<DisplayTransition>         displayTransitions;
    std::vector<CarrierSurface>            carriers;
    bool                                   windowObservationValid = false;
    std::vector<WindowStateSnapshot>       windowStates;
    std::vector<WindowSnowSupportSnapshot> windowSnowSupports;
    std::vector<WindowOverhangRect>        windowOverhangs;
    PointerState                           pointer;
};

}  // namespace yuki
