#pragma once

#include "DesktopSceneProjector.h"
#include "DisplayRegistry.h"
#include "TaskbarSceneReadiness.h"
#include "WindowSceneProvider.h"
#include "WindowsLogger.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace yuki::windows
{

enum class VerifiedObstacleFailure
{
    none,
    beforeEnumeration,
    beforeGeometry,
    afterEnumeration,
    afterGeometry,
    changedDuringCapture,
    continuity,
    primaryContinuity,
};

struct TaskbarRegionDiagnostic
{
    bool                 available = false;
    bool                 primary   = false;
    DWORD                error     = ERROR_SUCCESS;
    TaskbarRegionKind    kind      = TaskbarRegionKind::error;
    TaskbarCarrierStatus status    = TaskbarCarrierStatus::regionError;
    RECT                 outerRect{};
    RECT                 localRegionRect{};
    RECT                 effectiveRect{};
};

struct VerifiedObstacleCapture
{
    bool                              succeeded               = false;
    bool                              currentTaskbarsVerified = false;
    DWORD                             error                   = ERROR_SUCCESS;
    VerifiedObstacleFailure           failure = VerifiedObstacleFailure::none;
    std::size_t                       beforeTaskbarCount = 0;
    std::size_t                       afterTaskbarCount  = 0;
    std::vector<RECT>                 taskbarRects;
    std::vector<RECT>                 primaryTaskbarRects;
    std::vector<TaskbarGeometryRecord> taskbarGeometries;
    TaskbarRegionDiagnostic           regionDiagnostic;
    std::vector<SystemSceneObstacle>  systemObstacles;
    std::uint64_t                     captureSequence = 0;
    std::uint64_t                     fingerprint     = 0;
};

struct TaskbarCarrierLogContext
{
    std::uint64_t  captureSequence = 0;
    std::uint64_t  fingerprint     = 0;
    std::size_t    carrierCount    = 0;
    DWORD          error           = ERROR_SUCCESS;
    bool           errorCarrier    = false;
    const wchar_t *failure         = L"none";
};

class TaskbarSceneCollector
{
  public:
    void reset() noexcept;

    [[nodiscard]] VerifiedObstacleCapture captureVerifiedObstacles(
        std::span<const NativeDisplayRecord> displays,
        std::span<const NativeDisplayRecord> previousDisplays,
        const wchar_t                       *logContext,
        WindowsLogger                       &logger);

    void logVerifiedObstacleFailure(const wchar_t                 *stage,
                                    const VerifiedObstacleCapture &capture,
                                    std::size_t                    displayCount,
                                    const wchar_t                 *action,
                                    bool                           epochValid,
                                    WindowsLogger                 &logger);

    void commitTopologyObstacles(bool                     topologyChanged,
                                 VerifiedObstacleCapture &&capture,
                                 std::uint64_t            nowMs);

    void logCommittedCarrierState(std::uint64_t  committedSequence,
                                  WindowsLogger &logger) const;

    bool refreshForCurrentTopology(
        std::span<const NativeDisplayRecord> displays,
        std::uint64_t                        committedSequence,
        std::uint64_t                        observedAtMs,
        bool                                 epochValid,
        WindowsLogger                       &logger);

    void requestEventRefresh(std::uint64_t nowMs) noexcept
    {
        eventGate_.request(nowMs);
    }
    [[nodiscard]] bool takeEventIfDue(std::uint64_t nowMs) noexcept
    {
        return eventGate_.takeIfDue(nowMs);
    }
    [[nodiscard]] bool shouldRunPeriodic(std::uint64_t nowMs,
                                         std::uint64_t periodicMs = 500) const noexcept
    {
        return eventGate_.shouldRunPeriodic(nowMs, lastCaptureAtMs_, periodicMs);
    }

    [[nodiscard]] TaskbarSnapshotHealth snapshotHealth() const noexcept;
    [[nodiscard]] std::vector<DisplayTaskbarSceneState> displayStates(
        std::span<const NativeDisplayRecord> displays) const;

    [[nodiscard]] const std::vector<SystemSceneObstacle> &
    systemObstacles() const noexcept
    {
        return systemObstacles_;
    }

    [[nodiscard]] TaskbarSceneState readinessState() const noexcept
    {
        return readiness_.state();
    }
    [[nodiscard]] const wchar_t *readinessStateName() const noexcept;
    [[nodiscard]] std::size_t    verifiedObservedCount() const noexcept
    {
        return verifiedObservedCount_;
    }
    [[nodiscard]] std::uint64_t mismatchCount() const noexcept
    {
        return geometryMismatchCount_;
    }
    [[nodiscard]] bool isCoherent() const noexcept;

  private:
    std::uint64_t logRegionCapture(
        const wchar_t                         *context,
        std::span<const TaskbarGeometryRecord> geometries,
        std::uint64_t                           fingerprint,
        WindowsLogger                         &logger);

    void logCarrierState(std::uint64_t                  sequence,
                         const wchar_t                 *status,
                         const wchar_t                 *source,
                         const TaskbarCarrierLogContext &context,
                         WindowsLogger                 &logger) const;

    std::vector<SystemSceneObstacle> systemObstacles_;
    std::vector<RECT>                verifiedTaskbarRects_;
    std::vector<RECT>                verifiedPrimaryTaskbarRects_;
    std::size_t                      verifiedObservedCount_       = 0;
    std::uint64_t                    geometryMismatchCount_       = 0;
    std::uint64_t                    regionCaptureSequence_       = 0;
    std::optional<std::uint64_t>     lastPeriodicRegionFingerprint_;
    std::uint64_t                    lastPeriodicRegionSequence_  = 0;
    std::uint64_t                    lastCaptureAtMs_             = 0;
    TaskbarSceneReadiness            readiness_{};
    TaskbarSceneUpdate               lastUpdate_{};
    TaskbarCarrierLogContext         carrierLogContext_{};
    TaskbarEventRefreshGate          eventGate_{};
};

}  // namespace yuki::windows
