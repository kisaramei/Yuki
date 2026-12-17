#pragma once

#include "yuki/scene/WindowScene.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace yuki::windows
{

// Native handles are represented only as process-local opaque integers at this
// boundary.  No Win32 type is allowed into WindowSceneInput or any core header.
using NativeWindowToken = std::uint64_t;

// Native desktop-pixel observation after stable identity/classification, but
// before any DisplayRegistry-dependent clipping or DIP conversion.
struct NativeWindowSceneInput
{
    WindowId id;
    Rect desktopBoundsPixels;
    std::uint32_t zOrder = 0;
    WindowRole role = WindowRole::unknown;
    bool workspaceHidden = false;
    bool occludesSnow = true;
    bool canCarrySnow = true;
    bool participatesInWindowMode = true;
    bool foreground = false;
    GeometryAccuracy accuracy = GeometryAccuracy::exact;
    ApproximationReason approximationReason = ApproximationReason::none;
    bool motionActive = false;

    friend constexpr bool operator==(const NativeWindowSceneInput &,
                                     const NativeWindowSceneInput &) = default;
};

enum class NativeWindowEventKind : std::uint8_t
{
    create,
    destroy,
    show,
    hide,
    location,
    minimize,
    restore,
    foreground,
    reorder,
    calibration,
    moveSizeStart,
    moveSizeEnd,
};

enum class WindowSceneEventReason : std::uint32_t
{
    none        = 0,
    identity    = 1U << 0U,
    visibility  = 1U << 1U,
    geometry    = 1U << 2U,
    foreground  = 1U << 3U,
    zOrder      = 1U << 4U,
    calibration = 1U << 5U,
    motion      = 1U << 6U,
};

[[nodiscard]] constexpr WindowSceneEventReason
operator|(WindowSceneEventReason lhs, WindowSceneEventReason rhs) noexcept
{
    return static_cast<WindowSceneEventReason>(
        static_cast<std::uint32_t>(lhs) | static_cast<std::uint32_t>(rhs));
}

constexpr WindowSceneEventReason &operator|=(WindowSceneEventReason &lhs,
                                              WindowSceneEventReason rhs) noexcept
{
    lhs = lhs | rhs;
    return lhs;
}

[[nodiscard]] constexpr bool HasWindowSceneEventReason(
    WindowSceneEventReason value,
    WindowSceneEventReason reason) noexcept
{
    return (static_cast<std::uint32_t>(value) &
            static_cast<std::uint32_t>(reason)) != 0U;
}

struct NativeWindowEvent
{
    NativeWindowEventKind kind = NativeWindowEventKind::location;
    NativeWindowToken     nativeToken = 0;
    // A hook deliberately does not query the HWND. A zero PID therefore means
    // "all bindings for this token" for create/destroy identity hints.
    std::uint32_t processId = 0;
    std::uint64_t observedAtMilliseconds = 0;
};

struct WindowSceneRefreshRequest
{
    std::uint64_t sequence = 0;
    std::uint64_t firstObservedAtMilliseconds = 0;
    WindowSceneEventReason reasons = WindowSceneEventReason::none;
    bool periodic = false;
    bool identityHistoryUncertain = false;
    std::vector<NativeWindowEvent> identityHints;
};

// Controller-thread scheduling seam. Event producers only append lightweight
// facts; all HWND/DWM queries remain in WindowSceneProvider::capture().
class WindowSceneRefreshScheduler
{
  public:
    explicit WindowSceneRefreshScheduler(
        std::size_t identityHintCapacity = 256,
        std::uint64_t coalesceMilliseconds = 12,
        std::uint64_t periodicReconcileMilliseconds = 1000);

    // Returns true only when a clean queue becomes dirty, allowing callers to
    // coalesce wake messages as well as refresh work.
    bool record(const NativeWindowEvent &event) noexcept;
    void requestCalibration(std::uint64_t nowMilliseconds) noexcept;
    void setMotionSettleDeadline(std::uint64_t deadlineMilliseconds) noexcept;

    [[nodiscard]] bool dirty() const noexcept;
    [[nodiscard]] bool inFlight() const noexcept;
    [[nodiscard]] bool overflowed() const noexcept;
    [[nodiscard]] std::size_t queuedIdentityHintCount() const noexcept;
    [[nodiscard]] std::uint64_t millisecondsUntilDue(
        std::uint64_t nowMilliseconds) const noexcept;

    [[nodiscard]] std::optional<WindowSceneRefreshRequest> beginRefresh(
        std::uint64_t nowMilliseconds);
    // Topology commits must rebuild against the new display epoch immediately.
    // This promotes the same pending batch (including ordered identity hints)
    // without waiting for the normal event coalesce window.
    [[nodiscard]] std::optional<WindowSceneRefreshRequest>
    beginImmediateRefresh(std::uint64_t nowMilliseconds);
    // Failure re-dirties a full reconcile and preserves ordered identity hints;
    // the provider applies them transactionally only on a successful capture.
    void finishRefresh(bool succeeded,
                       std::uint64_t nowMilliseconds) noexcept;

  private:
    struct Batch
    {
        bool dirty = false;
        bool identityHistoryUncertain = false;
        std::uint64_t firstObservedAtMilliseconds = 0;
        WindowSceneEventReason reasons = WindowSceneEventReason::none;
        std::vector<NativeWindowEvent> identityHints;
    };

    [[nodiscard]] static WindowSceneEventReason reasonFor(
        NativeWindowEventKind kind) noexcept;
    void mergeFailureBack(std::uint64_t nowMilliseconds) noexcept;
    [[nodiscard]] std::optional<WindowSceneRefreshRequest> promotePending(
        std::uint64_t nowMilliseconds,
        bool force);

    std::size_t identityHintCapacity_ = 1;
    std::uint64_t coalesceMilliseconds_ = 12;
    std::uint64_t periodicReconcileMilliseconds_ = 1000;
    std::uint64_t lastCompletedAtMilliseconds_ = 0;
    std::uint64_t retryNotBeforeMilliseconds_ = 0;
    std::uint64_t sequence_ = 0;
    bool hasCompletedRefresh_ = false;
    bool inFlight_ = false;
    std::uint64_t motionSettleDeadlineMilliseconds_ =
        (std::numeric_limits<std::uint64_t>::max)();
    Batch pending_;
    Batch active_;
};

// Separate taskbar debounce: a shell geometry refresh is intentionally slower
// than the 12 ms window-scene coalesce. The first request anchors the deadline;
// a storm cannot postpone it indefinitely.
class TaskbarEventRefreshGate
{
  public:
    explicit constexpr TaskbarEventRefreshGate(
        std::uint64_t delayMilliseconds = 180) noexcept
        : delayMilliseconds_(delayMilliseconds)
    {
    }

    void request(std::uint64_t nowMilliseconds) noexcept;
    [[nodiscard]] bool pending() const noexcept;
    [[nodiscard]] bool due(std::uint64_t nowMilliseconds) const noexcept;
    [[nodiscard]] bool takeIfDue(std::uint64_t nowMilliseconds) noexcept;
    [[nodiscard]] bool shouldRunPeriodic(
        std::uint64_t nowMilliseconds,
        std::uint64_t lastCaptureAtMilliseconds,
        std::uint64_t periodicMilliseconds = 500) const noexcept;
    void clear() noexcept;

  private:
    std::uint64_t delayMilliseconds_ = 180;
    std::uint64_t dueAtMilliseconds_ = 0;
    bool pending_ = false;
};

struct WindowIdentityObservation
{
    NativeWindowToken nativeToken = 0;
    std::uint32_t processId = 0;
    std::uint64_t processCreationTime = 0;
    bool processCreationTimeKnown = false;
};

struct WindowIdentityAssignment
{
    WindowId id;
    bool approximate = false;
    ApproximationReason approximationReason = ApproximationReason::none;
};

// Session-local HWND-reuse-resistant identity table. Bindings are bounded and
// WindowId values are monotonic; native tokens never escape this module.
class WindowIdentityRegistry
{
  public:
    explicit WindowIdentityRegistry(std::size_t capacity = 4096);
    ~WindowIdentityRegistry();

    WindowIdentityRegistry(WindowIdentityRegistry &&) noexcept;
    WindowIdentityRegistry &operator=(WindowIdentityRegistry &&) noexcept;
    WindowIdentityRegistry(const WindowIdentityRegistry &);
    WindowIdentityRegistry &operator=(const WindowIdentityRegistry &);

    void beginEnumeration() noexcept;
    [[nodiscard]] WindowIdentityAssignment assign(
        const WindowIdentityObservation &observation);
    void finishEnumeration() noexcept;
    void applyIdentityHints(std::span<const NativeWindowEvent> hints,
                            bool historyUncertain) noexcept;

    [[nodiscard]] std::size_t size() const noexcept;
    [[nodiscard]] std::size_t capacity() const noexcept;
    [[nodiscard]] bool capacityPressure() const noexcept;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

enum class WindowExclusionReason : std::uint8_t
{
    none,
    visibilityUnknown,
    hidden,
    minimized,
    cloakUnknown,
    cloaked,
    invalidBounds,
    currentProcess,
    explicitlyIgnored,
    desktopHost,
    taskbarOwnedByLegacyPath,
    emptyRegion,
};

// GetWindowRgn has four meaningful native outcomes. ERROR is deliberately an
// implicit rectangle because Win32 does not distinguish "no custom Region"
// from an API failure there. Allocation or abnormal return failures use the
// separate metadataUnknown value and remain conservative occluders.
enum class NativeWindowRegionKind : std::uint8_t
{
    implicitRectangle,
    simpleRectangle,
    complexShape,
    empty,
    metadataUnknown,
};

// Fully synthetic metadata seam shared by production enumeration and tests.
// Booleans describe facts already obtained by Win32 calls; this function never
// queries the operating system.
struct NativeWindowObservation
{
    WindowIdentityObservation identity;
    Rect desktopBoundsPixels;
    std::uint32_t zOrder = 0;
    bool visible = true;
    bool visibilityMetadataKnown = true;
    bool minimized = false;
    bool cloaked = false;
    bool cloakMetadataKnown = true;
    bool validBounds = true;
    bool explicitlyIgnored = false;
    bool explicitlyIncludedSelfWindow = false;
    bool desktopHost = false;
    bool taskbar = false;
    // Class/style/region queries jointly determine whether a rectangle can be
    // trusted as a carrier or fullscreen candidate. Unknown metadata remains
    // a conservative occluder, never a carrier/candidate.
    bool classificationMetadataKnown = true;
    bool menu = false;
    bool notification = false;
    bool toolWindow = false;
    bool layered = false;
    bool transparent = false;
    bool alphaKnown = false;
    std::uint8_t alpha = 255;
    NativeWindowRegionKind regionKind =
        NativeWindowRegionKind::implicitRectangle;
    bool boundsFromDwm = true;
    bool foreground = false;
    bool workspaceVisibilityKnown = false;
    bool workspaceHidden = false;
};

struct WindowClassification
{
    bool included = false;
    WindowExclusionReason exclusionReason = WindowExclusionReason::none;
    WindowRole role = WindowRole::unknown;
    bool occludesSnow = false;
    bool canCarrySnow = false;
    bool participatesInWindowMode = false;
    GeometryAccuracy accuracy = GeometryAccuracy::exact;
    ApproximationReason approximationReason = ApproximationReason::none;
};

[[nodiscard]] WindowClassification ClassifyNativeWindow(
    const NativeWindowObservation &observation,
    std::uint32_t currentProcessId) noexcept;

struct WindowSceneCapture
{
    std::uint64_t revision = 0;
    SnapshotHealth health = SnapshotHealth::failed;
    std::vector<NativeWindowSceneInput> windows;
    WorkspaceVisibilityCapability workspaceVisibilityCapability =
        WorkspaceVisibilityCapability::unavailable;
    bool enumerationSucceeded = false;
    bool identityCapacityPressure = false;
};

struct WindowSceneProviderLimits
{
    std::size_t identityBindingCapacity = 4096;
    std::size_t eventIdentityHintCapacity = 256;
    std::size_t capturedWindowCapacity = 4096;
    std::uint64_t eventCoalesceMilliseconds = 12;
    std::uint64_t periodicReconcileMilliseconds = 1000;
};

class WindowSceneProvider
{
  public:
    using WakeCallback = void (*)(void *context) noexcept;

    explicit WindowSceneProvider(WindowSceneProviderLimits limits = {},
                                 std::uint32_t currentProcessId = 0);
    ~WindowSceneProvider();

    WindowSceneProvider(WindowSceneProvider &&) noexcept;
    WindowSceneProvider &operator=(WindowSceneProvider &&) noexcept;
    WindowSceneProvider(const WindowSceneProvider &) = delete;
    WindowSceneProvider &operator=(const WindowSceneProvider &) = delete;

    // Installs out-of-context WinEvent hooks. The callback may only wake/post
    // the controller thread; capture() must be called by that owner thread.
    [[nodiscard]] bool startEventMonitoring(WakeCallback wake,
                                            void *context) noexcept;
    void stopEventMonitoring() noexcept;
    [[nodiscard]] bool eventMonitoringActive() const noexcept;

    // Synthetic injection uses the exact same bounded/coalesced queue as hook
    // events and intentionally performs no native queries.
    bool recordEvent(const NativeWindowEvent &event) noexcept;
    void requestCalibration(std::uint64_t nowMilliseconds) noexcept;
    [[nodiscard]] std::optional<WindowSceneRefreshRequest>
    beginScheduledRefresh(std::uint64_t nowMilliseconds);
    [[nodiscard]] std::optional<WindowSceneRefreshRequest>
    beginImmediateRefresh(std::uint64_t nowMilliseconds);
    void finishScheduledRefresh(bool succeeded,
                                std::uint64_t nowMilliseconds) noexcept;
    [[nodiscard]] std::uint64_t millisecondsUntilScheduledRefresh(
        std::uint64_t nowMilliseconds) const noexcept;

    // EnumWindows is front-to-back. The returned vector is an atomic capture:
    // a native enumeration failure yields health=failed and no partial input.
    [[nodiscard]] WindowSceneCapture capture(
        std::span<const NativeWindowToken> explicitlyIgnoredWindows,
        const WindowSceneRefreshRequest *refreshRequest = nullptr,
        std::span<const NativeWindowToken> explicitlyIncludedSelfWindows = {});

    // HWND-free deterministic seam. A successful empty observation is a
    // healthy empty scene; enumerationSucceeded=false is an explicit failure.
    [[nodiscard]] WindowSceneCapture captureSynthetic(
        std::span<const NativeWindowObservation> observations,
        bool enumerationSucceeded,
        bool nativeQueriesDegraded = false,
        const WindowSceneRefreshRequest *refreshRequest = nullptr,
        WorkspaceVisibilityCapability workspaceVisibilityCapability =
            WorkspaceVisibilityCapability::unavailable,
        std::uint64_t nowMilliseconds = 0);

    [[nodiscard]] std::size_t identityBindingCount() const noexcept;
    [[nodiscard]] std::size_t queuedIdentityHintCount() const noexcept;
    [[nodiscard]] std::size_t motionBindingCount() const noexcept;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace yuki::windows
