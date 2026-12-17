#include "WindowSceneProvider.h"

#include <windows.h>
#include <dwmapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <iterator>
#include <limits>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace yuki::windows
{
namespace
{

[[nodiscard]] constexpr std::uint64_t SaturatingAdd(
    std::uint64_t lhs,
    std::uint64_t rhs) noexcept
{
    const std::uint64_t maximum =
        (std::numeric_limits<std::uint64_t>::max)();
    return lhs > maximum - rhs ? maximum : lhs + rhs;
}

[[nodiscard]] constexpr std::uint64_t EarlierTime(std::uint64_t lhs,
                                                  std::uint64_t rhs) noexcept
{
    return lhs < rhs ? lhs : rhs;
}

[[nodiscard]] constexpr bool IsIdentityEvent(
    NativeWindowEventKind kind) noexcept
{
    return kind == NativeWindowEventKind::create ||
           kind == NativeWindowEventKind::destroy;
}

[[nodiscard]] constexpr ApproximationReason CombineReasons(
    ApproximationReason lhs,
    ApproximationReason rhs) noexcept
{
    return lhs | rhs;
}

[[nodiscard]] constexpr bool HasApproximation(
    ApproximationReason reason) noexcept
{
    return reason != ApproximationReason::none;
}

[[nodiscard]] constexpr bool HasReason(ApproximationReason value,
                                       ApproximationReason reason) noexcept
{
    return (static_cast<std::uint32_t>(value) &
            static_cast<std::uint32_t>(reason)) != 0U;
}

[[nodiscard]] bool TranslateLocalRegionRect(
    const RECT &windowRect,
    const RECT &localRect,
    RECT       &desktopRect) noexcept
{
    if (localRect.left >= localRect.right || localRect.top >= localRect.bottom)
        return false;
    const auto add = [](LONG origin, LONG offset, LONG &result) noexcept {
        const std::int64_t value = static_cast<std::int64_t>(origin) + offset;
        if (value < (std::numeric_limits<LONG>::min)() ||
            value > (std::numeric_limits<LONG>::max)())
        {
            return false;
        }
        result = static_cast<LONG>(value);
        return true;
    };
    return add(windowRect.left, localRect.left, desktopRect.left) &&
        add(windowRect.top, localRect.top, desktopRect.top) &&
        add(windowRect.left, localRect.right, desktopRect.right) &&
        add(windowRect.top, localRect.bottom, desktopRect.bottom);
}

[[nodiscard]] bool IntersectNonEmptyRect(const RECT &left,
                                         const RECT &right,
                                         RECT       &intersection) noexcept
{
    intersection = {std::max(left.left, right.left),
                    std::max(left.top, right.top),
                    std::min(left.right, right.right),
                    std::min(left.bottom, right.bottom)};
    return intersection.left < intersection.right &&
        intersection.top < intersection.bottom;
}

}  // namespace

WindowSceneRefreshScheduler::WindowSceneRefreshScheduler(
    std::size_t identityHintCapacity,
    std::uint64_t coalesceMilliseconds,
    std::uint64_t periodicReconcileMilliseconds)
    : identityHintCapacity_(std::max<std::size_t>(identityHintCapacity, 1U)),
      coalesceMilliseconds_(coalesceMilliseconds),
      periodicReconcileMilliseconds_(
          std::max<std::uint64_t>(periodicReconcileMilliseconds, 1U))
{
    pending_.identityHints.reserve(identityHintCapacity_);
    active_.identityHints.reserve(identityHintCapacity_);
}

WindowSceneEventReason WindowSceneRefreshScheduler::reasonFor(
    NativeWindowEventKind kind) noexcept
{
    switch (kind)
    {
    case NativeWindowEventKind::create:
    case NativeWindowEventKind::destroy:
        return WindowSceneEventReason::identity |
               WindowSceneEventReason::visibility |
               WindowSceneEventReason::zOrder;
    case NativeWindowEventKind::show:
    case NativeWindowEventKind::hide:
    case NativeWindowEventKind::minimize:
    case NativeWindowEventKind::restore:
        return WindowSceneEventReason::visibility |
               WindowSceneEventReason::geometry;
    case NativeWindowEventKind::location:
        return WindowSceneEventReason::geometry;
    case NativeWindowEventKind::foreground:
        return WindowSceneEventReason::foreground |
               WindowSceneEventReason::zOrder;
    case NativeWindowEventKind::reorder:
        return WindowSceneEventReason::zOrder;
    case NativeWindowEventKind::calibration:
        return WindowSceneEventReason::calibration;
    case NativeWindowEventKind::moveSizeStart:
    case NativeWindowEventKind::moveSizeEnd:
        return WindowSceneEventReason::motion |
               WindowSceneEventReason::geometry;
    }
    return WindowSceneEventReason::calibration;
}

bool WindowSceneRefreshScheduler::record(
    const NativeWindowEvent &event) noexcept
{
    const bool transitionedToDirty = !pending_.dirty;
    if (!pending_.dirty)
    {
        pending_.dirty = true;
        pending_.firstObservedAtMilliseconds = event.observedAtMilliseconds;
    }
    else
    {
        pending_.firstObservedAtMilliseconds = EarlierTime(
            pending_.firstObservedAtMilliseconds,
            event.observedAtMilliseconds);
    }

    pending_.reasons |= reasonFor(event.kind);
    if (IsIdentityEvent(event.kind) &&
        !pending_.identityHistoryUncertain)
    {
        if (pending_.identityHints.size() < identityHintCapacity_)
        {
            pending_.identityHints.push_back(event);
        }
        else
        {
            // A partial destroy/create sequence is unsafe. Discard it and make
            // the consumer invalidate the bounded identity history instead.
            pending_.identityHints.clear();
            pending_.identityHistoryUncertain = true;
        }
    }
    return transitionedToDirty;
}

void WindowSceneRefreshScheduler::requestCalibration(
    std::uint64_t nowMilliseconds) noexcept
{
    static_cast<void>(record({NativeWindowEventKind::calibration,
                              0,
                              0,
                              nowMilliseconds}));
}

void WindowSceneRefreshScheduler::setMotionSettleDeadline(
    std::uint64_t deadlineMilliseconds) noexcept
{
    motionSettleDeadlineMilliseconds_ = deadlineMilliseconds;
}

bool WindowSceneRefreshScheduler::dirty() const noexcept
{
    return pending_.dirty;
}

bool WindowSceneRefreshScheduler::inFlight() const noexcept
{
    return inFlight_;
}

bool WindowSceneRefreshScheduler::overflowed() const noexcept
{
    return pending_.identityHistoryUncertain ||
           active_.identityHistoryUncertain;
}

std::size_t WindowSceneRefreshScheduler::queuedIdentityHintCount() const noexcept
{
    return pending_.identityHints.size() + active_.identityHints.size();
}

std::uint64_t WindowSceneRefreshScheduler::millisecondsUntilDue(
    std::uint64_t nowMilliseconds) const noexcept
{
    if (inFlight_)
    {
        return (std::numeric_limits<std::uint64_t>::max)();
    }

    const std::uint64_t periodicDueAt = hasCompletedRefresh_
        ? SaturatingAdd(lastCompletedAtMilliseconds_,
                        periodicReconcileMilliseconds_)
        : 0;
    std::uint64_t dueAt = std::min(periodicDueAt,
                                 motionSettleDeadlineMilliseconds_);
    if (pending_.dirty)
    {
        const std::uint64_t eventDueAt = SaturatingAdd(
            pending_.firstObservedAtMilliseconds,
            HasWindowSceneEventReason(pending_.reasons,
                                      WindowSceneEventReason::motion)
                ? 0 : coalesceMilliseconds_);
        dueAt = std::min(dueAt, eventDueAt);
    }
    dueAt = std::max(dueAt, retryNotBeforeMilliseconds_);
    return nowMilliseconds >= dueAt ? 0 : dueAt - nowMilliseconds;
}

std::optional<WindowSceneRefreshRequest>
WindowSceneRefreshScheduler::beginRefresh(std::uint64_t nowMilliseconds)
{
    return promotePending(nowMilliseconds, false);
}

std::optional<WindowSceneRefreshRequest>
WindowSceneRefreshScheduler::beginImmediateRefresh(
    std::uint64_t nowMilliseconds)
{
    return promotePending(nowMilliseconds, true);
}

std::optional<WindowSceneRefreshRequest>
WindowSceneRefreshScheduler::promotePending(std::uint64_t nowMilliseconds,
                                            bool force)
{
    if (inFlight_ ||
        (!force && millisecondsUntilDue(nowMilliseconds) != 0))
    {
        return std::nullopt;
    }

    const bool periodicDue = !hasCompletedRefresh_ ||
        nowMilliseconds >= SaturatingAdd(lastCompletedAtMilliseconds_,
                                          periodicReconcileMilliseconds_);

    active_ = std::move(pending_);
    pending_ = {};
    pending_.identityHints.reserve(identityHintCapacity_);
    if (!active_.dirty)
    {
        active_.dirty = true;
        active_.firstObservedAtMilliseconds = nowMilliseconds;
        active_.reasons = WindowSceneEventReason::calibration;
    }
    if (periodicDue)
    {
        active_.reasons |= WindowSceneEventReason::calibration;
    }
    else if (force)
    {
        // A topology epoch change is itself a full-calibration reason even if
        // the low-frequency periodic deadline has not elapsed.
        active_.reasons |= WindowSceneEventReason::calibration;
    }

    inFlight_ = true;
    ++sequence_;
    WindowSceneRefreshRequest result;
    result.sequence = sequence_;
    result.firstObservedAtMilliseconds =
        active_.firstObservedAtMilliseconds;
    result.reasons = active_.reasons;
    result.periodic = periodicDue;
    result.identityHistoryUncertain =
        active_.identityHistoryUncertain;
    result.identityHints = active_.identityHints;
    return result;
}

void WindowSceneRefreshScheduler::mergeFailureBack(
    std::uint64_t nowMilliseconds) noexcept
{
    const std::uint64_t first = active_.dirty
        ? active_.firstObservedAtMilliseconds
        : nowMilliseconds;
    if (!pending_.dirty)
    {
        pending_.dirty = true;
        pending_.firstObservedAtMilliseconds = first;
    }
    else
    {
        pending_.firstObservedAtMilliseconds = EarlierTime(
            pending_.firstObservedAtMilliseconds,
            first);
    }
    pending_.reasons |= active_.reasons;
    pending_.reasons |= WindowSceneEventReason::calibration;

    if (active_.identityHistoryUncertain)
    {
        pending_.identityHistoryUncertain = true;
        pending_.identityHints.clear();
    }
    else if (!pending_.identityHistoryUncertain &&
             !active_.identityHints.empty())
    {
        if (active_.identityHints.size() >
            identityHintCapacity_ - pending_.identityHints.size())
        {
            pending_.identityHints.clear();
            pending_.identityHistoryUncertain = true;
        }
        else
        {
            // Active hints are older than events queued during the capture.
            pending_.identityHints.insert(pending_.identityHints.begin(),
                                          active_.identityHints.begin(),
                                          active_.identityHints.end());
        }
    }
}

void WindowSceneRefreshScheduler::finishRefresh(
    bool succeeded,
    std::uint64_t nowMilliseconds) noexcept
{
    if (!inFlight_)
    {
        return;
    }
    if (succeeded)
    {
        lastCompletedAtMilliseconds_ = nowMilliseconds;
        hasCompletedRefresh_ = true;
        retryNotBeforeMilliseconds_ = 0;
    }
    else
    {
        mergeFailureBack(nowMilliseconds);
        // A failed atomic capture keeps the safe ground-only snapshot and all
        // ordered identity hints, but retries at the low-frequency calibration
        // cadence instead of turning the render timer into EnumWindows polling.
        retryNotBeforeMilliseconds_ = SaturatingAdd(
            nowMilliseconds, periodicReconcileMilliseconds_);
    }
    active_.dirty = false;
    active_.identityHistoryUncertain = false;
    active_.firstObservedAtMilliseconds = 0;
    active_.reasons = WindowSceneEventReason::none;
    active_.identityHints.clear();
    inFlight_ = false;
}

void TaskbarEventRefreshGate::request(
    std::uint64_t nowMilliseconds) noexcept
{
    if (pending_)
        return;
    pending_ = true;
    dueAtMilliseconds_ = SaturatingAdd(nowMilliseconds,
                                       delayMilliseconds_);
}

bool TaskbarEventRefreshGate::pending() const noexcept
{
    return pending_;
}

bool TaskbarEventRefreshGate::due(
    std::uint64_t nowMilliseconds) const noexcept
{
    return pending_ && nowMilliseconds >= dueAtMilliseconds_;
}

bool TaskbarEventRefreshGate::takeIfDue(
    std::uint64_t nowMilliseconds) noexcept
{
    if (!due(nowMilliseconds))
        return false;
    clear();
    return true;
}

bool TaskbarEventRefreshGate::shouldRunPeriodic(
    std::uint64_t nowMilliseconds,
    std::uint64_t lastCaptureAtMilliseconds,
    std::uint64_t periodicMilliseconds) const noexcept
{
    return !pending_ && nowMilliseconds >= lastCaptureAtMilliseconds &&
        nowMilliseconds - lastCaptureAtMilliseconds > periodicMilliseconds;
}

void TaskbarEventRefreshGate::clear() noexcept
{
    pending_ = false;
    dueAtMilliseconds_ = 0;
}

struct WindowIdentityRegistry::Impl
{
    struct Key
    {
        NativeWindowToken token = 0;
        std::uint32_t processId = 0;

        friend bool operator==(const Key &, const Key &) = default;
    };

    struct KeyHash
    {
        [[nodiscard]] std::size_t operator()(const Key &key) const noexcept
        {
            const std::uint64_t mixed = key.token ^
                (static_cast<std::uint64_t>(key.processId) << 32U) ^
                (static_cast<std::uint64_t>(key.processId) *
                 0x9E3779B97F4A7C15ULL);
            return static_cast<std::size_t>(mixed ^ (mixed >> 33U));
        }
    };

    struct Binding
    {
        WindowId id;
        std::uint64_t processCreationTime = 0;
        bool processCreationTimeKnown = false;
        std::uint64_t lastSeenEnumeration = 0;
    };

    explicit Impl(std::size_t requestedCapacity)
        : capacity(std::max<std::size_t>(requestedCapacity, 1U))
    {
        bindings.reserve(capacity);
    }

    [[nodiscard]] WindowId allocateId() noexcept
    {
        if (nextId == 0)
        {
            ++nextId;
        }
        const WindowId id{nextId};
        ++nextId;
        return id;
    }

    std::size_t capacity = 1;
    std::uint64_t enumeration = 0;
    std::uint64_t nextId = 1;
    bool capacityPressure = false;
    std::unordered_map<Key, Binding, KeyHash> bindings;
};

WindowIdentityRegistry::WindowIdentityRegistry(std::size_t capacity)
    : impl_(std::make_unique<Impl>(capacity))
{
}

WindowIdentityRegistry::~WindowIdentityRegistry() = default;
WindowIdentityRegistry::WindowIdentityRegistry(WindowIdentityRegistry &&) noexcept =
    default;
WindowIdentityRegistry &WindowIdentityRegistry::operator=(
    WindowIdentityRegistry &&) noexcept = default;
WindowIdentityRegistry::WindowIdentityRegistry(
    const WindowIdentityRegistry &other)
    : impl_(std::make_unique<Impl>(*other.impl_))
{
}

WindowIdentityRegistry &WindowIdentityRegistry::operator=(
    const WindowIdentityRegistry &other)
{
    if (this != &other)
    {
        auto replacement = std::make_unique<Impl>(*other.impl_);
        impl_ = std::move(replacement);
    }
    return *this;
}

void WindowIdentityRegistry::beginEnumeration() noexcept
{
    ++impl_->enumeration;
    impl_->capacityPressure = false;
}

WindowIdentityAssignment WindowIdentityRegistry::assign(
    const WindowIdentityObservation &observation)
{
    const Impl::Key key{observation.nativeToken, observation.processId};
    auto found = impl_->bindings.find(key);
    if (found != impl_->bindings.end() &&
        found->second.processCreationTimeKnown &&
        observation.processCreationTimeKnown &&
        found->second.processCreationTime != observation.processCreationTime)
    {
        impl_->bindings.erase(found);
        found = impl_->bindings.end();
    }

    if (found == impl_->bindings.end())
    {
        if (impl_->bindings.size() >= impl_->capacity)
        {
            // Never let the cache itself exceed its configured hard bound.
            // The enclosing capture observes pressure and publishes failed+
            // empty, so this transient unbound ID cannot escape to core.
            impl_->capacityPressure = true;
            WindowIdentityAssignment pressured;
            pressured.id = impl_->allocateId();
            pressured.approximate =
                !observation.processCreationTimeKnown;
            pressured.approximationReason = pressured.approximate
                ? ApproximationReason::identityUnverified
                : ApproximationReason::none;
            return pressured;
        }
        Impl::Binding binding;
        binding.id = impl_->allocateId();
        binding.processCreationTime = observation.processCreationTime;
        binding.processCreationTimeKnown =
            observation.processCreationTimeKnown;
        binding.lastSeenEnumeration = impl_->enumeration;
        found = impl_->bindings.emplace(key, binding).first;
    }
    else
    {
        found->second.lastSeenEnumeration = impl_->enumeration;
        // Learning a creation time after a continuously observed, unverified
        // binding does not churn its ID. Ordered destroy/create hints remain
        // the authoritative fallback for an inaccessible process.
        if (!found->second.processCreationTimeKnown &&
            observation.processCreationTimeKnown)
        {
            found->second.processCreationTime = observation.processCreationTime;
            found->second.processCreationTimeKnown = true;
        }
    }

    WindowIdentityAssignment result;
    result.id = found->second.id;
    result.approximate = !observation.processCreationTimeKnown;
    result.approximationReason = result.approximate
        ? ApproximationReason::identityUnverified
        : ApproximationReason::none;
    return result;
}

void WindowIdentityRegistry::finishEnumeration() noexcept
{
    for (auto iterator = impl_->bindings.begin();
         iterator != impl_->bindings.end();)
    {
        if (iterator->second.lastSeenEnumeration != impl_->enumeration)
        {
            iterator = impl_->bindings.erase(iterator);
        }
        else
        {
            ++iterator;
        }
    }
    if (impl_->bindings.size() <= impl_->capacity)
    {
        return;
    }

    impl_->capacityPressure = true;
    while (impl_->bindings.size() > impl_->capacity)
    {
        auto victim = impl_->bindings.begin();
        for (auto candidate = std::next(impl_->bindings.begin());
             candidate != impl_->bindings.end();
             ++candidate)
        {
            const auto &left = candidate->second;
            const auto &right = victim->second;
            if (left.lastSeenEnumeration < right.lastSeenEnumeration ||
                (left.lastSeenEnumeration == right.lastSeenEnumeration &&
                 left.id.value < right.id.value))
            {
                victim = candidate;
            }
        }
        impl_->bindings.erase(victim);
    }
}

void WindowIdentityRegistry::applyIdentityHints(
    std::span<const NativeWindowEvent> hints,
    bool historyUncertain) noexcept
{
    if (historyUncertain)
    {
        impl_->bindings.clear();
        impl_->capacityPressure = true;
        return;
    }

    for (const NativeWindowEvent &hint : hints)
    {
        if (!IsIdentityEvent(hint.kind))
        {
            continue;
        }
        for (auto iterator = impl_->bindings.begin();
             iterator != impl_->bindings.end();)
        {
            const bool tokenMatches =
                iterator->first.token == hint.nativeToken;
            const bool processMatches = hint.processId == 0 ||
                iterator->first.processId == hint.processId;
            if (tokenMatches && processMatches)
            {
                iterator = impl_->bindings.erase(iterator);
            }
            else
            {
                ++iterator;
            }
        }
    }
}

std::size_t WindowIdentityRegistry::size() const noexcept
{
    return impl_->bindings.size();
}

std::size_t WindowIdentityRegistry::capacity() const noexcept
{
    return impl_->capacity;
}

bool WindowIdentityRegistry::capacityPressure() const noexcept
{
    return impl_->capacityPressure;
}

WindowClassification ClassifyNativeWindow(
    const NativeWindowObservation &observation,
    std::uint32_t currentProcessId) noexcept
{
    WindowClassification result;
    const auto exclude = [&result](WindowExclusionReason reason) {
        result.included = false;
        result.exclusionReason = reason;
        return result;
    };

    if (!observation.visibilityMetadataKnown)
    {
        return exclude(WindowExclusionReason::visibilityUnknown);
    }
    if (!observation.visible)
    {
        return exclude(WindowExclusionReason::hidden);
    }
    if (observation.minimized)
    {
        return exclude(WindowExclusionReason::minimized);
    }
    if (!observation.cloakMetadataKnown)
    {
        return exclude(WindowExclusionReason::cloakUnknown);
    }
    if (observation.cloaked)
    {
        return exclude(WindowExclusionReason::cloaked);
    }
    if (!observation.validBounds || observation.desktopBoundsPixels.empty())
    {
        return exclude(WindowExclusionReason::invalidBounds);
    }
    if (currentProcessId != 0 &&
        observation.identity.processId == currentProcessId &&
        !observation.explicitlyIncludedSelfWindow)
    {
        return exclude(WindowExclusionReason::currentProcess);
    }
    if (observation.explicitlyIgnored)
    {
        return exclude(WindowExclusionReason::explicitlyIgnored);
    }
    if (observation.desktopHost)
    {
        return exclude(WindowExclusionReason::desktopHost);
    }
    if (observation.taskbar)
    {
        return exclude(WindowExclusionReason::taskbarOwnedByLegacyPath);
    }
    if (observation.regionKind == NativeWindowRegionKind::empty)
    {
        // A known NULLREGION has no visible pixels. It remains present in the
        // identity enumeration, but must not enter Z occlusion, carriers, or
        // fullscreen participation.
        return exclude(WindowExclusionReason::emptyRegion);
    }

    result.included = true;
    result.role = WindowRole::application;
    result.occludesSnow = true;
    result.canCarrySnow = true;
    result.participatesInWindowMode = true;

    const bool classificationMetadataKnown =
        observation.classificationMetadataKnown &&
        observation.regionKind != NativeWindowRegionKind::metadataUnknown;
    if (!classificationMetadataKnown)
    {
        // Unknown class/style/region data must not make an unverified native
        // rectangle a landing surface or fullscreen candidate. Keeping it as
        // an occluder is the conservative visual failure mode.
        result.role = WindowRole::unknown;
        result.canCarrySnow = false;
        result.participatesInWindowMode = false;
        result.approximationReason = CombineReasons(
            result.approximationReason,
            ApproximationReason::unknown);
    }

    if (classificationMetadataKnown && observation.menu)
    {
        result.role = WindowRole::menu;
        result.canCarrySnow = false;
        result.participatesInWindowMode = false;
        result.approximationReason = CombineReasons(
            result.approximationReason,
            ApproximationReason::classificationHeuristic);
    }
    else if (classificationMetadataKnown && observation.notification)
    {
        result.role = WindowRole::notification;
        result.canCarrySnow = false;
        result.participatesInWindowMode = false;
        result.approximationReason = CombineReasons(
            result.approximationReason,
            ApproximationReason::classificationHeuristic);
    }
    else if (classificationMetadataKnown && observation.toolWindow)
    {
        result.role = WindowRole::tool;
        result.canCarrySnow = false;
        result.participatesInWindowMode = false;
        result.approximationReason = CombineReasons(
            result.approximationReason,
            ApproximationReason::toolWindow);
    }

    if (classificationMetadataKnown && observation.layered &&
        observation.alphaKnown &&
        observation.alpha == 0)
    {
        result.role = WindowRole::overlay;
        result.occludesSnow = false;
        result.canCarrySnow = false;
        result.participatesInWindowMode = false;
        result.approximationReason = CombineReasons(
            result.approximationReason,
            ApproximationReason::transparent);
    }
    else if (classificationMetadataKnown && observation.layered)
    {
        result.canCarrySnow = false;
        result.participatesInWindowMode = false;
        result.approximationReason = CombineReasons(
            result.approximationReason,
            ApproximationReason::layered);
    }

    if (classificationMetadataKnown && observation.transparent)
    {
        // WS_EX_TRANSPARENT controls paint ordering, not per-pixel alpha. Keep
        // conservative occlusion, but never invent a carrier/fullscreen role.
        result.canCarrySnow = false;
        result.participatesInWindowMode = false;
        result.approximationReason = CombineReasons(
            result.approximationReason,
            ApproximationReason::transparent);
    }
    if (classificationMetadataKnown &&
        observation.regionKind == NativeWindowRegionKind::complexShape)
    {
        result.canCarrySnow = false;
        result.participatesInWindowMode = false;
        result.approximationReason = CombineReasons(
            result.approximationReason,
            ApproximationReason::nonRectangular);
    }
    if (!observation.boundsFromDwm)
    {
        result.approximationReason = CombineReasons(
            result.approximationReason,
            ApproximationReason::dwmBoundsUnavailable);
    }

    result.accuracy = HasApproximation(result.approximationReason)
        ? GeometryAccuracy::approximate
        : GeometryAccuracy::exact;
    return result;
}

struct WindowSceneProvider::Impl
{
    struct MotionState
    {
        NativeWindowToken nativeToken = 0;
        WindowId windowId;
        std::uint32_t processId = 0;
        bool dragging = true;
        std::uint64_t settleAtMilliseconds = 0;
        bool published = false;
    };

    // Only explicit native move/size events enter this state machine. A
    // geometry difference, failed capture, or lone END never invents a drag.
    void recordMotionEvent(const NativeWindowEvent &event) noexcept
    {
        if (event.nativeToken == 0)
            return;
        auto found = std::find_if(motions.begin(), motions.end(),
                                 [&event](const MotionState &state) {
                                     return state.nativeToken == event.nativeToken;
                                 });
        switch (event.kind)
        {
        case NativeWindowEventKind::moveSizeStart:
            if (found != motions.end())
            {
                *found = {event.nativeToken, found->windowId,
                          event.processId, true, 0, false};
            }
            else if (motions.size() < limits.capturedWindowCapacity)
            {
                // Storage is reserved before native hooks are installed, so
                // the noexcept event callback never allocates for a motion.
                motions.push_back({event.nativeToken, {}, event.processId,
                                   true, 0, false});
            }
            else
            {
                // The next full observation owns capacity recovery. Never
                // evict a confirmed moving owner in response to a new event.
                motionCapacityPressure = true;
            }
            break;
        case NativeWindowEventKind::moveSizeEnd:
            if (found != motions.end() &&
                (event.processId == 0 || found->processId == 0 ||
                 event.processId == found->processId))
            {
                found->dragging = false;
                found->settleAtMilliseconds =
                    SaturatingAdd(event.observedAtMilliseconds, 100);
            }
            break;
        case NativeWindowEventKind::location:
            if (found != motions.end() && !found->dragging &&
                (event.processId == 0 || found->processId == 0 ||
                 event.processId == found->processId))
            {
                found->settleAtMilliseconds = std::max(
                    found->settleAtMilliseconds,
                    SaturatingAdd(event.observedAtMilliseconds, 100));
            }
            break;
        case NativeWindowEventKind::create:
        case NativeWindowEventKind::destroy:
            if (found != motions.end() &&
                (event.processId == 0 || found->processId == 0 ||
                 event.processId == found->processId))
            {
                motions.erase(found);
            }
            break;
        default:
            break;
        }
        updateMotionDeadline();
    }

    void updateMotionDeadline() noexcept
    {
        auto deadline = (std::numeric_limits<std::uint64_t>::max)();
        for (const MotionState &state : motions)
        {
            if (!state.dragging)
                deadline = std::min(deadline, state.settleAtMilliseconds);
        }
        scheduler.setMotionSettleDeadline(deadline);
    }

    struct HookOwnerSlot
    {
        HWINEVENTHOOK hook = nullptr;
        Impl *owner = nullptr;
    };

    struct EnumerationState
    {
        Impl *owner = nullptr;
        std::unordered_set<NativeWindowToken> ignored;
        std::unordered_set<NativeWindowToken> includedSelf;
        std::vector<NativeWindowObservation> observations;
        HWND foreground = nullptr;
        std::uint32_t shellProcessId = 0;
        std::uint32_t zOrder = 0;
        bool degraded = false;
        bool capacityPressure = false;
        WorkspaceVisibilityCapability workspaceVisibilityCapability =
            WorkspaceVisibilityCapability::unavailable;
    };

    explicit Impl(WindowSceneProviderLimits requestedLimits,
                  std::uint32_t requestedProcessId)
        : limits(requestedLimits),
          currentProcessId(requestedProcessId == 0 ? GetCurrentProcessId()
                                                   : requestedProcessId),
          identities(std::max<std::size_t>(
              requestedLimits.identityBindingCapacity,
              1U)),
          scheduler(std::max<std::size_t>(
                        requestedLimits.eventIdentityHintCapacity,
                        1U),
                    requestedLimits.eventCoalesceMilliseconds,
                    requestedLimits.periodicReconcileMilliseconds)
    {
        limits.identityBindingCapacity =
            std::max<std::size_t>(limits.identityBindingCapacity, 1U);
        limits.eventIdentityHintCapacity =
            std::max<std::size_t>(limits.eventIdentityHintCapacity, 1U);
        limits.capturedWindowCapacity =
            std::max<std::size_t>(limits.capturedWindowCapacity, 1U);
        motions.reserve(limits.capturedWindowCapacity);

        const HRESULT desktopResult = CoCreateInstance(
            CLSID_VirtualDesktopManager,
            nullptr,
            CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(virtualDesktopManager.ReleaseAndGetAddressOf()));
        if (SUCCEEDED(desktopResult) && virtualDesktopManager != nullptr)
        {
            workspaceVisibilityCapability =
                WorkspaceVisibilityCapability::available;
        }
    }

    ~Impl()
    {
        stopMonitoring();
    }

    [[nodiscard]] static std::mutex &hookMapMutex() noexcept
    {
        static std::mutex mutex;
        return mutex;
    }

    [[nodiscard]] static std::array<HookOwnerSlot, 64> &hookOwners() noexcept
    {
        static std::array<HookOwnerSlot, 64> owners{};
        return owners;
    }

    static void CALLBACK HookProc(HWINEVENTHOOK hook,
                                  DWORD event,
                                  HWND window,
                                  LONG objectId,
                                  LONG childId,
                                  DWORD eventThread,
                                  DWORD eventTime)
    {
        static_cast<void>(eventThread);
        static_cast<void>(eventTime);
        Impl *owner = nullptr;
        {
            std::scoped_lock lock(hookMapMutex());
            for (const HookOwnerSlot &slot : hookOwners())
            {
                if (slot.hook == hook)
                {
                    owner = slot.owner;
                    break;
                }
            }
            if (owner == nullptr)
            {
                return;
            }
            owner->callbacksInFlight.fetch_add(1,
                                                std::memory_order_acq_rel);
        }

        if (!owner->stopping.load(std::memory_order_acquire))
        {
            owner->recordHookEvent(
                event,
                window,
                objectId,
                childId,
                static_cast<std::uint64_t>(GetTickCount64()));
        }
        owner->callbacksInFlight.fetch_sub(1, std::memory_order_acq_rel);
    }

    void recordHookEvent(DWORD event,
                         HWND window,
                         LONG objectId,
                         LONG childId,
                         std::uint64_t nowMilliseconds) noexcept
    {
        if (window == nullptr)
        {
            return;
        }

        NativeWindowEventKind kind{};
        switch (event)
        {
        case EVENT_OBJECT_CREATE:
            kind = NativeWindowEventKind::create;
            break;
        case EVENT_OBJECT_DESTROY:
            kind = NativeWindowEventKind::destroy;
            break;
        case EVENT_OBJECT_SHOW:
            kind = NativeWindowEventKind::show;
            break;
        case EVENT_OBJECT_HIDE:
            kind = NativeWindowEventKind::hide;
            break;
        case EVENT_OBJECT_LOCATIONCHANGE:
            kind = NativeWindowEventKind::location;
            break;
        case EVENT_OBJECT_REORDER:
            kind = NativeWindowEventKind::reorder;
            break;
        case EVENT_SYSTEM_FOREGROUND:
            kind = NativeWindowEventKind::foreground;
            break;
        case EVENT_SYSTEM_MINIMIZESTART:
            kind = NativeWindowEventKind::minimize;
            break;
        case EVENT_SYSTEM_MINIMIZEEND:
            kind = NativeWindowEventKind::restore;
            break;
        case EVENT_SYSTEM_MOVESIZESTART:
            kind = NativeWindowEventKind::moveSizeStart;
            break;
        case EVENT_SYSTEM_MOVESIZEEND:
            kind = NativeWindowEventKind::moveSizeEnd;
            break;
        default:
            return;
        }

        const bool isObjectEvent = event == EVENT_OBJECT_CREATE ||
            event == EVENT_OBJECT_DESTROY || event == EVENT_OBJECT_SHOW ||
            event == EVENT_OBJECT_HIDE || event == EVENT_OBJECT_REORDER ||
            event == EVENT_OBJECT_LOCATIONCHANGE;
        if (isObjectEvent &&
            (objectId != OBJID_WINDOW || childId != CHILDID_SELF))
        {
            return;
        }

        const auto pointerValue = reinterpret_cast<std::uintptr_t>(window);
        const NativeWindowEvent nativeEvent{
            kind,
            static_cast<NativeWindowToken>(pointerValue),
            0,
            nowMilliseconds};
        WakeCallback wakeToCall = nullptr;
        void *contextToCall = nullptr;
        {
            std::scoped_lock lock(schedulerMutex);
            recordMotionEvent(nativeEvent);
            if (scheduler.record(nativeEvent))
            {
                wakeToCall = wake;
                contextToCall = wakeContext;
            }
        }
        if (wakeToCall != nullptr)
        {
            wakeToCall(contextToCall);
        }
    }

    [[nodiscard]] bool startMonitoring(WakeCallback requestedWake,
                                       void *context) noexcept
    {
        stopMonitoring();
        stopping.store(false, std::memory_order_release);
        {
            std::scoped_lock lock(schedulerMutex);
            wake = requestedWake;
            wakeContext = context;
        }

        constexpr DWORD flags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
        struct HookRange
        {
            DWORD minimum;
            DWORD maximum;
        };
        constexpr HookRange ranges[] = {
            {EVENT_OBJECT_CREATE, EVENT_OBJECT_LOCATIONCHANGE},
            {EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND},
            {EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND},
            {EVENT_SYSTEM_MOVESIZESTART, EVENT_SYSTEM_MOVESIZEEND},
        };

        for (const HookRange range : ranges)
        {
            HWINEVENTHOOK hook = SetWinEventHook(range.minimum,
                                                 range.maximum,
                                                 nullptr,
                                                 &Impl::HookProc,
                                                 0,
                                                 0,
                                                 flags);
            if (hook == nullptr)
            {
                stopMonitoring();
                return false;
            }
            bool registered = false;
            {
                std::scoped_lock mapLock(hookMapMutex());
                for (HookOwnerSlot &slot : hookOwners())
                {
                    if (slot.hook == nullptr)
                    {
                        slot = {hook, this};
                        registered = true;
                        break;
                    }
                }
            }
            if (!registered)
            {
                static_cast<void>(UnhookWinEvent(hook));
                stopMonitoring();
                return false;
            }
            hooks[hookCount] = hook;
            ++hookCount;
        }
        return true;
    }

    void stopMonitoring() noexcept
    {
        stopping.store(true, std::memory_order_release);
        {
            std::scoped_lock mapLock(hookMapMutex());
            for (std::size_t index = 0; index < hookCount; ++index)
            {
                for (HookOwnerSlot &slot : hookOwners())
                {
                    if (slot.hook == hooks[index])
                    {
                        slot = {};
                        break;
                    }
                }
            }
        }
        for (std::size_t index = 0; index < hookCount; ++index)
        {
            static_cast<void>(UnhookWinEvent(hooks[index]));
            hooks[index] = nullptr;
        }
        hookCount = 0;
        while (callbacksInFlight.load(std::memory_order_acquire) != 0)
        {
            Sleep(0);
        }
        {
            std::scoped_lock lock(schedulerMutex);
            wake = nullptr;
            wakeContext = nullptr;
        }
    }

    [[nodiscard]] static bool ClassEquals(std::wstring_view value,
                                          std::wstring_view expected) noexcept
    {
        return value.size() == expected.size() &&
            _wcsnicmp(value.data(), expected.data(), value.size()) == 0;
    }

    [[nodiscard]] static bool QueryProcessCreationTime(
        std::uint32_t processId,
        std::uint64_t &creationTime) noexcept
    {
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,
                                     FALSE,
                                     processId);
        if (process == nullptr)
        {
            return false;
        }
        FILETIME created{};
        FILETIME exited{};
        FILETIME kernel{};
        FILETIME user{};
        const BOOL succeeded =
            GetProcessTimes(process, &created, &exited, &kernel, &user);
        static_cast<void>(CloseHandle(process));
        if (succeeded == FALSE)
        {
            return false;
        }
        creationTime =
            (static_cast<std::uint64_t>(created.dwHighDateTime) << 32U) |
            static_cast<std::uint64_t>(created.dwLowDateTime);
        return true;
    }

    [[nodiscard]] bool collectWindow(HWND window,
                                     EnumerationState &state)
    {
        const std::size_t observationCapacity =
            std::max(limits.identityBindingCapacity,
                     limits.capturedWindowCapacity);
        if (state.observations.size() >= observationCapacity)
        {
            state.capacityPressure = true;
            state.degraded = true;
            return true;
        }

        NativeWindowObservation observation;
        observation.identity.nativeToken = static_cast<NativeWindowToken>(
            reinterpret_cast<std::uintptr_t>(window));
        observation.zOrder = state.zOrder;
        observation.foreground = window == state.foreground;

        DWORD processId = 0;
        static_cast<void>(GetWindowThreadProcessId(window, &processId));
        observation.identity.processId =
            static_cast<std::uint32_t>(processId);
        if (processId == 0)
        {
            state.degraded = true;
        }
        if (processId != 0)
        {
            auto creation = cachedProcessCreationTimes.find(
                observation.identity.processId);
            if (creation == cachedProcessCreationTimes.end())
            {
                std::uint64_t creationTime = 0;
                const bool known = QueryProcessCreationTime(
                    observation.identity.processId,
                    creationTime);
                creation = cachedProcessCreationTimes
                               .emplace(observation.identity.processId,
                                        std::pair{creationTime, known})
                               .first;
            }
            observation.identity.processCreationTime =
                creation->second.first;
            observation.identity.processCreationTimeKnown =
                creation->second.second;
        }

        observation.explicitlyIgnored =
            state.ignored.contains(observation.identity.nativeToken);
        observation.explicitlyIncludedSelfWindow =
            !observation.explicitlyIgnored &&
            state.includedSelf.contains(observation.identity.nativeToken);
        if (observation.explicitlyIgnored ||
            (observation.identity.processId == currentProcessId &&
             !observation.explicitlyIncludedSelfWindow))
        {
            // Preserve native identity continuity without querying scene
            // geometry for windows that can never enter this provider.
            state.observations.push_back(observation);
            return true;
        }
        observation.visible = IsWindowVisible(window) != FALSE;
        observation.minimized = IsIconic(window) != FALSE;
        if (!observation.visible)
        {
            state.observations.push_back(observation);
            return true;
        }

        DWORD cloaked = 0;
        const HRESULT cloakResult = DwmGetWindowAttribute(
            window,
            DWMWA_CLOAKED,
            &cloaked,
            static_cast<DWORD>(sizeof(cloaked)));
        if (SUCCEEDED(cloakResult))
        {
            observation.cloaked = cloaked != 0;
        }
        else
        {
            observation.cloakMetadataKnown = false;
            state.degraded = true;
        }

        if (virtualDesktopManager != nullptr && observation.cloaked)
        {
            BOOL onCurrentDesktop = TRUE;
            const HRESULT desktopResult =
                virtualDesktopManager->IsWindowOnCurrentVirtualDesktop(
                    window, &onCurrentDesktop);
            if (SUCCEEDED(desktopResult))
            {
                observation.workspaceVisibilityKnown = true;
                observation.workspaceHidden = onCurrentDesktop == FALSE;
            }
            else
            {
                state.workspaceVisibilityCapability =
                    WorkspaceVisibilityCapability::degraded;
                state.degraded = true;
            }
        }
        else if (!observation.cloaked)
        {
            observation.workspaceVisibilityKnown = virtualDesktopManager != nullptr;
            observation.workspaceHidden = false;
        }

        if (!(observation.workspaceVisibilityKnown && observation.workspaceHidden) &&
            (observation.minimized || observation.cloaked))
        {
            // Only a confirmed other-workspace window overrides these
            // visibility exclusions during capture. All others need identity only.
            state.observations.push_back(observation);
            return true;
        }

        RECT bounds{};
        const HRESULT boundsResult = DwmGetWindowAttribute(
            window,
            DWMWA_EXTENDED_FRAME_BOUNDS,
            &bounds,
            static_cast<DWORD>(sizeof(bounds)));
        observation.boundsFromDwm = SUCCEEDED(boundsResult);
        if (!observation.boundsFromDwm)
        {
            if (GetWindowRect(window, &bounds) == FALSE)
            {
                observation.validBounds = false;
                state.degraded = true;
            }
            else
            {
                state.degraded = true;
            }
        }
        observation.desktopBoundsPixels = {
            static_cast<SceneUnit>(bounds.left),
            static_cast<SceneUnit>(bounds.top),
            static_cast<SceneUnit>(bounds.right),
            static_cast<SceneUnit>(bounds.bottom)};
        observation.validBounds = observation.validBounds &&
            bounds.left < bounds.right && bounds.top < bounds.bottom;

        wchar_t className[256]{};
        const int classLength = GetClassNameW(
            window,
            className,
            static_cast<int>(std::size(className)));
        std::wstring_view classView;
        if (classLength > 0)
        {
            classView = std::wstring_view(
                className,
                static_cast<std::size_t>(classLength));
        }
        else
        {
            observation.classificationMetadataKnown = false;
            state.degraded = true;
        }
        observation.desktopHost = ClassEquals(classView, L"Progman") ||
            ClassEquals(classView, L"WorkerW") ||
            ClassEquals(classView, L"XamlExplorerHostIslandWindow") ||
            ClassEquals(classView, L"XamlExplorerHostIslandWindow_WASDK") ||
            ClassEquals(classView, L"TopLevelWindowForOverflowXamlIsland") ||
            ClassEquals(classView, L"ForegroundStaging") ||
            ClassEquals(classView, L"SysDragImage") ||
            ClassEquals(classView, L"EdgeUiInputTopWndClass") ||
            ClassEquals(classView, L"EdgeUiInputWndClass") ||
            ClassEquals(classView, L"FancyZones_ZoneWindow");
        observation.taskbar = ClassEquals(classView, L"Shell_TrayWnd") ||
            ClassEquals(classView, L"Shell_SecondaryTrayWnd");
        observation.menu = ClassEquals(classView, L"#32768");
        observation.notification =
            ClassEquals(classView, L"tooltips_class32") ||
            ClassEquals(classView, L"Xaml_WindowedPopupClass") ||
            ClassEquals(classView, L"NotifyIconOverflowWindow") ||
            ClassEquals(classView, L"PopupHost") ||
            ClassEquals(classView, L"Microsoft.UI.Content.PopupWindowSiteBridge");

        if (!observation.desktopHost && !observation.taskbar &&
            !observation.menu && state.shellProcessId != 0 &&
            observation.identity.processId == state.shellProcessId &&
            !ClassEquals(classView, L"CabinetWClass") &&
            !ClassEquals(classView, L"ExploreWClass"))
        {
            SetLastError(ERROR_SUCCESS);
            const LONG_PTR windowStyle = GetWindowLongPtrW(window, GWL_STYLE);
            if (windowStyle == 0 && GetLastError() != ERROR_SUCCESS)
            {
                observation.classificationMetadataKnown = false;
                state.degraded = true;
            }
            else if ((windowStyle & static_cast<LONG_PTR>(WS_POPUP)) != 0 &&
                     (windowStyle &
                      static_cast<LONG_PTR>(WS_CAPTION | WS_THICKFRAME)) == 0)
            {
                observation.desktopHost = true;
            }
        }

        SetLastError(ERROR_SUCCESS);
        const LONG_PTR extendedStyle = GetWindowLongPtrW(window, GWL_EXSTYLE);
        if (extendedStyle == 0 && GetLastError() != ERROR_SUCCESS)
        {
            observation.classificationMetadataKnown = false;
            state.degraded = true;
        }
        observation.toolWindow =
            (extendedStyle & static_cast<LONG_PTR>(WS_EX_TOOLWINDOW)) != 0;
        observation.layered =
            (extendedStyle & static_cast<LONG_PTR>(WS_EX_LAYERED)) != 0;
        observation.transparent =
            (extendedStyle & static_cast<LONG_PTR>(WS_EX_TRANSPARENT)) != 0;

        if (observation.layered)
        {
            COLORREF colorKey = 0;
            BYTE alpha = 255;
            DWORD flags = 0;
            if (GetLayeredWindowAttributes(window,
                                           &colorKey,
                                           &alpha,
                                           &flags) != FALSE &&
                (flags & LWA_ALPHA) != 0)
            {
                observation.alphaKnown = true;
                observation.alpha = alpha;
            }
        }

        HRGN region = CreateRectRgn(0, 0, 0, 0);
        if (region != nullptr)
        {
            const int regionType = GetWindowRgn(window, region);
            bool simpleBoundsApplied = false;
            switch (regionType)
            {
            case ERROR:
                // Win32 provides no reliable way to distinguish an API error
                // from the overwhelmingly common "no custom Region" result.
                // Do not consult GetLastError or downgrade an ordinary window.
                observation.regionKind =
                    NativeWindowRegionKind::implicitRectangle;
                break;
            case SIMPLEREGION:
            {
                RECT localRegionBounds{};
                RECT windowRect{};
                RECT desktopRegionBounds{};
                RECT visibleRegionBounds{};
                if (GetRgnBox(region, &localRegionBounds) == SIMPLEREGION &&
                    GetWindowRect(window, &windowRect) != FALSE &&
                    TranslateLocalRegionRect(windowRect,
                                             localRegionBounds,
                                             desktopRegionBounds) &&
                    IntersectNonEmptyRect(desktopRegionBounds,
                                          bounds,
                                          visibleRegionBounds))
                {
                    observation.regionKind =
                        NativeWindowRegionKind::simpleRectangle;
                    observation.desktopBoundsPixels = {
                        static_cast<SceneUnit>(visibleRegionBounds.left),
                        static_cast<SceneUnit>(visibleRegionBounds.top),
                        static_cast<SceneUnit>(visibleRegionBounds.right),
                        static_cast<SceneUnit>(visibleRegionBounds.bottom)};
                    simpleBoundsApplied = true;
                }
                else
                {
                    observation.regionKind =
                        NativeWindowRegionKind::metadataUnknown;
                    observation.classificationMetadataKnown = false;
                    state.degraded = true;
                }
                break;
            }
            case COMPLEXREGION:
                observation.regionKind = NativeWindowRegionKind::complexShape;
                break;
            case NULLREGION:
                observation.regionKind = NativeWindowRegionKind::empty;
                break;
            default:
                observation.regionKind =
                    NativeWindowRegionKind::metadataUnknown;
                observation.classificationMetadataKnown = false;
                state.degraded = true;
                break;
            }
            if (DeleteObject(region) == FALSE)
            {
                observation.regionKind =
                    NativeWindowRegionKind::metadataUnknown;
                observation.classificationMetadataKnown = false;
                if (simpleBoundsApplied)
                {
                    observation.desktopBoundsPixels = {
                        static_cast<SceneUnit>(bounds.left),
                        static_cast<SceneUnit>(bounds.top),
                        static_cast<SceneUnit>(bounds.right),
                        static_cast<SceneUnit>(bounds.bottom)};
                }
                state.degraded = true;
            }
        }
        else
        {
            observation.regionKind = NativeWindowRegionKind::metadataUnknown;
            observation.classificationMetadataKnown = false;
            state.degraded = true;
        }

        state.observations.push_back(observation);
        return true;
    }

    static BOOL CALLBACK EnumCallback(HWND window, LPARAM contextValue)
    {
        auto &state = *reinterpret_cast<EnumerationState *>(contextValue);
        bool shouldContinue = false;
        try
        {
            shouldContinue = state.owner->collectWindow(window, state);
        }
        catch (...)
        {
            // Never allow a C++ allocation/query exception to unwind through
            // EnumWindows. FALSE makes the entire observation fail atomically.
            return FALSE;
        }
        if (state.zOrder !=
            (std::numeric_limits<std::uint32_t>::max)())
        {
            ++state.zOrder;
        }
        return shouldContinue ? TRUE : FALSE;
    }

    [[nodiscard]] WindowSceneCapture captureSynthetic(
        std::span<const NativeWindowObservation> observations,
        bool enumerationSucceeded,
        bool nativeQueriesDegraded,
        const WindowSceneRefreshRequest *refreshRequest,
        WorkspaceVisibilityCapability workspaceCapability,
        bool forceIdentityUnverified,
        std::uint64_t nowMilliseconds)
    {
        ++revision;
        WindowSceneCapture capture;
        capture.revision = revision;
        capture.enumerationSucceeded = enumerationSucceeded;
        capture.workspaceVisibilityCapability = workspaceCapability;

        if (!enumerationSucceeded)
        {
            capture.health = SnapshotHealth::failed;
            return capture;
        }

        // Identity is part of the same atomic observation as geometry. A
        // failed/capacity-truncated capture must not retire or advance the
        // last-known-good binding table.
        WindowIdentityRegistry candidateIdentities = identities;
        if (refreshRequest != nullptr)
        {
            candidateIdentities.applyIdentityHints(
                refreshRequest->identityHints,
                refreshRequest->identityHistoryUncertain);
        }
        candidateIdentities.beginEnumeration();
        std::scoped_lock motionLock(schedulerMutex);
        auto candidateMotions = motions;
        candidateMotions.reserve(limits.capturedWindowCapacity);
        std::unordered_set<NativeWindowToken> observedMotionTokens;
        capture.windows.reserve(
            std::min(observations.size(), limits.capturedWindowCapacity));
        bool identityDegraded = false;
        bool captureDegraded = nativeQueriesDegraded || motionCapacityPressure ||
            forceIdentityUnverified ||
            (refreshRequest != nullptr &&
             refreshRequest->identityHistoryUncertain);
        bool truncated = false;
        for (const NativeWindowObservation &observation : observations)
        {
            // A successful EnumWindows saw this native identity even when the
            // window is hidden/minimized/cloaked or otherwise scene-filtered.
            // Mark it live before classification so restore does not churn ID.
            const WindowIdentityAssignment identity =
                candidateIdentities.assign(observation.identity);
            bool motionActive = false;
            const auto motion = std::find_if(
                candidateMotions.begin(), candidateMotions.end(),
                [&observation](const MotionState &state) {
                    return state.nativeToken == observation.identity.nativeToken;
                });
            if (motion != candidateMotions.end())
            {
                const bool sameIdentity =
                    (motion->windowId.value == 0 ||
                     motion->windowId == identity.id) &&
                    (motion->processId == 0 ||
                     motion->processId == observation.identity.processId);
                if (sameIdentity &&
                    (motion->dragging || !motion->published ||
                     nowMilliseconds < motion->settleAtMilliseconds))
                {
                    if (!motion->dragging && !motion->published &&
                        nowMilliseconds >= motion->settleAtMilliseconds)
                    {
                        // Publication precedes the controller's fixed step.
                        // Keep a late first START/END capture observable across
                        // another native refresh before any simulation step.
                        motion->settleAtMilliseconds =
                            SaturatingAdd(nowMilliseconds, 100);
                    }
                    motion->windowId = identity.id;
                    motion->processId = observation.identity.processId;
                    motion->published = true;
                    observedMotionTokens.insert(observation.identity.nativeToken);
                    motionActive = true;
                }
                else
                {
                    candidateMotions.erase(motion);
                }
            }

            // A window on another virtual workspace is commonly reported as
            // cloaked (and may also look hidden/minimized) even though its
            // native identity still exists. Preserve that identity as an
            // explicit workspaceHidden fact, while retaining every other
            // exclusion such as self/taskbar/desktop host/invalid bounds.
            NativeWindowObservation sceneObservation = observation;
            if (observation.workspaceVisibilityKnown &&
                observation.workspaceHidden)
            {
                sceneObservation.visible = true;
                sceneObservation.visibilityMetadataKnown = true;
                sceneObservation.minimized = false;
                sceneObservation.cloaked = false;
                sceneObservation.cloakMetadataKnown = true;
            }
            const WindowClassification classification =
                ClassifyNativeWindow(sceneObservation, currentProcessId);
            if (!classification.included)
            {
                continue;
            }
            if (capture.windows.size() >= limits.capturedWindowCapacity)
            {
                truncated = true;
                continue;
            }

            identityDegraded = identityDegraded || identity.approximate;
            captureDegraded = captureDegraded ||
                HasReason(classification.approximationReason,
                          ApproximationReason::dwmBoundsUnavailable);
            const ApproximationReason approximationReason = CombineReasons(
                classification.approximationReason,
                CombineReasons(
                    identity.approximationReason,
                    forceIdentityUnverified
                        ? ApproximationReason::identityUnverified
                        : ApproximationReason::none));

            NativeWindowSceneInput window;
            window.id = identity.id;
            window.desktopBoundsPixels = observation.desktopBoundsPixels;
            window.zOrder = observation.zOrder;
            window.role = classification.role;
            window.workspaceHidden =
                observation.workspaceVisibilityKnown &&
                observation.workspaceHidden;
            window.occludesSnow = classification.occludesSnow;
            window.canCarrySnow = classification.canCarrySnow;
            window.motionActive = motionActive;
            window.participatesInWindowMode =
                classification.participatesInWindowMode;
            window.foreground = observation.foreground;
            window.accuracy = HasApproximation(approximationReason)
                ? GeometryAccuracy::approximate
                : GeometryAccuracy::exact;
            window.approximationReason = approximationReason;
            capture.windows.push_back(window);
        }
        candidateIdentities.finishEnumeration();
        capture.identityCapacityPressure =
            candidateIdentities.capacityPressure();
        if (capture.identityCapacityPressure || truncated)
        {
            // Publishing IDs that were evicted in this same capture, or a
            // front-only prefix with missing rear occluders, would corrupt the
            // next scene. Either hard capacity is therefore a safe failure.
            capture.windows.clear();
            capture.health = SnapshotHealth::failed;
            return capture;
        }
        identities = std::move(candidateIdentities);
        std::erase_if(candidateMotions, [&observedMotionTokens](const auto &entry) {
            return !observedMotionTokens.contains(entry.nativeToken);
        });
        motions = std::move(candidateMotions);
        motionCapacityPressure = false;
        updateMotionDeadline();
        capture.health = captureDegraded || identityDegraded
            ? SnapshotHealth::degraded
            : SnapshotHealth::healthy;
        return capture;
    }

    std::unordered_map<std::uint32_t, std::pair<std::uint64_t, bool>>
        cachedProcessCreationTimes;
    WindowSceneProviderLimits limits;
    std::uint32_t currentProcessId = 0;
    WindowIdentityRegistry identities;
    mutable std::mutex schedulerMutex;
    WindowSceneRefreshScheduler scheduler;
    WakeCallback wake = nullptr;
    void *wakeContext = nullptr;
    std::array<HWINEVENTHOOK, 4> hooks{};
    std::vector<MotionState> motions;
    bool motionCapacityPressure = false;
    std::size_t hookCount = 0;
    std::atomic<std::uint32_t> callbacksInFlight{0};
    std::atomic<bool> stopping{true};
    std::uint64_t revision = 0;
    Microsoft::WRL::ComPtr<IVirtualDesktopManager> virtualDesktopManager;
    WorkspaceVisibilityCapability workspaceVisibilityCapability =
        WorkspaceVisibilityCapability::unavailable;
};

WindowSceneProvider::WindowSceneProvider(WindowSceneProviderLimits limits,
                                         std::uint32_t currentProcessId)
    : impl_(std::make_unique<Impl>(limits, currentProcessId))
{
}

WindowSceneProvider::~WindowSceneProvider() = default;
WindowSceneProvider::WindowSceneProvider(WindowSceneProvider &&) noexcept =
    default;
WindowSceneProvider &WindowSceneProvider::operator=(
    WindowSceneProvider &&) noexcept = default;

bool WindowSceneProvider::startEventMonitoring(WakeCallback wake,
                                                void *context) noexcept
{
    return impl_->startMonitoring(wake, context);
}

void WindowSceneProvider::stopEventMonitoring() noexcept
{
    impl_->stopMonitoring();
}

bool WindowSceneProvider::eventMonitoringActive() const noexcept
{
    std::scoped_lock lock(impl_->schedulerMutex);
    return impl_->hookCount != 0;
}

bool WindowSceneProvider::recordEvent(
    const NativeWindowEvent &event) noexcept
{
    WakeCallback wakeToCall = nullptr;
    void *contextToCall = nullptr;
    bool transitioned = false;
    {
        std::scoped_lock lock(impl_->schedulerMutex);
        impl_->recordMotionEvent(event);
        transitioned = impl_->scheduler.record(event);
        if (transitioned)
        {
            wakeToCall = impl_->wake;
            contextToCall = impl_->wakeContext;
        }
    }
    if (wakeToCall != nullptr)
    {
        wakeToCall(contextToCall);
    }
    return transitioned;
}

void WindowSceneProvider::requestCalibration(
    std::uint64_t nowMilliseconds) noexcept
{
    static_cast<void>(recordEvent({NativeWindowEventKind::calibration,
                                   0,
                                   0,
                                   nowMilliseconds}));
}

std::optional<WindowSceneRefreshRequest>
WindowSceneProvider::beginScheduledRefresh(std::uint64_t nowMilliseconds)
{
    std::scoped_lock lock(impl_->schedulerMutex);
    return impl_->scheduler.beginRefresh(nowMilliseconds);
}

std::optional<WindowSceneRefreshRequest>
WindowSceneProvider::beginImmediateRefresh(std::uint64_t nowMilliseconds)
{
    std::scoped_lock lock(impl_->schedulerMutex);
    return impl_->scheduler.beginImmediateRefresh(nowMilliseconds);
}

void WindowSceneProvider::finishScheduledRefresh(
    bool succeeded,
    std::uint64_t nowMilliseconds) noexcept
{
    std::scoped_lock lock(impl_->schedulerMutex);
    impl_->scheduler.finishRefresh(succeeded, nowMilliseconds);
}

std::uint64_t WindowSceneProvider::millisecondsUntilScheduledRefresh(
    std::uint64_t nowMilliseconds) const noexcept
{
    std::scoped_lock lock(impl_->schedulerMutex);
    return impl_->scheduler.millisecondsUntilDue(nowMilliseconds);
}

WindowSceneCapture WindowSceneProvider::capture(
    std::span<const NativeWindowToken> explicitlyIgnoredWindows,
    const WindowSceneRefreshRequest *refreshRequest,
    std::span<const NativeWindowToken> explicitlyIncludedSelfWindows)
{
    Impl::EnumerationState state;
    state.owner = impl_.get();
    state.foreground = GetForegroundWindow();
    if (const HWND shellWindow = GetShellWindow(); shellWindow != nullptr)
    {
        DWORD shellPid = 0;
        if (GetWindowThreadProcessId(shellWindow, &shellPid) != 0)
            state.shellProcessId = static_cast<std::uint32_t>(shellPid);
    }
    state.workspaceVisibilityCapability =
        impl_->workspaceVisibilityCapability;
    if (state.workspaceVisibilityCapability ==
        WorkspaceVisibilityCapability::unavailable)
    {
        state.degraded = true;
    }
    state.observations.reserve(std::min<std::size_t>(
        impl_->limits.capturedWindowCapacity,
        256U));
    if (impl_->cachedProcessCreationTimes.size() > 2048U ||
        (refreshRequest != nullptr &&
         (refreshRequest->identityHistoryUncertain ||
          !refreshRequest->identityHints.empty())))
    {
        impl_->cachedProcessCreationTimes.clear();
    }
    state.ignored.reserve(explicitlyIgnoredWindows.size());
    for (const NativeWindowToken token : explicitlyIgnoredWindows)
    {
        state.ignored.insert(token);
    }
    state.includedSelf.reserve(explicitlyIncludedSelfWindows.size());
    for (const NativeWindowToken token : explicitlyIncludedSelfWindows)
    {
        if (!state.ignored.contains(token))
            state.includedSelf.insert(token);
    }

    SetLastError(ERROR_SUCCESS);
    const BOOL enumerationSucceeded = EnumWindows(
        &Impl::EnumCallback,
        reinterpret_cast<LPARAM>(&state));
    if (enumerationSucceeded != FALSE && state.capacityPressure)
    {
        WindowSceneCapture failed = impl_->captureSynthetic(
            {},
            false,
            true,
            nullptr,
            state.workspaceVisibilityCapability,
            true,
            static_cast<std::uint64_t>(GetTickCount64()));
        // EnumWindows itself completed, but the bounded observation could not
        // be represented atomically. Preserve that diagnostic distinction.
        failed.enumerationSucceeded = true;
        return failed;
    }
    bool monitoringActive = false;
    {
        std::scoped_lock lock(impl_->schedulerMutex);
        monitoringActive = impl_->hookCount != 0;
    }
    WindowSceneCapture capture = impl_->captureSynthetic(
        state.observations,
        enumerationSucceeded != FALSE,
        state.degraded,
        refreshRequest,
        state.workspaceVisibilityCapability,
        !monitoringActive,
        static_cast<std::uint64_t>(GetTickCount64()));
    return capture;
}

WindowSceneCapture WindowSceneProvider::captureSynthetic(
    std::span<const NativeWindowObservation> observations,
    bool enumerationSucceeded,
    bool nativeQueriesDegraded,
    const WindowSceneRefreshRequest *refreshRequest,
    WorkspaceVisibilityCapability workspaceVisibilityCapability,
    std::uint64_t nowMilliseconds)
{
    return impl_->captureSynthetic(observations,
                                   enumerationSucceeded,
                                   nativeQueriesDegraded,
                                   refreshRequest,
                                    workspaceVisibilityCapability,
                                    false,
                                    nowMilliseconds);
}

std::size_t WindowSceneProvider::identityBindingCount() const noexcept
{
    return impl_->identities.size();
}

std::size_t WindowSceneProvider::queuedIdentityHintCount() const noexcept
{
    std::scoped_lock lock(impl_->schedulerMutex);
    return impl_->scheduler.queuedIdentityHintCount();
}

std::size_t WindowSceneProvider::motionBindingCount() const noexcept
{
    std::scoped_lock lock(impl_->schedulerMutex);
    return impl_->motions.size();
}

}  // namespace yuki::windows
