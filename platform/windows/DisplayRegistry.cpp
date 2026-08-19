#include "DisplayRegistry.h"

#include <shellscalingapi.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <limits>
#include <tuple>
#include <utility>

namespace yuki::windows
{
namespace
{
[[nodiscard]] bool IsNonEmptyRect(const RECT &rect) noexcept
{
    return rect.left < rect.right && rect.top < rect.bottom;
}

struct TaskbarEdgeMatch
{
    bool intersects = false;
    bool top = false;
    bool bottom = false;
    bool left = false;
    bool right = false;

    [[nodiscard]] bool docked() const noexcept
    {
        return top || bottom || left || right;
    }
};

[[nodiscard]] TaskbarDockEdge DockEdgeFromMatch(
    const TaskbarEdgeMatch &match) noexcept
{
    const int count = static_cast<int>(match.top) +
                      static_cast<int>(match.bottom) +
                      static_cast<int>(match.left) +
                      static_cast<int>(match.right);
    if (count != 1)
        return TaskbarDockEdge::none;
    if (match.top)
        return TaskbarDockEdge::top;
    if (match.bottom)
        return TaskbarDockEdge::bottom;
    if (match.left)
        return TaskbarDockEdge::left;
    return TaskbarDockEdge::right;
}

[[nodiscard]] TaskbarEdgeMatch ClassifyTaskbarFragment(
    const RECT &taskbar,
    const RECT &monitor) noexcept
{
    const RECT fragment{
        std::max(taskbar.left, monitor.left),
        std::max(taskbar.top, monitor.top),
        std::min(taskbar.right, monitor.right),
        std::min(taskbar.bottom, monitor.bottom)};
    if (!IsNonEmptyRect(fragment))
        return {};

    TaskbarEdgeMatch match;
    match.intersects = true;
    const bool horizontal =
        fragment.left == monitor.left && fragment.right == monitor.right &&
        fragment.bottom - fragment.top < monitor.bottom - monitor.top;
    if (horizontal)
    {
        match.top = fragment.top == monitor.top;
        match.bottom = fragment.bottom == monitor.bottom;
    }
    const bool vertical =
        fragment.top == monitor.top && fragment.bottom == monitor.bottom &&
        fragment.right - fragment.left < monitor.right - monitor.left;
    if (vertical)
    {
        match.left = fragment.left == monitor.left;
        match.right = fragment.right == monitor.right;
    }
    return match;
}

[[nodiscard]] bool WorkAreaReservesEdge(
    const NativeDisplayRecord &display,
    TaskbarDockEdge            edge) noexcept
{
    switch (edge)
    {
    case TaskbarDockEdge::top:
        return display.workRect.top > display.monitorRect.top;
    case TaskbarDockEdge::bottom:
        return display.workRect.bottom < display.monitorRect.bottom;
    case TaskbarDockEdge::left:
        return display.workRect.left > display.monitorRect.left;
    case TaskbarDockEdge::right:
        return display.workRect.right < display.monitorRect.right;
    case TaskbarDockEdge::none:
        return true;
    }
    return true;
}

[[nodiscard]] bool OuterSupportsEdge(const RECT &outer,
                                     const RECT &monitor,
                                     TaskbarDockEdge edge) noexcept
{
    switch (edge)
    {
    case TaskbarDockEdge::top:
        return outer.left == monitor.left && outer.right == monitor.right &&
               outer.top <= monitor.top && outer.bottom >= monitor.top;
    case TaskbarDockEdge::bottom:
        return outer.left == monitor.left && outer.right == monitor.right &&
               outer.top <= monitor.bottom && outer.bottom >= monitor.bottom;
    case TaskbarDockEdge::left:
        return outer.top == monitor.top && outer.bottom == monitor.bottom &&
               outer.left <= monitor.left && outer.right >= monitor.left;
    case TaskbarDockEdge::right:
        return outer.top == monitor.top && outer.bottom == monitor.bottom &&
               outer.left <= monitor.right && outer.right >= monitor.right;
    case TaskbarDockEdge::none:
        return false;
    }
    return false;
}

[[nodiscard]] TaskbarDockEdge ClassifyWhollyOffscreenTaskbar(
    const RECT &outer,
    const RECT &region,
    const RECT &monitor) noexcept
{
    const bool horizontalSpan =
        region.left == monitor.left && region.right == monitor.right;
    if (horizontalSpan)
    {
        if (region.bottom <= monitor.top &&
            OuterSupportsEdge(outer, monitor, TaskbarDockEdge::top))
            return TaskbarDockEdge::top;
        if (region.top >= monitor.bottom &&
            OuterSupportsEdge(outer, monitor, TaskbarDockEdge::bottom))
            return TaskbarDockEdge::bottom;
    }

    const bool verticalSpan =
        region.top == monitor.top && region.bottom == monitor.bottom;
    if (verticalSpan)
    {
        if (region.right <= monitor.left &&
            OuterSupportsEdge(outer, monitor, TaskbarDockEdge::left))
            return TaskbarDockEdge::left;
        if (region.left >= monitor.right &&
            OuterSupportsEdge(outer, monitor, TaskbarDockEdge::right))
            return TaskbarDockEdge::right;
    }
    return TaskbarDockEdge::none;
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
    return L"DESKTOP:" + std::to_wstring(rect.left) + L"," +
           std::to_wstring(rect.top) + L"," + std::to_wstring(rect.right) +
           L"," + std::to_wstring(rect.bottom);
}

[[nodiscard]] std::wstring MakeFallbackKey(
    const NativeDisplayRecord &display)
{
    if (!display.deviceName.empty())
        return L"GDI:" + NormalizeStableKey(display.deviceName);
    return MakeRectFallbackKey(display.monitorRect);
}

void PreferRepresentative(NativeDisplayRecord &current,
                          NativeDisplayRecord  candidate);

// A fallback observation has no DisplayConfig source identity. Collapse clone
// records by their identical logical desktop rectangle first, then require the
// remaining GDI/rectangle aliases to be one-to-one with logical targets.
[[nodiscard]] bool NormalizeFallbackObservation(
    std::vector<NativeDisplayRecord> &records)
{
    std::vector<NativeDisplayRecord> logicalTargets;
    logicalTargets.reserve(records.size());
    for (NativeDisplayRecord record : records)
    {
        record.deviceName = NormalizeStableKey(std::move(record.deviceName));
        record.stableKey.clear();
        const auto duplicate = std::find_if(
            logicalTargets.begin(),
            logicalTargets.end(),
            [&record](const NativeDisplayRecord &candidate) {
                return RectsEqual(candidate.monitorRect, record.monitorRect);
            });
        if (duplicate == logicalTargets.end())
            logicalTargets.push_back(std::move(record));
        else
            PreferRepresentative(*duplicate, std::move(record));
    }

    std::vector<std::wstring> aliases;
    aliases.reserve(logicalTargets.size());
    for (const NativeDisplayRecord &target : logicalTargets)
    {
        const std::wstring alias = MakeFallbackKey(target);
        if (std::find(aliases.begin(), aliases.end(), alias) != aliases.end())
            return false;
        aliases.push_back(alias);
    }

    records = std::move(logicalTargets);
    return true;
}

[[nodiscard]] bool FallbackTopologyEquivalent(
    std::span<const NativeDisplayRecord> observed,
    std::span<const NativeDisplayRecord> lastKnownGood)
{
    if (observed.size() != lastKnownGood.size())
        return false;

    std::vector<bool> matched(lastKnownGood.size(), false);
    for (const NativeDisplayRecord &entry : observed)
    {
        const std::wstring fallbackKey = MakeFallbackKey(entry);
        const std::wstring normalizedDevice =
            NormalizeStableKey(entry.deviceName);
        bool found = false;
        for (std::size_t index = 0; index < lastKnownGood.size(); ++index)
        {
            if (matched[index])
                continue;
            const NativeDisplayRecord &previous = lastKnownGood[index];
            if (MakeFallbackKey(previous) == fallbackKey &&
                NormalizeStableKey(previous.deviceName) == normalizedDevice &&
                RectsEqual(entry.monitorRect, previous.monitorRect) &&
                RectsEqual(entry.workRect, previous.workRect) &&
                entry.dpi == previous.dpi && entry.scale == previous.scale &&
                entry.logicalSize == previous.logicalSize &&
                entry.primary == previous.primary)
            {
                matched[index] = true;
                found = true;
                break;
            }
        }
        if (!found)
            return false;
    }
    return true;
}

[[nodiscard]] std::wstring MakeDisplayConfigSourceKey(
    const DISPLAYCONFIG_PATH_SOURCE_INFO &source)
{
    return L"SOURCE:" +
           std::to_wstring(
               static_cast<std::uint32_t>(source.adapterId.HighPart)) +
           L":" + std::to_wstring(source.adapterId.LowPart) + L":" +
           std::to_wstring(source.id);
}

// QueryDisplayConfig is intentionally called once per native enumeration.
// Its complete result is merged only after EnumDisplayMonitors has finished.
[[nodiscard]] DisplayConfigSourceSnapshot
QueryDisplayConfigSourceSnapshot()
{
    DisplayConfigSourceSnapshot snapshot;
    UINT32 pathCount = 0;
    UINT32 modeCount = 0;
    constexpr UINT32 queryFlags = QDC_ONLY_ACTIVE_PATHS |
                                  QDC_VIRTUAL_MODE_AWARE;
    LONG result = GetDisplayConfigBufferSizes(queryFlags,
                                               &pathCount,
                                               &modeCount);
    if (result != ERROR_SUCCESS)
    {
        snapshot.error = static_cast<DWORD>(result);
        return snapshot;
    }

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
            const LONG resizeResult = GetDisplayConfigBufferSizes(
                queryFlags, &pathCount, &modeCount);
            if (resizeResult != ERROR_SUCCESS)
            {
                snapshot.error = static_cast<DWORD>(resizeResult);
                return snapshot;
            }
            continue;
        }
        if (result != ERROR_SUCCESS)
        {
            snapshot.error = static_cast<DWORD>(result);
            return snapshot;
        }

        paths.resize(returnedPathCount);
        modes.resize(returnedModeCount);
        snapshot.records.reserve(paths.size());
        for (const DISPLAYCONFIG_PATH_INFO &path : paths)
        {
            DISPLAYCONFIG_SOURCE_DEVICE_NAME sourceName{};
            sourceName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
            sourceName.header.size = sizeof(sourceName);
            sourceName.header.adapterId = path.sourceInfo.adapterId;
            sourceName.header.id = path.sourceInfo.id;
            const LONG deviceInfoResult =
                DisplayConfigGetDeviceInfo(&sourceName.header);
            if (deviceInfoResult != ERROR_SUCCESS ||
                sourceName.viewGdiDeviceName[0] == L'\0')
            {
                // A successful QueryDisplayConfig call is still incomplete
                // when any returned path cannot be identified. Never splice
                // the remaining paths into an apparently valid topology.
                snapshot.records.clear();
                snapshot.error = deviceInfoResult != ERROR_SUCCESS
                                     ? static_cast<DWORD>(deviceInfoResult)
                                     : ERROR_INVALID_DATA;
                return snapshot;
            }

            // The display-config source is the logical desktop target. Clone
            // paths share this source even when several physical panels are
            // attached to it, so it is a better session key than HMONITOR or
            // a target's physical device path.
            DisplayConfigSourceRecord identity;
            identity.deviceName =
                NormalizeStableKey(sourceName.viewGdiDeviceName);
            identity.sourceKey = MakeDisplayConfigSourceKey(path.sourceInfo);

            const bool virtualModeAware =
                (path.flags & DISPLAYCONFIG_PATH_SUPPORT_VIRTUAL_MODE) != 0;
            const UINT32 modeIndex = virtualModeAware
                                         ? path.sourceInfo.sourceModeInfoIdx
                                         : path.sourceInfo.modeInfoIdx;
            const bool invalidModeIndex =
                virtualModeAware
                    ? modeIndex == DISPLAYCONFIG_PATH_SOURCE_MODE_IDX_INVALID
                    : modeIndex == DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
            if (!invalidModeIndex && modeIndex < modes.size())
            {
                const DISPLAYCONFIG_MODE_INFO &mode = modes[modeIndex];
                const bool sameAdapter =
                    mode.adapterId.HighPart == path.sourceInfo.adapterId.HighPart &&
                    mode.adapterId.LowPart == path.sourceInfo.adapterId.LowPart;
                if (mode.infoType == DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE &&
                    sameAdapter && mode.id == path.sourceInfo.id &&
                    mode.sourceMode.width != 0 &&
                    mode.sourceMode.height != 0)
                {
                    const DisplayConfigDesktopExtent desktopSize =
                        DisplayConfigDesktopSize(
                        mode.sourceMode.width,
                        mode.sourceMode.height,
                        path.targetInfo.rotation);
                    const std::int64_t right =
                        static_cast<std::int64_t>(mode.sourceMode.position.x) +
                        desktopSize.width;
                    const std::int64_t bottom =
                        static_cast<std::int64_t>(mode.sourceMode.position.y) +
                        desktopSize.height;
                    if (right <= std::numeric_limits<LONG>::max() &&
                        bottom <= std::numeric_limits<LONG>::max())
                    {
                        identity.desktopRect = {
                            mode.sourceMode.position.x,
                            mode.sourceMode.position.y,
                            static_cast<LONG>(right),
                            static_cast<LONG>(bottom)};
                        identity.hasDesktopRect = true;
                    }
                }
            }
            // Keep every path here. The pure merge step detects duplicates and
            // contradictions atomically instead of silently choosing one.
            snapshot.records.push_back(std::move(identity));
        }
        snapshot.querySucceeded = true;
        snapshot.error          = ERROR_SUCCESS;
        return snapshot;
    }
    snapshot.error = ERROR_INSUFFICIENT_BUFFER;
    return snapshot;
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

DisplayConfigDesktopExtent DisplayConfigDesktopSize(
    UINT32 sourceWidth,
    UINT32 sourceHeight,
    DISPLAYCONFIG_ROTATION targetRotation) noexcept
{
    // The active CCD path reports source-surface dimensions in the target's
    // unrotated axes on the hardware exercised by M3. Convert quarter-turn
    // targets to the desktop-axis extent before comparing with rcMonitor.
    const bool quarterTurn =
        targetRotation == DISPLAYCONFIG_ROTATION_ROTATE90 ||
        targetRotation == DISPLAYCONFIG_ROTATION_ROTATE270;
    return {quarterTurn ? sourceHeight : sourceWidth,
            quarterTurn ? sourceWidth : sourceHeight};
}

DisplayRollbackState ClassifyDisplayRollbackState(
    bool mutationsRestored,
    bool hadLastKnownGood,
    bool lastKnownGoodTopologyExact,
    bool registryEmpty,
    bool overlaysEmpty) noexcept
{
    if (!mutationsRestored)
        return DisplayRollbackState::failed;
    if (hadLastKnownGood)
    {
        return lastKnownGoodTopologyExact
                   ? DisplayRollbackState::lastKnownGood
                   : DisplayRollbackState::failed;
    }
    return registryEmpty && overlaysEmpty ? DisplayRollbackState::empty
                                          : DisplayRollbackState::failed;
}

DisplayEnumerationResult MergeDisplayConfigSourceSnapshot(
    DisplayEnumerationResult    monitorObservation,
    DisplayConfigSourceSnapshot sourceSnapshot)
{
    if (!monitorObservation.succeeded)
        return monitorObservation;

    const auto rejectObservation = [&monitorObservation](DWORD error) {
        monitorObservation.succeeded = false;
        monitorObservation.error     = error;
        monitorObservation.records.clear();
        return monitorObservation;
    };

    // The native monitor half of the transaction must be complete before any
    // clone records are collapsed by desktop rectangle. Otherwise a valid
    // representative could silently hide an invalid sibling and turn a mixed
    // observation into an apparently trustworthy logical target.
    if (monitorObservation.records.empty() ||
        !std::all_of(monitorObservation.records.begin(),
                     monitorObservation.records.end(),
                     IsValidDisplayRecord))
    {
        return rejectObservation(ERROR_INVALID_DATA);
    }

    if (!sourceSnapshot.querySucceeded)
    {
        // QueryDisplayConfig can be unavailable transiently or on unusual
        // drivers. In that case all records consistently use their GDI alias.
        for (NativeDisplayRecord &display : monitorObservation.records)
            display.stableKey.clear();
        return monitorObservation;
    }

    struct SourceGroup
    {
        std::wstring       deviceName;
        std::wstring       sourceKey;
        std::vector<RECT>  desktopCandidates;
        std::size_t        logicalTarget =
            std::numeric_limits<std::size_t>::max();
    };

    // One CCD source may have several active target paths in clone mode. Keep
    // every distinct desktop-extent candidate in that source group: target
    // rotations may differ even though the paths name the same GDI source and
    // exact source key.
    std::vector<SourceGroup> sourceGroups;
    sourceGroups.reserve(sourceSnapshot.records.size());
    for (DisplayConfigSourceRecord source : sourceSnapshot.records)
    {
        source.deviceName = NormalizeStableKey(std::move(source.deviceName));
        source.sourceKey  = NormalizeStableKey(std::move(source.sourceKey));
        if (source.deviceName.empty() || source.sourceKey.empty())
            return rejectObservation(ERROR_INVALID_DATA);
        if (!source.hasDesktopRect ||
            !IsNonEmptyRect(source.desktopRect))
        {
            return rejectObservation(ERROR_RETRY);
        }

        const auto sameSourceKey = std::find_if(
            sourceGroups.begin(),
            sourceGroups.end(),
            [&source](const SourceGroup &entry) {
                return entry.sourceKey == source.sourceKey &&
                       entry.deviceName != source.deviceName;
            });
        if (sameSourceKey != sourceGroups.end())
            return rejectObservation(ERROR_INVALID_DATA);

        const auto existing = std::find_if(
            sourceGroups.begin(),
            sourceGroups.end(),
            [&source](const SourceGroup &entry) {
                return entry.deviceName == source.deviceName;
            });
        if (existing == sourceGroups.end())
        {
            SourceGroup group;
            group.deviceName = std::move(source.deviceName);
            group.sourceKey  = std::move(source.sourceKey);
            group.desktopCandidates.push_back(source.desktopRect);
            sourceGroups.push_back(std::move(group));
        }
        else if (existing->sourceKey != source.sourceKey)
        {
            return rejectObservation(ERROR_INVALID_DATA);
        }
        else
        {
            const bool duplicateCandidate = std::any_of(
                existing->desktopCandidates.begin(),
                existing->desktopCandidates.end(),
                [&source](const RECT &candidate) {
                    return RectsEqual(candidate, source.desktopRect);
                });
            if (!duplicateCandidate)
                existing->desktopCandidates.push_back(source.desktopRect);
        }
    }

    struct LogicalMonitor
    {
        NativeDisplayRecord      representative;
        std::vector<std::wstring> deviceAliases;
    };

    // EnumDisplayMonitors may expose more than one physical/GDI alias for a
    // cloned desktop surface. Collapse those aliases by the half-open desktop
    // rectangle before comparing with CCD, using the same deterministic
    // representative rule as reconciliation. A single GDI alias describing
    // two different logical rectangles is contradictory, not a clone.
    std::vector<LogicalMonitor> logicalMonitors;
    logicalMonitors.reserve(monitorObservation.records.size());
    for (NativeDisplayRecord display : monitorObservation.records)
    {
        display.deviceName = NormalizeStableKey(std::move(display.deviceName));
        if (display.deviceName.empty())
            return rejectObservation(ERROR_INVALID_DATA);

        const auto reusedAlias = std::find_if(
            logicalMonitors.begin(),
            logicalMonitors.end(),
            [&display](const LogicalMonitor &entry) {
                return !RectsEqual(entry.representative.monitorRect,
                                   display.monitorRect) &&
                       std::find(entry.deviceAliases.begin(),
                                 entry.deviceAliases.end(),
                                 display.deviceName) !=
                           entry.deviceAliases.end();
            });
        if (reusedAlias != logicalMonitors.end())
            return rejectObservation(ERROR_INVALID_DATA);

        const auto logical = std::find_if(
            logicalMonitors.begin(),
            logicalMonitors.end(),
            [&display](const LogicalMonitor &entry) {
                return RectsEqual(entry.representative.monitorRect,
                                  display.monitorRect);
            });
        if (logical == logicalMonitors.end())
        {
            LogicalMonitor target;
            target.representative = std::move(display);
            target.deviceAliases.push_back(target.representative.deviceName);
            logicalMonitors.push_back(std::move(target));
            continue;
        }

        if (std::find(logical->deviceAliases.begin(),
                      logical->deviceAliases.end(),
                      display.deviceName) == logical->deviceAliases.end())
        {
            logical->deviceAliases.push_back(display.deviceName);
        }
        PreferRepresentative(logical->representative, std::move(display));
    }

    if (logicalMonitors.empty() || sourceGroups.empty())
        return rejectObservation(ERROR_RETRY);

    // Every complete CCD source group must map to exactly one logical desktop
    // rectangle. Different source/device groups may map to the same rectangle
    // in clone mode, but no group may straddle two logical targets or describe
    // only geometry absent from the GDI observation.
    for (SourceGroup &source : sourceGroups)
    {
        std::vector<std::size_t> matches;
        for (const RECT &candidate : source.desktopCandidates)
        {
            for (std::size_t index = 0; index < logicalMonitors.size(); ++index)
            {
                if (!RectsEqual(candidate,
                                logicalMonitors[index]
                                    .representative.monitorRect) ||
                    std::find(matches.begin(), matches.end(), index) !=
                        matches.end())
                {
                    continue;
                }
                matches.push_back(index);
            }
        }
        if (matches.size() != 1)
            return rejectObservation(ERROR_RETRY);
        source.logicalTarget = matches.front();
    }

    std::vector<NativeDisplayRecord> normalized;
    normalized.reserve(logicalMonitors.size());
    for (std::size_t index = 0; index < logicalMonitors.size(); ++index)
    {
        LogicalMonitor &logical = logicalMonitors[index];
        const auto sourceForAlias = [&sourceGroups, index](
                                        const std::wstring &deviceName) {
            return std::find_if(
                sourceGroups.begin(),
                sourceGroups.end(),
                [&deviceName, index](const SourceGroup &source) {
                    return source.logicalTarget == index &&
                           source.deviceName == deviceName;
                });
        };

        // Each GDI alias in the logical target must be represented in the same
        // CCD snapshot. This preserves the atomic cross-topology guard while
        // still allowing additional physical CCD sources to clone that target.
        for (const std::wstring &alias : logical.deviceAliases)
        {
            if (sourceForAlias(alias) == sourceGroups.end())
                return rejectObservation(ERROR_RETRY);
        }

        const auto representativeSource =
            sourceForAlias(logical.representative.deviceName);
        if (representativeSource == sourceGroups.end())
            return rejectObservation(ERROR_RETRY);
        logical.representative.stableKey = representativeSource->sourceKey;
        normalized.push_back(std::move(logical.representative));
    }

    monitorObservation.records = std::move(normalized);
    monitorObservation.error = ERROR_SUCCESS;
    return monitorObservation;
}

bool IsValidDisplayRecord(const NativeDisplayRecord &display) noexcept
{
    return IsNonEmptyRect(display.monitorRect) && display.dpi != 0 &&
           std::isfinite(display.scale) && display.scale > 0.0f &&
           isFinite(display.logicalSize) && display.logicalSize.width > 0.0f &&
           display.logicalSize.height > 0.0f;
}

bool TaskbarRectsAreConsistentWithDisplays(
    std::span<const RECT>                taskbarRects,
    std::span<const NativeDisplayRecord> displays) noexcept
{
    return std::all_of(
        taskbarRects.begin(),
        taskbarRects.end(),
        [displays](const RECT &taskbar) {
            if (!IsNonEmptyRect(taskbar))
                return false;

            for (const NativeDisplayRecord &display : displays)
            {
                if (!IsValidDisplayRecord(display))
                    continue;

                const TaskbarEdgeMatch match =
                    ClassifyTaskbarFragment(taskbar, display.monitorRect);
                if (!match.intersects)
                    continue;
                if (!match.docked())
                    return false;
            }
            // Shell can briefly retain an off-desktop HWND. It has no
            // positive-area fragment and therefore cannot contaminate any
            // display-local scene; ignore it rather than inventing a 1:1
            // HWND-to-monitor requirement.
            return true;
        });
}

TaskbarRegionResolution ResolveShellTaskbarRegion(
    RECT                stableOuterRect,
    int                 nativeRegionKind,
    std::optional<RECT> nativeSimpleBounds,
    bool                trustedShellWindow,
    bool                regionOperationsSucceeded) noexcept
{
    TaskbarRegionResolution result;
    if (!trustedShellWindow || !regionOperationsSucceeded)
        return result;

    switch (nativeRegionKind)
    {
    case ERROR:
    {
        const std::int64_t width =
            static_cast<std::int64_t>(stableOuterRect.right) -
            stableOuterRect.left;
        const std::int64_t height =
            static_cast<std::int64_t>(stableOuterRect.bottom) -
            stableOuterRect.top;
        const std::int64_t maximumLong =
            static_cast<std::int64_t>((std::numeric_limits<LONG>::max)());
        if (width <= 0 || height <= 0 || width > maximumLong ||
            height > maximumLong)
        {
            result.status = TaskbarCarrierStatus::invalidOuter;
            return result;
        }
        result.status = TaskbarCarrierStatus::success;
        result.kind = TaskbarRegionKind::implicitRectangle;
        result.localRegionRect = {
            0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
        return result;
    }
    case NULLREGION:
        result.status = TaskbarCarrierStatus::success;
        result.kind = TaskbarRegionKind::nullRegion;
        return result;
    case SIMPLEREGION:
        if (!nativeSimpleBounds.has_value())
            return result;
        result.status = TaskbarCarrierStatus::success;
        result.kind = TaskbarRegionKind::simpleRegion;
        result.localRegionRect = *nativeSimpleBounds;
        return result;
    case COMPLEXREGION:
        result.status = TaskbarCarrierStatus::success;
        result.kind = TaskbarRegionKind::complexRegion;
        return result;
    default:
        return result;
    }
}

TaskbarCarrierGeometryResult EvaluateTaskbarCarrierGeometry(
    RECT                                 outerRect,
    RECT                                 localRegionRect,
    TaskbarRegionKind                    regionKind,
    std::span<const NativeDisplayRecord> displays) noexcept
{
    TaskbarCarrierGeometryResult result;
    switch (regionKind)
    {
    case TaskbarRegionKind::error:
        result.status = TaskbarCarrierStatus::regionError;
        return result;
    case TaskbarRegionKind::nullRegion:
        result.status = TaskbarCarrierStatus::nullRegion;
        return result;
    case TaskbarRegionKind::complexRegion:
        result.status = TaskbarCarrierStatus::complexRegion;
        return result;
    case TaskbarRegionKind::simpleRegion:
    case TaskbarRegionKind::implicitRectangle:
        break;
    }

    if (!IsNonEmptyRect(outerRect))
    {
        result.status = TaskbarCarrierStatus::invalidOuter;
        return result;
    }
    if (!IsNonEmptyRect(localRegionRect))
    {
        result.status = TaskbarCarrierStatus::emptyRegion;
        return result;
    }

    const std::int64_t outerWidth =
        static_cast<std::int64_t>(outerRect.right) - outerRect.left;
    const std::int64_t outerHeight =
        static_cast<std::int64_t>(outerRect.bottom) - outerRect.top;
    if (regionKind == TaskbarRegionKind::implicitRectangle &&
        (localRegionRect.left != 0 || localRegionRect.top != 0 ||
         static_cast<std::int64_t>(localRegionRect.right) != outerWidth ||
         static_cast<std::int64_t>(localRegionRect.bottom) != outerHeight))
    {
        // An implicit Shell rectangle is always the whole local window. Do not
        // let a caller use the marker to bless an arbitrary synthetic inset.
        result.status = TaskbarCarrierStatus::invalidObservation;
        return result;
    }
    if (localRegionRect.left < 0 || localRegionRect.top < 0 ||
        static_cast<std::int64_t>(localRegionRect.right) > outerWidth ||
        static_cast<std::int64_t>(localRegionRect.bottom) > outerHeight)
    {
        result.status = TaskbarCarrierStatus::regionOutOfBounds;
        return result;
    }

    const RECT rawEffectiveRect{
        outerRect.left + localRegionRect.left,
        outerRect.top + localRegionRect.top,
        outerRect.left + localRegionRect.right,
        outerRect.top + localRegionRect.bottom};

    const NativeDisplayRecord *owner = nullptr;
    TaskbarDockEdge             ownerEdge = TaskbarDockEdge::none;
    RECT                        visibleCarrier{};
    bool                        ownerHasCarrier = false;
    bool                        ownerEdgeReserved = false;
    bool                        invalidIntersection = false;
    std::size_t                 candidateCount = 0;
    std::size_t                 positiveIntersectionCount = 0;
    for (const NativeDisplayRecord &display : displays)
    {
        if (!IsValidDisplayRecord(display))
            continue;
        const RECT intersection{
            std::max(rawEffectiveRect.left, display.monitorRect.left),
            std::max(rawEffectiveRect.top, display.monitorRect.top),
            std::min(rawEffectiveRect.right, display.monitorRect.right),
            std::min(rawEffectiveRect.bottom, display.monitorRect.bottom)};
        const bool hasIntersection = IsNonEmptyRect(intersection);
        TaskbarDockEdge edge = TaskbarDockEdge::none;
        if (hasIntersection)
        {
            ++positiveIntersectionCount;
            if (positiveIntersectionCount > 1)
            {
                result.status = TaskbarCarrierStatus::multipleMonitors;
                return result;
            }
            edge = DockEdgeFromMatch(
                ClassifyTaskbarFragment(intersection, display.monitorRect));
            if (edge == TaskbarDockEdge::none ||
                !OuterSupportsEdge(outerRect, display.monitorRect, edge))
            {
                invalidIntersection = true;
                continue;
            }
        }
        else
        {
            edge = ClassifyWhollyOffscreenTaskbar(
                outerRect, rawEffectiveRect, display.monitorRect);
            if (edge == TaskbarDockEdge::none)
                continue;
        }

        ++candidateCount;
        if (candidateCount > 1)
        {
            result.status = TaskbarCarrierStatus::multipleMonitors;
            return result;
        }
        owner = &display;
        ownerEdge = edge;
        ownerHasCarrier = hasIntersection;
        visibleCarrier = hasIntersection ? intersection : RECT{};
        ownerEdgeReserved =
            !hasIntersection && WorkAreaReservesEdge(display, edge);
    }
    if (invalidIntersection)
    {
        result.status = TaskbarCarrierStatus::notFullSpanEdge;
        return result;
    }
    if (!owner)
    {
        result.status = TaskbarCarrierStatus::noMonitor;
        return result;
    }
    if (ownerEdgeReserved)
    {
        result.status = TaskbarCarrierStatus::offscreenEdgeReserved;
        return result;
    }

    result.status = TaskbarCarrierStatus::success;
    result.effectiveRect = visibleCarrier;
    result.displayId = owner->id;
    result.edge = ownerEdge;
    result.hasCarrier = ownerHasCarrier;
    return result;
}

TaskbarFullscreenExposureResult EvaluateTaskbarFullscreenExposure(
    const TaskbarGeometryRecord &record,
    const NativeDisplayRecord   &display,
    LONG                         tolerancePixels) noexcept
{
    TaskbarFullscreenExposureResult result;
    if (tolerancePixels < 0 || tolerancePixels > 2 ||
        !IsValidDisplayRecord(display) ||
        record.displayId != display.id || !record.hasCarrier ||
        (record.regionKind != TaskbarRegionKind::simpleRegion &&
         record.regionKind != TaskbarRegionKind::implicitRectangle) ||
        record.edge == TaskbarDockEdge::none ||
        !IsNonEmptyRect(record.localRegionRect) ||
        !IsNonEmptyRect(record.effectiveCarrierRect))
    {
        return result;
    }

    const RECT visible{
        std::max(record.effectiveCarrierRect.left, display.monitorRect.left),
        std::max(record.effectiveCarrierRect.top, display.monitorRect.top),
        std::min(record.effectiveCarrierRect.right, display.monitorRect.right),
        std::min(record.effectiveCarrierRect.bottom,
                 display.monitorRect.bottom)};
    if (!IsNonEmptyRect(visible) ||
        !RectsEqual(visible, record.effectiveCarrierRect))
    {
        return result;
    }

    std::int64_t nominalThickness = 0;
    std::int64_t visibleThickness = 0;
    bool fullSpanDocked = false;
    switch (record.edge)
    {
    case TaskbarDockEdge::top:
        nominalThickness = static_cast<std::int64_t>(
            record.localRegionRect.bottom) - record.localRegionRect.top;
        visibleThickness = static_cast<std::int64_t>(visible.bottom) -
            visible.top;
        fullSpanDocked = visible.left == display.monitorRect.left &&
            visible.right == display.monitorRect.right &&
            visible.top == display.monitorRect.top;
        break;
    case TaskbarDockEdge::bottom:
        nominalThickness = static_cast<std::int64_t>(
            record.localRegionRect.bottom) - record.localRegionRect.top;
        visibleThickness = static_cast<std::int64_t>(visible.bottom) -
            visible.top;
        fullSpanDocked = visible.left == display.monitorRect.left &&
            visible.right == display.monitorRect.right &&
            visible.bottom == display.monitorRect.bottom;
        break;
    case TaskbarDockEdge::left:
        nominalThickness = static_cast<std::int64_t>(
            record.localRegionRect.right) - record.localRegionRect.left;
        visibleThickness = static_cast<std::int64_t>(visible.right) -
            visible.left;
        fullSpanDocked = visible.top == display.monitorRect.top &&
            visible.bottom == display.monitorRect.bottom &&
            visible.left == display.monitorRect.left;
        break;
    case TaskbarDockEdge::right:
        nominalThickness = static_cast<std::int64_t>(
            record.localRegionRect.right) - record.localRegionRect.left;
        visibleThickness = static_cast<std::int64_t>(visible.right) -
            visible.left;
        fullSpanDocked = visible.top == display.monitorRect.top &&
            visible.bottom == display.monitorRect.bottom &&
            visible.right == display.monitorRect.right;
        break;
    case TaskbarDockEdge::none:
        return result;
    }

    const std::int64_t maximumLong =
        static_cast<std::int64_t>((std::numeric_limits<LONG>::max)());
    if (!fullSpanDocked || nominalThickness <= tolerancePixels ||
        nominalThickness > maximumLong || visibleThickness <= 0 ||
        visibleThickness > maximumLong ||
        visibleThickness > nominalThickness + tolerancePixels)
    {
        return result;
    }

    result.nominalThicknessPixels = static_cast<LONG>(nominalThickness);
    result.visibleThicknessPixels = static_cast<LONG>(visibleThickness);
    if (visibleThickness <= tolerancePixels)
    {
        result.state = TaskbarExposureState::hiddenWakeStrip;
    }
    else if (visibleThickness + tolerancePixels >= nominalThickness)
    {
        result.state = TaskbarExposureState::fullyExposed;
    }
    else
    {
        result.state = TaskbarExposureState::transitional;
    }
    return result;
}

TaskbarObservationValidationResult ValidateTaskbarGeometryObservation(
    std::span<const TaskbarGeometryRecord> records,
    std::span<const NativeDisplayRecord>   displays) noexcept
{
    const NativeDisplayRecord *primaryDisplay = nullptr;
    for (const NativeDisplayRecord &display : displays)
    {
        if (!display.primary || !IsValidDisplayRecord(display))
            continue;
        if (primaryDisplay)
            return {TaskbarCarrierStatus::invalidObservation, 0};
        primaryDisplay = &display;
    }

    bool sawPrimary = false;
    for (std::size_t index = 0; index < records.size(); ++index)
    {
        const TaskbarGeometryRecord &record = records[index];
        const auto owner = std::find_if(
            displays.begin(),
            displays.end(),
            [&record](const NativeDisplayRecord &display) {
                return display.id == record.displayId &&
                       IsValidDisplayRecord(display);
            });
        if (owner == displays.end() || record.edge == TaskbarDockEdge::none ||
            (record.hasCarrier != IsNonEmptyRect(record.effectiveCarrierRect)) ||
            (IsTaskbarSnowSurfaceVisible(record.snowSurfaceState) &&
             !record.hasCarrier) ||
            (record.explicitlyVisibleAboveFullscreen &&
             record.snowSurfaceState !=
                 TaskbarSnowSurfaceState::autoHideFullyExposed))
        {
            return {TaskbarCarrierStatus::invalidObservation, index};
        }
        if ((IsTaskbarSnowSurfaceVisible(record.snowSurfaceState) ||
             record.explicitlyVisibleAboveFullscreen) &&
            !EvaluateTaskbarFullscreenExposure(record, *owner).fullyExposed())
        {
            return {TaskbarCarrierStatus::invalidObservation, index};
        }
        if (record.primary)
        {
            if (!primaryDisplay || record.displayId != primaryDisplay->id)
                return {TaskbarCarrierStatus::invalidPrimaryOwner, index};
            if (sawPrimary)
                return {TaskbarCarrierStatus::duplicatePrimary, index};
            sawPrimary = true;
        }

        for (std::size_t previousIndex = 0; previousIndex < index;
             ++previousIndex)
        {
            const TaskbarGeometryRecord &previous = records[previousIndex];
            if (record.displayId == previous.displayId)
            {
                return {TaskbarCarrierStatus::duplicateDisplayRecord, index};
            }
            if (record.hasCarrier && previous.hasCarrier &&
                RectsEqual(record.effectiveCarrierRect,
                           previous.effectiveCarrierRect))
            {
                return {TaskbarCarrierStatus::duplicateEffectiveCarrier, index};
            }
        }
    }
    return {TaskbarCarrierStatus::success, 0};
}

bool TaskbarGeometrySetsEqual(
    std::span<const TaskbarGeometryRecord> first,
    std::span<const TaskbarGeometryRecord> second)
{
    if (first.size() != second.size())
        return false;
    std::vector<TaskbarGeometryRecord> left(first.begin(), first.end());
    std::vector<TaskbarGeometryRecord> right(second.begin(), second.end());
    const auto key = [](const TaskbarGeometryRecord &entry) {
        return std::tuple{
            entry.primary,
            entry.displayId.value,
            static_cast<int>(entry.regionKind),
            entry.outerRect.left,
            entry.outerRect.top,
            entry.outerRect.right,
            entry.outerRect.bottom,
            entry.localRegionRect.left,
            entry.localRegionRect.top,
            entry.localRegionRect.right,
            entry.localRegionRect.bottom,
            entry.effectiveCarrierRect.left,
            entry.effectiveCarrierRect.top,
            entry.effectiveCarrierRect.right,
            entry.effectiveCarrierRect.bottom,
            static_cast<int>(entry.edge),
            entry.hasCarrier,
            entry.explicitlyVisibleAboveFullscreen,
            static_cast<int>(entry.snowSurfaceState)};
    };
    const auto less = [&key](const TaskbarGeometryRecord &lhs,
                             const TaskbarGeometryRecord &rhs) {
        return key(lhs) < key(rhs);
    };
    std::sort(left.begin(), left.end(), less);
    std::sort(right.begin(), right.end(), less);
    return std::equal(
        left.begin(),
        left.end(),
        right.begin(),
        [&key](const TaskbarGeometryRecord &lhs,
               const TaskbarGeometryRecord &rhs) { return key(lhs) == key(rhs); });
}

bool TaskbarContinuityIsConsistentWithDisplays(
    std::span<const RECT>                previousTaskbarRects,
    std::span<const NativeDisplayRecord> previousDisplays,
    std::span<const RECT>                currentTaskbarRects,
    std::span<const NativeDisplayRecord> currentDisplays) noexcept
{
    if (!TaskbarRectsAreConsistentWithDisplays(previousTaskbarRects,
                                                previousDisplays) ||
        !TaskbarRectsAreConsistentWithDisplays(currentTaskbarRects,
                                                currentDisplays))
    {
        return false;
    }

    for (const NativeDisplayRecord &previous : previousDisplays)
    {
        if (!IsValidDisplayRecord(previous))
            continue;
        const auto current = std::find_if(
            currentDisplays.begin(),
            currentDisplays.end(),
            [&previous](const NativeDisplayRecord &candidate) {
                return candidate.id == previous.id;
            });
        if (current == currentDisplays.end() || !IsValidDisplayRecord(*current))
            continue;

        TaskbarEdgeMatch previousEdges;
        for (const RECT &taskbar : previousTaskbarRects)
        {
            const TaskbarEdgeMatch edge =
                ClassifyTaskbarFragment(taskbar, previous.monitorRect);
            previousEdges.top = previousEdges.top || edge.top;
            previousEdges.bottom = previousEdges.bottom || edge.bottom;
            previousEdges.left = previousEdges.left || edge.left;
            previousEdges.right = previousEdges.right || edge.right;
        }

        const bool requireTop = previousEdges.top &&
                                current->workRect.top > current->monitorRect.top;
        const bool requireBottom =
            previousEdges.bottom &&
            current->workRect.bottom < current->monitorRect.bottom;
        const bool requireLeft = previousEdges.left &&
                                 current->workRect.left > current->monitorRect.left;
        const bool requireRight =
            previousEdges.right &&
            current->workRect.right < current->monitorRect.right;
        if (!requireTop && !requireBottom && !requireLeft && !requireRight)
            continue;

        TaskbarEdgeMatch currentEdges;
        for (const RECT &taskbar : currentTaskbarRects)
        {
            const TaskbarEdgeMatch edge =
                ClassifyTaskbarFragment(taskbar, current->monitorRect);
            currentEdges.top = currentEdges.top || edge.top;
            currentEdges.bottom = currentEdges.bottom || edge.bottom;
            currentEdges.left = currentEdges.left || edge.left;
            currentEdges.right = currentEdges.right || edge.right;
        }
        if ((requireTop && !currentEdges.top) ||
            (requireBottom && !currentEdges.bottom) ||
            (requireLeft && !currentEdges.left) ||
            (requireRight && !currentEdges.right))
        {
            return false;
        }
    }
    return true;
}

bool PrimaryTaskbarContinuityIsConsistentWithDisplays(
    std::span<const RECT>                previousPrimaryTaskbarRects,
    std::span<const RECT>                currentPrimaryTaskbarRects,
    std::span<const NativeDisplayRecord> currentDisplays) noexcept
{
    if (!TaskbarRectsAreConsistentWithDisplays(currentPrimaryTaskbarRects,
                                                currentDisplays))
    {
        return false;
    }

    bool foundPrimary = false;
    bool requiresTray = false;
    for (const NativeDisplayRecord &display : currentDisplays)
    {
        if (!display.primary || !IsValidDisplayRecord(display))
            continue;
        foundPrimary = true;

        const bool reserveTop = display.workRect.top > display.monitorRect.top;
        const bool reserveBottom =
            display.workRect.bottom < display.monitorRect.bottom;
        const bool reserveLeft =
            display.workRect.left > display.monitorRect.left;
        const bool reserveRight =
            display.workRect.right < display.monitorRect.right;
        requiresTray = requiresTray || reserveTop || reserveBottom ||
                       reserveLeft || reserveRight;
    }
    if (!foundPrimary)
        return false;

    bool hasOnDesktopPrimaryTray = false;
    for (const RECT &taskbar : currentPrimaryTaskbarRects)
    {
        bool intersectsDesktop = false;
        bool docksOnPrimary = false;
        for (const NativeDisplayRecord &display : currentDisplays)
        {
            if (!IsValidDisplayRecord(display))
                continue;
            const TaskbarEdgeMatch edge =
                ClassifyTaskbarFragment(taskbar, display.monitorRect);
            intersectsDesktop = intersectsDesktop || edge.intersects;
            if (!display.primary)
                continue;

            docksOnPrimary = docksOnPrimary || edge.docked();
        }
        if (intersectsDesktop && !docksOnPrimary)
            return false;
        hasOnDesktopPrimaryTray =
            hasOnDesktopPrimaryTray || (intersectsDesktop && docksOnPrimary);
    }
    // A Shell_TrayWnd rectangle that itself docks on the current primary is
    // direct ownership/geometry proof. rcWork may reserve a different edge for
    // a third-party appbar, so it must not override that direct observation.
    if (hasOnDesktopPrimaryTray)
        return true;
    if (requiresTray)
    {
        // No prior Shell_TrayWnd means an empty observation is a valid initial
        // LKG even when a third-party appbar reserves an edge.
        // A visible but wholly off-desktop Shell_TrayWnd is transitional, not
        // an empty observation, and must wait for the Shell geometry to settle.
        return previousPrimaryTaskbarRects.empty() &&
               currentPrimaryTaskbarRects.empty();
    }
    // Full work area: empty/all-off-desktop observations are valid. Every
    // on-desktop rectangle has already been required to dock on the primary.
    return true;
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
    {
        result.records = std::move(context.records);
        result = MergeDisplayConfigSourceSnapshot(
            std::move(result), QueryDisplayConfigSourceSnapshot());
    }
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

    // Native enumeration is one atomic observation. Silently discarding one
    // invalid monitor would turn a transient per-monitor failure into a false
    // unplug, so empty, all-invalid, and mixed-validity results are rejected.
    if (result.records.empty() ||
        !std::all_of(result.records.begin(),
                     result.records.end(),
                     IsValidDisplayRecord))
    {
        result.succeeded = false;
        result.error     = ERROR_INVALID_DATA;
        result.records.clear();
        diff = {};
        return result;
    }

    const bool fallbackOnly = std::all_of(
        result.records.begin(), result.records.end(), [](const auto &record) {
            return record.stableKey.empty();
        });
    const bool sourceOnly = std::all_of(
        result.records.begin(), result.records.end(), [](const auto &record) {
            return !record.stableKey.empty();
        });
    if (!fallbackOnly && !sourceOnly)
    {
        result.succeeded = false;
        result.error     = ERROR_INVALID_DATA;
        result.records.clear();
        diff = {};
        return result;
    }
    if (fallbackOnly && !NormalizeFallbackObservation(result.records))
    {
        result.succeeded = false;
        result.error     = ERROR_INVALID_DATA;
        result.records.clear();
        diff = {};
        return result;
    }
    if (fallbackOnly && !records_.empty() &&
        !FallbackTopologyEquivalent(result.records, records_))
    {
        result.succeeded = false;
        result.error     = ERROR_RETRY;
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
        std::min(observedDisplays.size(), kMaximumDisplayRecords));
    for (NativeDisplayRecord &display : observedDisplays)
    {
        if (!IsValidDisplayRecord(display))
            continue;

        display.deviceName = NormalizeStableKey(display.deviceName);
        display.stableKey  = NormalizeStableKey(display.stableKey);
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
    if (normalized.size() > kMaximumDisplayRecords)
        normalized.resize(kMaximumDisplayRecords);

    // Make room before assigning IDs. Only bindings absent from the desired
    // topology are eligible, so every accepted active display keeps its ID.
    pruneInactiveStableIds(normalized);

    for (NativeDisplayRecord &display : normalized)
    {
        const std::wstring sourceKey = display.stableKey;
        const std::wstring fallbackKey = MakeFallbackKey(display);
        auto sourceBound = sourceKey.empty() ? std::optional<DisplayId>{}
                                             : findBoundId(sourceKey);
        auto fallbackBound = findBoundId(fallbackKey);

        const auto currentByDevice = std::find_if(
            records_.begin(), records_.end(), [&display](const auto &entry) {
                return !display.deviceName.empty() &&
                       entry.deviceName == display.deviceName;
            });

        std::optional<DisplayId> id;
        if (!sourceKey.empty())
        {
            id = sourceBound;
            // Promote a fallback-only identity once its exact source becomes
            // known. Never reuse an ID that already owns a different source:
            // Windows may recycle a GDI DISPLAYn name for a new source.
            if (!id && currentByDevice != records_.end() &&
                !hasSourceIdentity(currentByDevice->id))
            {
                id = currentByDevice->id;
            }
            if (!id && fallbackBound &&
                !hasSourceIdentity(*fallbackBound))
            {
                id = fallbackBound;
            }
        }
        else
        {
            // A failed DisplayConfig query still describes the same active GDI
            // device. Prefer its current record, then the retained alias.
            if (currentByDevice != records_.end())
                id = currentByDevice->id;
            else
                id = fallbackBound;
        }
        if (!id)
            id = DisplayId{nextDisplayId_++};

        display.id = *id;
        if (!sourceKey.empty())
        {
            if (sourceBound && !(*sourceBound == *id))
                sourceBound.reset();
            if (!sourceBound)
                bindStableKey(sourceKey, *id, true);
            else
                touchStableKey(sourceKey);
            if (!fallbackBound)
            {
                bindStableKey(fallbackKey, *id, false);
            }
            else
            {
                if (!(*fallbackBound == *id))
                {
                    const auto fallbackAlias = std::find_if(
                        stableIds_.begin(),
                        stableIds_.end(),
                        [&fallbackKey](const StableIdBinding &binding) {
                            return binding.key == fallbackKey;
                        });
                    if (fallbackAlias != stableIds_.end())
                        fallbackAlias->id = *id;
                }
                touchStableKey(fallbackKey);
            }
        }
        else
        {
            if (!fallbackBound)
                bindStableKey(fallbackKey, *id, false);
            else
                touchStableKey(fallbackKey);
        }
        display.stableKey = preferredStableKey(*id);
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
            return binding.key == stableKey;
        });
    return found == stableIds_.end() ? std::nullopt
                                     : std::optional{found->id};
}

bool DisplayRegistry::hasSourceIdentity(DisplayId id) const noexcept
{
    return std::any_of(
        stableIds_.begin(), stableIds_.end(), [id](const auto &binding) {
            return binding.id == id && binding.sourceIdentity;
        });
}

std::wstring DisplayRegistry::preferredStableKey(DisplayId id) const
{
    const auto source = std::find_if(
        stableIds_.begin(), stableIds_.end(), [id](const auto &binding) {
            return binding.id == id && binding.sourceIdentity;
        });
    if (source != stableIds_.end())
        return source->key;
    const auto any = std::find_if(
        stableIds_.begin(), stableIds_.end(), [id](const auto &binding) {
            return binding.id == id;
        });
    return any == stableIds_.end() ? std::wstring{} : any->key;
}

void DisplayRegistry::bindStableKey(const std::wstring &stableKey,
                                    DisplayId           id,
                                    bool                sourceIdentity)
{
    stableIds_.push_back(
        {stableKey, id, reconcileRevision_, sourceIdentity});
}

void DisplayRegistry::touchStableKey(const std::wstring &stableKey) noexcept
{
    const auto found = std::find_if(
        stableIds_.begin(), stableIds_.end(), [&stableKey](const auto &binding) {
            return binding.key == stableKey;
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
                const std::wstring fallbackKey = MakeFallbackKey(display);
                return display.stableKey == binding.key ||
                       fallbackKey == binding.key;
            });
    };
    std::size_t missingBindings = 0;
    for (const NativeDisplayRecord &display : activeDisplays)
    {
        if (!display.stableKey.empty() &&
            !findBoundId(display.stableKey).has_value())
            ++missingBindings;
        if (!findBoundId(MakeFallbackKey(display)).has_value())
            ++missingBindings;
    }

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
