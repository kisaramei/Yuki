#pragma once

#include "yuki/geometry/Types.h"
#include "yuki/scene/SceneTypes.h"

#include <windows.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace yuki::windows
{

struct NativeDisplayRecord
{
    DisplayId    id;
    HMONITOR     monitor = nullptr;
    RECT         monitorRect{};
    RECT         workRect{};
    UINT         dpi          = USER_DEFAULT_SCREEN_DPI;
    SceneUnit    scale        = 1.0f;
    Size         logicalSize{};
    bool         primary      = false;
    std::wstring deviceName;
    std::wstring stableKey;
};

struct DisplayLocalPoint
{
    DisplayId displayId;
    Vec2      position;
};

struct DisplayTopologyDiff
{
    std::vector<NativeDisplayRecord> added;
    std::vector<NativeDisplayRecord> updated;
    std::vector<NativeDisplayRecord> removed;

    [[nodiscard]] bool empty() const noexcept
    {
        return added.empty() && updated.empty() && removed.empty();
    }
};

struct DisplayEnumerationResult
{
    bool                             succeeded = false;
    DWORD                            error     = ERROR_SUCCESS;
    std::vector<NativeDisplayRecord> records;
};

[[nodiscard]] bool IsValidDisplayRecord(
    const NativeDisplayRecord &display) noexcept;

// Desktop points use half-open monitor ownership: the right and bottom edges
// belong to an adjacent display (if any), never to both.
[[nodiscard]] bool DisplayContainsDesktopPoint(
    const NativeDisplayRecord &display,
    POINT                      desktopPoint) noexcept;

[[nodiscard]] Vec2 DesktopPointToLocal(
    const NativeDisplayRecord &display,
    POINT                      desktopPoint) noexcept;

// Returns the corresponding desktop position in physical pixels. The result
// remains floating-point so fractional-DIP inputs round-trip without an
// implicit pixel rounding policy.
[[nodiscard]] Vec2 LocalPointToDesktop(
    const NativeDisplayRecord &display,
    Vec2                       localPoint) noexcept;

// Projects the complete rectangle without clipping. Callers that consume
// platform rectangles must intersect with monitorRect first when clipping is
// part of their contract.
[[nodiscard]] Rect DesktopRectToLocal(
    const NativeDisplayRecord &display,
    RECT                       desktopRect) noexcept;

[[nodiscard]] std::optional<Rect> ClipDesktopRectToLocal(
    const NativeDisplayRecord &display,
    RECT                       desktopRect) noexcept;

[[nodiscard]] std::optional<DisplayLocalPoint> LocateDesktopPoint(
    std::span<const NativeDisplayRecord> displays,
    POINT                                desktopPoint) noexcept;

[[nodiscard]] DisplaySnapshot ToDisplaySnapshot(
    const NativeDisplayRecord &display) noexcept;

[[nodiscard]] std::vector<DisplaySnapshot> BuildDisplaySnapshots(
    std::span<const NativeDisplayRecord> displays);

[[nodiscard]] std::vector<DisplayTransition> BuildDisplayTransitions(
    std::span<const NativeDisplayRecord> displays);

[[nodiscard]] std::optional<Vec2> MapAcrossDisplayTransition(
    const DisplayTransition &transition,
    Vec2                     sourcePosition) noexcept;

class DisplayRegistry
{
  public:
    [[nodiscard]] static DisplayEnumerationResult EnumerateNativeDisplays();

    // Enumerates and atomically replaces the logical topology only on success.
    [[nodiscard]] DisplayEnumerationResult refresh(DisplayTopologyDiff &diff);

    // Injectable native-enumeration commit seam. Failed, empty, and entirely
    // invalid native observations never replace the last known-good topology.
    [[nodiscard]] DisplayEnumerationResult applyEnumerationResult(
        DisplayEnumerationResult result,
        DisplayTopologyDiff     &diff);

    // Injectable reconciliation seam used by deterministic, HWND-free tests.
    // Invalid records are ignored. Identical desktop rectangles are one
    // logical target, including clone/mirror paths.
    [[nodiscard]] DisplayTopologyDiff reconcile(
        std::vector<NativeDisplayRecord> observedDisplays);

    [[nodiscard]] const std::vector<NativeDisplayRecord> &records() const
        noexcept
    {
        return records_;
    }

    [[nodiscard]] std::vector<DisplayTransition> transitions() const;

    [[nodiscard]] std::vector<DisplaySnapshot> snapshots() const;

    [[nodiscard]] std::optional<DisplayLocalPoint> locateDesktopPoint(
        POINT desktopPoint) const noexcept;

  private:
    struct StableIdBinding
    {
        std::wstring stableKey;
        DisplayId    id;
        std::uint64_t lastSeenRevision = 0;
    };

    [[nodiscard]] std::optional<DisplayId> findBoundId(
        const std::wstring &stableKey) const noexcept;
    void touchStableKey(const std::wstring &stableKey) noexcept;
    void bindStableKey(const std::wstring &stableKey, DisplayId id);
    void pruneInactiveStableIds(
        std::span<const NativeDisplayRecord> activeDisplays);

    static constexpr std::size_t kMaximumStableIdBindings = 256;
    std::vector<NativeDisplayRecord> records_;
    std::vector<StableIdBinding>     stableIds_;
    std::uint64_t                    nextDisplayId_ = 1;
    std::uint64_t                    reconcileRevision_ = 0;
};

}  // namespace yuki::windows
