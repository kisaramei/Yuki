#include "DisplayRegistry.h"

#include <shellscalingapi.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <utility>

namespace yuki::windows
{
namespace
{
[[nodiscard]] bool IsNonEmptyRect(const RECT &rect) noexcept
{
    return rect.left < rect.right && rect.top < rect.bottom;
}

[[nodiscard]] bool RectsEqual(const RECT &lhs, const RECT &rhs) noexcept
{
    return lhs.left == rhs.left && lhs.top == rhs.top &&
           lhs.right == rhs.right && lhs.bottom == rhs.bottom;
}

[[nodiscard]] bool RecordsEquivalent(const NativeDisplayRecord &lhs,
                                     const NativeDisplayRecord &rhs) noexcept
{
    return RectsEqual(lhs.monitorRect, rhs.monitorRect) &&
           RectsEqual(lhs.workRect, rhs.workRect) && lhs.dpi == rhs.dpi &&
           lhs.scale == rhs.scale && lhs.logicalSize == rhs.logicalSize &&
           lhs.primary == rhs.primary && lhs.deviceName == rhs.deviceName &&
           lhs.stableKey == rhs.stableKey && lhs.monitor == rhs.monitor;
}

[[nodiscard]] std::wstring NormalizeStableKey(std::wstring key)
{
    std::transform(key.begin(), key.end(), key.begin(), [](wchar_t value) {
        return static_cast<wchar_t>(std::towupper(value));
    });
    return key;
}

[[nodiscard]] std::wstring MakeRectFallbackKey(const RECT &rect)
{
    return L"desktop:" + std::to_wstring(rect.left) + L"," +
           std::to_wstring(rect.top) + L"," + std::to_wstring(rect.right) +
           L"," + std::to_wstring(rect.bottom);
}

[[nodiscard]] std::wstring MakeDisplayConfigSourceKey(
    const wchar_t *gdiDeviceName)
{
    UINT32 pathCount = 0;
    UINT32 modeCount = 0;
    constexpr UINT32 queryFlags = QDC_ONLY_ACTIVE_PATHS |
                                  QDC_VIRTUAL_MODE_AWARE;
    LONG result = GetDisplayConfigBufferSizes(queryFlags,
                                               &pathCount,
                                               &modeCount);
    if (result != ERROR_SUCCESS)
        return {};

    for (int attempt = 0; attempt < 3; ++attempt)
    {
        std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
        std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
        UINT32 returnedPathCount = pathCount;
        UINT32 returnedModeCount = modeCount;
        result = QueryDisplayConfig(queryFlags,
                                    &returnedPathCount,
                                    paths.data(),
                                    &returnedModeCount,
                                    modes.data(),
                                    nullptr);
        if (result == ERROR_INSUFFICIENT_BUFFER)
        {
            if (GetDisplayConfigBufferSizes(queryFlags,
                                            &pathCount,
                                            &modeCount) != ERROR_SUCCESS)
            {
                return {};
            }
            continue;
        }
        if (result != ERROR_SUCCESS)
            return {};

        paths.resize(returnedPathCount);
        for (const DISPLAYCONFIG_PATH_INFO &path : paths)
        {
            DISPLAYCONFIG_SOURCE_DEVICE_NAME sourceName{};
            sourceName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
            sourceName.header.size = sizeof(sourceName);
            sourceName.header.adapterId = path.sourceInfo.adapterId;
            sourceName.header.id = path.sourceInfo.id;
            if (DisplayConfigGetDeviceInfo(&sourceName.header) != ERROR_SUCCESS ||
                _wcsicmp(sourceName.viewGdiDeviceName, gdiDeviceName) != 0)
            {
                continue;
            }

            // The display-config source is the logical desktop target. Clone
            // paths share this source even when several physical panels are
            // attached to it, so it is a better session key than HMONITOR or
            // a target's physical device path.
            return L"source:" +
                   std::to_wstring(static_cast<std::uint32_t>(
                       path.sourceInfo.adapterId.HighPart)) +
                   L":" +
                   std::to_wstring(path.sourceInfo.adapterId.LowPart) + L":" +
                   std::to_wstring(path.sourceInfo.id);
        }
        return {};
    }
    return {};
}

[[nodiscard]] std::wstring EffectiveStableKey(
    const NativeDisplayRecord &display)
{
    if (!display.stableKey.empty())
        return NormalizeStableKey(display.stableKey);
    if (!display.deviceName.empty())
        return NormalizeStableKey(display.deviceName);
    return MakeRectFallbackKey(display.monitorRect);
}

[[nodiscard]] DWORD ErrorFromHResult(HRESULT result) noexcept
{
    if (HRESULT_FACILITY(result) == FACILITY_WIN32)
        return static_cast<DWORD>(HRESULT_CODE(result));
    return ERROR_GEN_FAILURE;
}

[[nodiscard]] std::optional<UINT> QueryEffectiveMonitorDpi(
    HMONITOR monitor,
    DWORD   &error) noexcept
{
    UINT dpiX = USER_DEFAULT_SCREEN_DPI;
    UINT dpiY = USER_DEFAULT_SCREEN_DPI;
    const HRESULT result =
        GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY);
    if (FAILED(result))
    {
        error = ErrorFromHResult(result);
        return std::nullopt;
    }
    if (dpiX == 0 || dpiY == 0)
    {
        error = ERROR_INVALID_DATA;
        return std::nullopt;
    }
    return dpiX;
}

[[nodiscard]] SceneUnit PxToLocal(LONG value, LONG origin, SceneUnit scale)
    noexcept
{
    return static_cast<SceneUnit>(value - origin) / scale;
}

[[nodiscard]] Range DesktopAxisRangeToLocal(LONG first,
                                             LONG last,
                                             LONG origin,
                                             SceneUnit scale) noexcept
{
    return {PxToLocal(first, origin, scale), PxToLocal(last, origin, scale)};
}

[[nodiscard]] bool HasSameDesktopRect(const NativeDisplayRecord &lhs,
                                      const NativeDisplayRecord &rhs) noexcept
{
    return RectsEqual(lhs.monitorRect, rhs.monitorRect);
}

void PreferRepresentative(NativeDisplayRecord &current,
                          NativeDisplayRecord  candidate)
{
    // EnumDisplayMonitors normally already reports one HMONITOR per logical
    // desktop target. This deterministic rule also handles injected mirror
    // records and unusual drivers that repeat the same logical rectangle.
    const auto candidateWins = [&]() noexcept {
        if (current.primary != candidate.primary)
            return candidate.primary;
        if (current.stableKey.empty() != candidate.stableKey.empty())
            return !candidate.stableKey.empty();
        if (current.stableKey != candidate.stableKey)
            return candidate.stableKey < current.stableKey;
        if (current.deviceName.empty() != candidate.deviceName.empty())
            return !candidate.deviceName.empty();
        return candidate.deviceName < current.deviceName;
    };
    if (candidateWins())
    {
        current = std::move(candidate);
    }
}

struct EnumerationContext
{
    std::vector<NativeDisplayRecord> records;
    DWORD                            error = ERROR_SUCCESS;
};

BOOL CALLBACK MonitorEnumerationCallback(HMONITOR monitor,
                                         HDC,
                                         LPRECT,
                                         LPARAM contextValue)
{
    auto &context = *reinterpret_cast<EnumerationContext *>(contextValue);

    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info))
    {
        context.error = GetLastError();
        return FALSE;
    }

    const auto dpi = QueryEffectiveMonitorDpi(monitor, context.error);
    if (!dpi)
        return FALSE;
    const SceneUnit scale = static_cast<SceneUnit>(*dpi) /
                            static_cast<SceneUnit>(USER_DEFAULT_SCREEN_DPI);
    NativeDisplayRecord record;
    record.monitor     = monitor;
    record.monitorRect = info.rcMonitor;
    record.workRect    = info.rcWork;
    record.dpi         = *dpi;
    record.scale       = scale;
    record.logicalSize = {
        static_cast<SceneUnit>(info.rcMonitor.right - info.rcMonitor.left) /
            scale,
        static_cast<SceneUnit>(info.rcMonitor.bottom - info.rcMonitor.top) /
            scale};
    record.primary    = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
    record.deviceName = info.szDevice;
    record.stableKey  = MakeDisplayConfigSourceKey(info.szDevice);
    if (record.stableKey.empty())
        record.stableKey = record.deviceName;
    context.records.push_back(std::move(record));
    return TRUE;
}

void AppendHorizontalTransitions(
    std::vector<DisplayTransition> &result,
    const NativeDisplayRecord      &lhs,
    const NativeDisplayRecord      &rhs,
    DisplayEdge                     lhsEdge,
    DisplayEdge                     rhsEdge)
{
    const LONG overlapFirst = std::max(lhs.monitorRect.top,
                                       rhs.monitorRect.top);
    const LONG overlapLast = std::min(lhs.monitorRect.bottom,
                                      rhs.monitorRect.bottom);
    if (overlapFirst >= overlapLast)
        return;

    const SceneUnit scaleRatio = lhs.scale / rhs.scale;
    const Vec2 translation{
        static_cast<SceneUnit>(lhs.monitorRect.left - rhs.monitorRect.left) /
            rhs.scale,
        static_cast<SceneUnit>(lhs.monitorRect.top - rhs.monitorRect.top) /
            rhs.scale};
    result.push_back({lhs.id,
                      rhs.id,
                      lhsEdge,
                      DesktopAxisRangeToLocal(overlapFirst,
                                              overlapLast,
                                              lhs.monitorRect.top,
                                              lhs.scale),
                      rhsEdge,
                      DesktopAxisRangeToLocal(overlapFirst,
                                              overlapLast,
                                              rhs.monitorRect.top,
                                              rhs.scale),
                      {{scaleRatio, scaleRatio}, translation}});
}

void AppendVerticalTransitions(std::vector<DisplayTransition> &result,
                               const NativeDisplayRecord      &upper,
                               const NativeDisplayRecord      &lower,
                               DisplayEdge                     upperEdge,
                               DisplayEdge                     lowerEdge)
{
    const LONG overlapFirst = std::max(upper.monitorRect.left,
                                       lower.monitorRect.left);
    const LONG overlapLast = std::min(upper.monitorRect.right,
                                      lower.monitorRect.right);
    if (overlapFirst >= overlapLast)
        return;

    const SceneUnit scaleRatio = upper.scale / lower.scale;
    const Vec2 translation{
        static_cast<SceneUnit>(upper.monitorRect.left - lower.monitorRect.left) /
            lower.scale,
        static_cast<SceneUnit>(upper.monitorRect.top - lower.monitorRect.top) /
            lower.scale};
    result.push_back({upper.id,
                      lower.id,
                      upperEdge,
                      DesktopAxisRangeToLocal(overlapFirst,
                                              overlapLast,
                                              upper.monitorRect.left,
                                              upper.scale),
                      lowerEdge,
                      DesktopAxisRangeToLocal(overlapFirst,
                                              overlapLast,
                                              lower.monitorRect.left,
                                              lower.scale),
                      {{scaleRatio, scaleRatio}, translation}});
}

}  // namespace

bool IsValidDisplayRecord(const NativeDisplayRecord &display) noexcept
{
    return IsNonEmptyRect(display.monitorRect) && display.dpi != 0 &&
           std::isfinite(display.scale) && display.scale > 0.0f &&
           isFinite(display.logicalSize) && display.logicalSize.width > 0.0f &&
           display.logicalSize.height > 0.0f;
}

bool DisplayContainsDesktopPoint(const NativeDisplayRecord &display,
                                 POINT desktopPoint) noexcept
{
    return desktopPoint.x >= display.monitorRect.left &&
           desktopPoint.x < display.monitorRect.right &&
           desktopPoint.y >= display.monitorRect.top &&
           desktopPoint.y < display.monitorRect.bottom;
}

Vec2 DesktopPointToLocal(const NativeDisplayRecord &display,
                         POINT desktopPoint) noexcept
{
    return {PxToLocal(desktopPoint.x, display.monitorRect.left, display.scale),
            PxToLocal(desktopPoint.y, display.monitorRect.top, display.scale)};
}

Vec2 LocalPointToDesktop(const NativeDisplayRecord &display,
                         Vec2 localPoint) noexcept
{
    return {static_cast<SceneUnit>(display.monitorRect.left) +
                localPoint.x * display.scale,
            static_cast<SceneUnit>(display.monitorRect.top) +
                localPoint.y * display.scale};
}

Rect DesktopRectToLocal(const NativeDisplayRecord &display,
                        RECT desktopRect) noexcept
{
    return {PxToLocal(desktopRect.left, display.monitorRect.left, display.scale),
            PxToLocal(desktopRect.top, display.monitorRect.top, display.scale),
            PxToLocal(desktopRect.right,
                      display.monitorRect.left,
                      display.scale),
            PxToLocal(desktopRect.bottom,
                      display.monitorRect.top,
                      display.scale)};
}

std::optional<Rect> ClipDesktopRectToLocal(
    const NativeDisplayRecord &display,
    RECT desktopRect) noexcept
{
    RECT clipped{std::max(desktopRect.left, display.monitorRect.left),
                 std::max(desktopRect.top, display.monitorRect.top),
                 std::min(desktopRect.right, display.monitorRect.right),
                 std::min(desktopRect.bottom, display.monitorRect.bottom)};
    if (!IsNonEmptyRect(clipped))
        return std::nullopt;
    return DesktopRectToLocal(display, clipped);
}

std::optional<DisplayLocalPoint> LocateDesktopPoint(
    std::span<const NativeDisplayRecord> displays,
    POINT                                desktopPoint) noexcept
{
    const auto found = std::find_if(
        displays.begin(), displays.end(), [desktopPoint](const auto &display) {
            return DisplayContainsDesktopPoint(display, desktopPoint);
        });
    if (found == displays.end())
        return std::nullopt;
    return DisplayLocalPoint{found->id,
                             DesktopPointToLocal(*found, desktopPoint)};
}

DisplaySnapshot ToDisplaySnapshot(const NativeDisplayRecord &display) noexcept
{
    return {display.id,
            display.logicalSize,
            {static_cast<SceneUnit>(display.monitorRect.right -
                                    display.monitorRect.left),
             static_cast<SceneUnit>(display.monitorRect.bottom -
                                    display.monitorRect.top)},
            {display.scale, display.scale}};
}

std::vector<DisplaySnapshot> BuildDisplaySnapshots(
    std::span<const NativeDisplayRecord> displays)
{
    std::vector<DisplaySnapshot> snapshots;
    snapshots.reserve(displays.size());
    for (const NativeDisplayRecord &display : displays)
    {
        if (IsValidDisplayRecord(display))
            snapshots.push_back(ToDisplaySnapshot(display));
    }
    return snapshots;
}

std::vector<DisplayTransition> BuildDisplayTransitions(
    std::span<const NativeDisplayRecord> displays)
{
    std::vector<DisplayTransition> result;
    for (std::size_t firstIndex = 0; firstIndex < displays.size(); ++firstIndex)
    {
        for (std::size_t secondIndex = firstIndex + 1;
             secondIndex < displays.size();
             ++secondIndex)
        {
            const NativeDisplayRecord &first  = displays[firstIndex];
            const NativeDisplayRecord &second = displays[secondIndex];
            if (!IsValidDisplayRecord(first) || !IsValidDisplayRecord(second) ||
                HasSameDesktopRect(first, second))
            {
                continue;
            }

            if (first.monitorRect.right == second.monitorRect.left)
            {
                AppendHorizontalTransitions(result,
                                            first,
                                            second,
                                            DisplayEdge::right,
                                            DisplayEdge::left);
                AppendHorizontalTransitions(result,
                                            second,
                                            first,
                                            DisplayEdge::left,
                                            DisplayEdge::right);
            }
            else if (second.monitorRect.right == first.monitorRect.left)
            {
                AppendHorizontalTransitions(result,
                                            first,
                                            second,
                                            DisplayEdge::left,
                                            DisplayEdge::right);
                AppendHorizontalTransitions(result,
                                            second,
                                            first,
                                            DisplayEdge::right,
                                            DisplayEdge::left);
            }

            if (first.monitorRect.bottom == second.monitorRect.top)
            {
                AppendVerticalTransitions(result,
                                          first,
                                          second,
                                          DisplayEdge::bottom,
                                          DisplayEdge::top);
                AppendVerticalTransitions(result,
                                          second,
                                          first,
                                          DisplayEdge::top,
                                          DisplayEdge::bottom);
            }
            else if (second.monitorRect.bottom == first.monitorRect.top)
            {
                AppendVerticalTransitions(result,
                                          first,
                                          second,
                                          DisplayEdge::top,
                                          DisplayEdge::bottom);
                AppendVerticalTransitions(result,
                                          second,
                                          first,
                                          DisplayEdge::bottom,
                                          DisplayEdge::top);
            }
        }
    }
    return result;
}

std::optional<Vec2> MapAcrossDisplayTransition(
    const DisplayTransition &transition,
    Vec2                     sourcePosition) noexcept
{
    const bool horizontalEdge = transition.sourceEdge == DisplayEdge::left ||
                                transition.sourceEdge == DisplayEdge::right;
    const SceneUnit along = horizontalEdge ? sourcePosition.y : sourcePosition.x;
    if (!transition.sourceEdgeRange.contains(along) ||
        transition.sourceEdgeRange.empty() ||
        transition.targetEdgeRange.empty())
    {
        return std::nullopt;
    }
    const Vec2 mapped = transition.sourceLocalToTargetLocal.apply(sourcePosition);
    constexpr SceneUnit edgeTolerance = 0.001f;
    const auto isAtMinimumEdge = [](SceneUnit value) noexcept {
        return std::fabs(value) <= edgeTolerance;
    };
    if (((transition.sourceEdge == DisplayEdge::left &&
          !isAtMinimumEdge(sourcePosition.x)) ||
         (transition.sourceEdge == DisplayEdge::top &&
          !isAtMinimumEdge(sourcePosition.y)) ||
         (transition.targetEdge == DisplayEdge::left &&
          !isAtMinimumEdge(mapped.x)) ||
         (transition.targetEdge == DisplayEdge::top &&
          !isAtMinimumEdge(mapped.y))))
    {
        return std::nullopt;
    }
    const SceneUnit mappedAlong = transition.targetEdge == DisplayEdge::left ||
                                          transition.targetEdge ==
                                              DisplayEdge::right
                                      ? mapped.y
                                      : mapped.x;
    if (!transition.targetEdgeRange.contains(mappedAlong))
        return std::nullopt;
    return mapped;
}

DisplayEnumerationResult DisplayRegistry::EnumerateNativeDisplays()
{
    EnumerationContext context;
    SetLastError(ERROR_SUCCESS);
    const BOOL succeeded = EnumDisplayMonitors(
        nullptr,
        nullptr,
        MonitorEnumerationCallback,
        reinterpret_cast<LPARAM>(&context));

    DisplayEnumerationResult result;
    result.succeeded = succeeded != FALSE;
    result.error = result.succeeded
                       ? ERROR_SUCCESS
                       : (context.error != ERROR_SUCCESS ? context.error
                                                         : GetLastError());
    if (result.succeeded)
        result.records = std::move(context.records);
    return result;
}

DisplayEnumerationResult DisplayRegistry::refresh(DisplayTopologyDiff &diff)
{
    return applyEnumerationResult(EnumerateNativeDisplays(), diff);
}

DisplayEnumerationResult DisplayRegistry::applyEnumerationResult(
    DisplayEnumerationResult result,
    DisplayTopologyDiff     &diff)
{
    if (!result.succeeded)
    {
        diff = {};
        return result;
    }

    const bool hasValidRecord = std::any_of(result.records.begin(),
                                            result.records.end(),
                                            IsValidDisplayRecord);
    if (!hasValidRecord)
    {
        result.succeeded = false;
        result.error     = ERROR_INVALID_DATA;
        result.records.clear();
        diff = {};
        return result;
    }

    diff           = reconcile(result.records);
    result.records = records_;
    return result;
}

DisplayTopologyDiff DisplayRegistry::reconcile(
    std::vector<NativeDisplayRecord> observedDisplays)
{
    ++reconcileRevision_;
    std::vector<NativeDisplayRecord> normalized;
    normalized.reserve(
        std::min(observedDisplays.size(), kMaximumStableIdBindings));
    for (NativeDisplayRecord &display : observedDisplays)
    {
        if (!IsValidDisplayRecord(display))
            continue;

        display.stableKey = EffectiveStableKey(display);
        const auto duplicate = std::find_if(
            normalized.begin(), normalized.end(), [&display](const auto &entry) {
                return HasSameDesktopRect(entry, display);
            });
        if (duplicate != normalized.end())
        {
            PreferRepresentative(*duplicate, std::move(display));
            continue;
        }
        normalized.push_back(std::move(display));
    }

    // A desktop cannot usefully expose an unbounded number of render targets.
    // Keep the accepted topology deterministic and bounded before allocating
    // session IDs. Real Windows topologies are far below this defensive cap.
    std::sort(normalized.begin(), normalized.end(), [](const auto &lhs,
                                                       const auto &rhs) {
        if (lhs.primary != rhs.primary)
            return lhs.primary;
        if (lhs.monitorRect.left != rhs.monitorRect.left)
            return lhs.monitorRect.left < rhs.monitorRect.left;
        if (lhs.monitorRect.top != rhs.monitorRect.top)
            return lhs.monitorRect.top < rhs.monitorRect.top;
        return lhs.stableKey < rhs.stableKey;
    });
    if (normalized.size() > kMaximumStableIdBindings)
        normalized.resize(kMaximumStableIdBindings);

    // Make room before assigning IDs. Only bindings absent from the desired
    // topology are eligible, so every accepted active display keeps its ID.
    pruneInactiveStableIds(normalized);

    for (NativeDisplayRecord &display : normalized)
    {
        const auto current = std::find_if(
            records_.begin(), records_.end(), [&display](const auto &entry) {
                return entry.stableKey == display.stableKey;
            });
        if (current != records_.end())
        {
            display.id = current->id;
            touchStableKey(display.stableKey);
            continue;
        }

        if (const auto bound = findBoundId(display.stableKey))
        {
            display.id = *bound;
            touchStableKey(display.stableKey);
        }
        else
        {
            display.id = DisplayId{nextDisplayId_++};
            bindStableKey(display.stableKey, display.id);
        }
    }

    DisplayTopologyDiff diff;
    for (const NativeDisplayRecord &display : normalized)
    {
        const auto old = std::find_if(
            records_.begin(), records_.end(), [&display](const auto &entry) {
                return entry.id == display.id;
            });
        if (old == records_.end())
            diff.added.push_back(display);
        else if (!RecordsEquivalent(*old, display))
            diff.updated.push_back(display);
    }
    for (const NativeDisplayRecord &display : records_)
    {
        const auto current = std::find_if(
            normalized.begin(), normalized.end(), [&display](const auto &entry) {
                return entry.id == display.id;
            });
        if (current == normalized.end())
            diff.removed.push_back(display);
    }

    std::sort(normalized.begin(), normalized.end(), [](const auto &lhs,
                                                       const auto &rhs) {
        if (lhs.monitorRect.left != rhs.monitorRect.left)
            return lhs.monitorRect.left < rhs.monitorRect.left;
        if (lhs.monitorRect.top != rhs.monitorRect.top)
            return lhs.monitorRect.top < rhs.monitorRect.top;
        return lhs.id.value < rhs.id.value;
    });
    records_ = std::move(normalized);
    return diff;
}

std::vector<DisplayTransition> DisplayRegistry::transitions() const
{
    return BuildDisplayTransitions(records_);
}

std::vector<DisplaySnapshot> DisplayRegistry::snapshots() const
{
    return BuildDisplaySnapshots(records_);
}

std::optional<DisplayLocalPoint> DisplayRegistry::locateDesktopPoint(
    POINT desktopPoint) const noexcept
{
    return LocateDesktopPoint(records_, desktopPoint);
}

std::optional<DisplayId> DisplayRegistry::findBoundId(
    const std::wstring &stableKey) const noexcept
{
    const auto found = std::find_if(
        stableIds_.begin(), stableIds_.end(), [&stableKey](const auto &binding) {
            return binding.stableKey == stableKey;
        });
    return found == stableIds_.end() ? std::nullopt
                                     : std::optional{found->id};
}

void DisplayRegistry::bindStableKey(const std::wstring &stableKey,
                                    DisplayId           id)
{
    stableIds_.push_back({stableKey, id, reconcileRevision_});
}

void DisplayRegistry::touchStableKey(const std::wstring &stableKey) noexcept
{
    const auto found = std::find_if(
        stableIds_.begin(), stableIds_.end(), [&stableKey](const auto &binding) {
            return binding.stableKey == stableKey;
        });
    if (found != stableIds_.end())
        found->lastSeenRevision = reconcileRevision_;
}

void DisplayRegistry::pruneInactiveStableIds(
    std::span<const NativeDisplayRecord> activeDisplays)
{
    const auto isActive = [&activeDisplays](const StableIdBinding &binding) {
        return std::any_of(
            activeDisplays.begin(),
            activeDisplays.end(),
            [&binding](const NativeDisplayRecord &display) {
                return display.stableKey == binding.stableKey;
            });
    };
    const std::size_t missingBindings = static_cast<std::size_t>(std::count_if(
        activeDisplays.begin(),
        activeDisplays.end(),
        [this](const NativeDisplayRecord &display) {
            return !findBoundId(display.stableKey).has_value();
        }));

    while (stableIds_.size() + missingBindings > kMaximumStableIdBindings)
    {
        const auto oldestInactive = std::min_element(
            stableIds_.begin(),
            stableIds_.end(),
            [&isActive](const StableIdBinding &lhs,
                        const StableIdBinding &rhs) {
                const bool lhsActive = isActive(lhs);
                const bool rhsActive = isActive(rhs);
                if (lhsActive != rhsActive)
                    return !lhsActive;
                return lhs.lastSeenRevision < rhs.lastSeenRevision;
            });
        if (oldestInactive == stableIds_.end() || isActive(*oldestInactive))
            break;
        stableIds_.erase(oldestInactive);
    }
}

}  // namespace yuki::windows
