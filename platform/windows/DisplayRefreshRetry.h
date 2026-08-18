#pragma once

#include <algorithm>
#include <cstdint>

namespace yuki::windows
{

enum class DisplayRefreshReason : std::uint32_t
{
    none          = 0,
    displayChange = 1u << 0,
    dpiChange     = 1u << 1,
    settingChange = 1u << 2,
};

[[nodiscard]] constexpr DisplayRefreshReason operator|(
    DisplayRefreshReason lhs,
    DisplayRefreshReason rhs) noexcept
{
    return static_cast<DisplayRefreshReason>(
        static_cast<std::uint32_t>(lhs) |
        static_cast<std::uint32_t>(rhs));
}

enum class DisplayRefreshAction : std::uint8_t
{
    attemptNow,
    scheduleRetry,
    terminalExit,
    none,
};

enum class DisplayRefreshRequestOrigin : std::uint8_t
{
    observed,
    transactionGenerated,
};

enum class DisplayRefreshCompletionRoute : std::uint8_t
{
    complete,
    postFollowUp,
    failTerminal,
    failContract,
};

[[nodiscard]] constexpr DisplayRefreshCompletionRoute
RouteDisplayRefreshCompletion(DisplayRefreshAction action) noexcept
{
    switch (action)
    {
    case DisplayRefreshAction::none:
        return DisplayRefreshCompletionRoute::complete;
    case DisplayRefreshAction::attemptNow:
        return DisplayRefreshCompletionRoute::postFollowUp;
    case DisplayRefreshAction::terminalExit:
        return DisplayRefreshCompletionRoute::failTerminal;
    case DisplayRefreshAction::scheduleRetry:
        return DisplayRefreshCompletionRoute::failContract;
    }
    return DisplayRefreshCompletionRoute::failContract;
}

// HWND-free retry state machine. Milliseconds are supplied by the caller so
// transition behavior is deterministic in tests.
class DisplayRefreshRetry
{
  public:
    static constexpr std::uint64_t kDeadlineMs = 2000;
    // With the prescribed 100/200/400/500 ms backoff, six attempts fit before
    // the two-second deadline (at approximately 0/100/300/700/1200/1700 ms).
    // This is an upper bound produced by the schedule, not an earlier terminal
    // gate: after the final failure the remaining-delay timer owns shutdown at
    // the original deadline.
    static constexpr std::uint32_t kMaximumAttempts = 6;
    static constexpr std::uint32_t kInitialDelayMs = 100;
    static constexpr std::uint32_t kMaximumDelayMs = 500;

    [[nodiscard]] constexpr DisplayRefreshAction request(
        DisplayRefreshReason reason,
        std::uint64_t        nowMilliseconds,
        DisplayRefreshRequestOrigin origin =
            DisplayRefreshRequestOrigin::observed) noexcept
    {
        // CreateWindow/SetWindowPos can synchronously send WM_DPICHANGED for
        // the exact candidate being installed. It is already covered by the
        // in-flight snapshot and must not create a self-sustaining follow-up.
        if (origin == DisplayRefreshRequestOrigin::transactionGenerated)
            return DisplayRefreshAction::none;

        // An observed request delivered from inside a native refresh call may
        // describe a second topology epoch that the current snapshot predates.
        // Record it before checking the old deadline: the outer attempt owns
        // deadline handling and must not be destroyed re-entrantly from a
        // synchronous window callback.
        if (active_ && inFlight_)
        {
            if (followUpReasons_ == DisplayRefreshReason::none)
                followUpStartedAtMs_ = nowMilliseconds;
            else
                followUpStartedAtMs_ =
                    std::min(followUpStartedAtMs_, nowMilliseconds);
            reasons_ = reasons_ | reason;
            followUpReasons_ = followUpReasons_ | reason;
            return DisplayRefreshAction::none;
        }

        reasons_ = reasons_ | reason;
        if (!active_)
        {
            active_ = true;
            attempts_ = 0;
            nextDelayMs_ = kInitialDelayMs;
            startedAtMs_ = nowMilliseconds;
            deadlineAtMs_ = nowMilliseconds + kDeadlineMs;
        }
        if (terminal(nowMilliseconds))
            return DisplayRefreshAction::terminalExit;
        if (!messageQueued_ && !timerArmed_ && !inFlight_)
        {
            messageQueued_ = true;
            return DisplayRefreshAction::attemptNow;
        }
        return DisplayRefreshAction::none;
    }

    [[nodiscard]] constexpr DisplayRefreshAction beginAttempt(
        std::uint64_t nowMilliseconds) noexcept
    {
        if (!active_)
            return DisplayRefreshAction::none;
        if (terminal(nowMilliseconds))
            return DisplayRefreshAction::terminalExit;
        // Only the one message queued by request()/timerFired() may begin
        // work. A duplicate/spurious WM_REFRESH_DISPLAYS, a re-entrant request,
        // or a retry timer still owning the sequence must not consume another
        // attempt.
        if (!messageQueued_ || timerArmed_ || inFlight_ ||
            attempts_ >= kMaximumAttempts)
        {
            return DisplayRefreshAction::none;
        }
        messageQueued_ = false;
        inFlight_      = true;
        ++attempts_;
        return DisplayRefreshAction::attemptNow;
    }

    [[nodiscard]] constexpr DisplayRefreshAction transientFailure(
        std::uint64_t nowMilliseconds) noexcept
    {
        if (terminal(nowMilliseconds))
            return DisplayRefreshAction::terminalExit;
        if (!active_ || !inFlight_)
            return DisplayRefreshAction::none;
        inFlight_  = false;
        timerArmed_ = true;
        return DisplayRefreshAction::scheduleRetry;
    }

    [[nodiscard]] constexpr DisplayRefreshAction unrecoverableFailure()
        const noexcept
    {
        return active_ ? DisplayRefreshAction::terminalExit
                       : DisplayRefreshAction::none;
    }

    [[nodiscard]] constexpr std::uint32_t retryDelay(
        std::uint64_t nowMilliseconds) const noexcept
    {
        if (!active_ || nowMilliseconds >= deadlineAtMs_)
            return 0;
        const std::uint64_t remaining = deadlineAtMs_ - nowMilliseconds;
        if (attempts_ >= kMaximumAttempts)
            return static_cast<std::uint32_t>(remaining);
        return static_cast<std::uint32_t>(
            std::min<std::uint64_t>(nextDelayMs_, remaining));
    }

    constexpr void retryScheduled() noexcept
    {
        if (attempts_ < kMaximumAttempts)
            nextDelayMs_ = std::min(nextDelayMs_ * 2, kMaximumDelayMs);
    }

    [[nodiscard]] constexpr DisplayRefreshAction timerFired(
        std::uint64_t nowMilliseconds) noexcept
    {
        if (!timerArmed_)
            return DisplayRefreshAction::none;
        timerArmed_ = false;
        if (!active_)
            return DisplayRefreshAction::none;
        if (terminal(nowMilliseconds))
            return DisplayRefreshAction::terminalExit;
        // The sixth failure arms one final timer for the exact remaining
        // deadline. Even a synthetic early wake must not queue attempt seven.
        if (attempts_ >= kMaximumAttempts)
        {
            timerArmed_ = true;
            return DisplayRefreshAction::none;
        }
        messageQueued_ = true;
        return DisplayRefreshAction::attemptNow;
    }

    [[nodiscard]] constexpr DisplayRefreshAction succeeded(
        std::uint64_t nowMilliseconds) noexcept
    {
        if (!active_ || !inFlight_)
            return DisplayRefreshAction::none;
        if (terminal(nowMilliseconds))
            return DisplayRefreshAction::terminalExit;

        const DisplayRefreshReason followUpReasons = followUpReasons_;
        const std::uint64_t followUpStartedAt = followUpStartedAtMs_;
        *this = {};
        if (followUpReasons == DisplayRefreshReason::none)
            return DisplayRefreshAction::none;

        // Promotion resets attempt/backoff ownership, but its wall-clock
        // deadline remains anchored to the earliest observed event. Finishing
        // the old transaction can never extend the new event's two seconds.
        active_        = true;
        attempts_      = 0;
        nextDelayMs_   = kInitialDelayMs;
        startedAtMs_   = followUpStartedAt;
        deadlineAtMs_  = followUpStartedAt + kDeadlineMs;
        reasons_       = followUpReasons;
        if (terminal(nowMilliseconds))
            return DisplayRefreshAction::terminalExit;

        // The first follow-up enumeration is immediate. kInitialDelayMs is
        // only the retry delay if that attempt fails.
        messageQueued_ = true;
        return DisplayRefreshAction::attemptNow;
    }

    [[nodiscard]] constexpr bool terminal(
        std::uint64_t nowMilliseconds) const noexcept
    {
        return active_ && nowMilliseconds >= deadlineAtMs_;
    }

    // An attempt may begin just before the deadline and block inside native
    // display APIs. The caller checks this again after the transaction so a
    // late result can never be committed as a timely topology.
    [[nodiscard]] constexpr bool deadlineExpired(
        std::uint64_t nowMilliseconds) const noexcept
    {
        return active_ && nowMilliseconds >= deadlineAtMs_;
    }

    [[nodiscard]] constexpr bool active() const noexcept { return active_; }
    [[nodiscard]] constexpr bool messageQueued() const noexcept
    {
        return messageQueued_;
    }
    [[nodiscard]] constexpr bool timerArmed() const noexcept
    {
        return timerArmed_;
    }
    [[nodiscard]] constexpr bool inFlight() const noexcept
    {
        return inFlight_;
    }
    [[nodiscard]] constexpr std::uint32_t attempts() const noexcept
    {
        return attempts_;
    }
    [[nodiscard]] constexpr std::uint64_t startedAt() const noexcept
    {
        return startedAtMs_;
    }
    [[nodiscard]] constexpr std::uint64_t deadlineAt() const noexcept
    {
        return deadlineAtMs_;
    }
    [[nodiscard]] constexpr DisplayRefreshReason reasons() const noexcept
    {
        return reasons_;
    }
    [[nodiscard]] constexpr DisplayRefreshReason followUpReasons()
        const noexcept
    {
        return followUpReasons_;
    }
    [[nodiscard]] constexpr bool followUpPending() const noexcept
    {
        return followUpReasons_ != DisplayRefreshReason::none;
    }
    [[nodiscard]] constexpr std::uint64_t followUpStartedAt() const noexcept
    {
        return followUpStartedAtMs_;
    }

  private:
    bool                 active_ = false;
    bool                 messageQueued_ = false;
    bool                 timerArmed_ = false;
    bool                 inFlight_ = false;
    std::uint32_t        attempts_ = 0;
    std::uint32_t        nextDelayMs_ = kInitialDelayMs;
    std::uint64_t        startedAtMs_ = 0;
    std::uint64_t        deadlineAtMs_ = 0;
    DisplayRefreshReason reasons_ = DisplayRefreshReason::none;
    DisplayRefreshReason followUpReasons_ = DisplayRefreshReason::none;
    std::uint64_t        followUpStartedAtMs_ = 0;
};

}  // namespace yuki::windows
