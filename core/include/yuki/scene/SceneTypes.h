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
};

// M2 deliberately carries a rectangle without interpreting native window
// identity, visibility fragments, DPI, or global-to-display coordinate maps.
struct CarrierSurface
{
    CarrierId id;
    DisplayId displayId;
    Rect      bounds;
    bool      canCarrySnow = true;
};

// This name lets a platform provider describe its one-to-one M2 conversion
// without introducing a second representation. Visibility splitting belongs
// to M4 and is intentionally absent here.
using WindowFragmentSnapshot = CarrierSurface;

struct PointerSample
{
    bool      valid = false;
    DisplayId displayId;
    Vec2      position;
};

struct DesktopSnapshot
{
    std::uint64_t               revision             = 0;
    // Monotonic nanoseconds in any process-local epoch. Only differences
    // between consecutive snapshots are observed.
    std::int64_t                timestampNanoseconds = 0;
    std::vector<DisplaySnapshot> displays;
    // The M2 legacy provider supplies carriers front-to-back. SceneTracker
    // preserves that order one-to-one.
    std::vector<CarrierSurface>  carriers;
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
    std::vector<CarrierSurface>  carriers;
    PointerState                 pointer;
};

}  // namespace yuki
