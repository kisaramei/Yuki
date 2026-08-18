#include "DisplayRefreshRetry.h"
#include "TaskbarSceneReadiness.h"

#include <iostream>
#include <iterator>
#include <string_view>
#include <vector>

namespace
{
class TestContext
{
  public:
    void check(bool condition, std::string_view description)
    {
        ++checks_;
        if (!condition)
        {
            ++failures_;
            std::cerr << "FAIL: " << description << '\n';
        }
    }

    [[nodiscard]] int finish() const
    {
        if (failures_ != 0)
        {
            std::cerr << "FAILED: " << failures_ << " of " << checks_
                      << " display retry checks\n";
            return 1;
        }
        std::cout << "PASS: " << checks_ << " display retry checks\n";
        return 0;
    }

  private:
    int checks_ = 0;
    int failures_ = 0;
};

using yuki::windows::DisplayRefreshAction;
using yuki::windows::DisplayRefreshReason;
using yuki::windows::DisplayRefreshRetry;
using yuki::windows::TaskbarSceneReadiness;
using yuki::windows::TaskbarSceneState;

void TestRequestMerging(TestContext &test)
{
    DisplayRefreshRetry retry;
    test.check(retry.request(DisplayRefreshReason::displayChange, 1000) ==
                   DisplayRefreshAction::attemptNow,
               "first request queues an immediate attempt");
    test.check(retry.request(DisplayRefreshReason::dpiChange, 1200) ==
                   DisplayRefreshAction::none,
               "duplicate request is merged without another message");
    test.check(retry.startedAt() == 1000 && retry.deadlineAt() == 3000,
               "merged request does not extend the two-second deadline");
    test.check(static_cast<unsigned int>(retry.reasons()) == 3u,
               "merged request retains all reason flags");
}

void TestTransientRecovery(TestContext &test)
{
    DisplayRefreshRetry retry;
    test.check(retry.request(DisplayRefreshReason::displayChange, 0) ==
                   DisplayRefreshAction::attemptNow,
               "recovery sequence begins immediately");
    test.check(retry.beginAttempt(0) == DisplayRefreshAction::attemptNow &&
                   retry.attempts() == 1,
               "attempt count advances when work begins");
    test.check(retry.transientFailure(10) ==
                   DisplayRefreshAction::scheduleRetry &&
                   retry.retryDelay(10) == 100,
               "transient failure schedules bounded backoff");
    retry.retryScheduled();
    test.check(retry.request(DisplayRefreshReason::settingChange, 60) ==
                   DisplayRefreshAction::none &&
                   retry.timerArmed() && retry.deadlineAt() == 2000 &&
                   static_cast<unsigned int>(retry.reasons()) == 5u,
               "request arriving while retry timer is armed is merged without extending deadline");
    test.check(retry.timerFired(110) == DisplayRefreshAction::attemptNow,
               "retry timer queues the recovery attempt");
    test.check(retry.beginAttempt(110) == DisplayRefreshAction::attemptNow &&
                   retry.attempts() == 2,
               "recovery attempt remains in the original sequence");
    retry.succeeded();
    test.check(!retry.active() && retry.attempts() == 0 &&
                   retry.reasons() == DisplayRefreshReason::none &&
                   !retry.inFlight(),
               "successful commit clears pending state");
    test.check(retry.timerFired(120) == DisplayRefreshAction::none &&
                   retry.beginAttempt(120) == DisplayRefreshAction::none,
               "late timer or duplicate refresh message is harmless after success");
}

void TestAttemptStateGuards(TestContext &test)
{
    DisplayRefreshRetry retry;
    test.check(retry.request(DisplayRefreshReason::displayChange, 1000) ==
                   DisplayRefreshAction::attemptNow &&
                   retry.messageQueued() && !retry.inFlight(),
               "new sequence owns exactly one queued refresh message");
    test.check(retry.beginAttempt(1000) == DisplayRefreshAction::attemptNow &&
                   retry.inFlight() && !retry.messageQueued() &&
                   retry.attempts() == 1,
               "queued message becomes one in-flight attempt");
    test.check(retry.request(DisplayRefreshReason::settingChange, 1010) ==
                   DisplayRefreshAction::none &&
                   retry.beginAttempt(1010) == DisplayRefreshAction::none &&
                   retry.inFlight() && retry.attempts() == 1 &&
                   retry.deadlineAt() == 3000 &&
                   static_cast<unsigned int>(retry.reasons()) == 5u,
               "re-entrant request merges without queuing or beginning more work");
    test.check(retry.transientFailure(1020) ==
                   DisplayRefreshAction::scheduleRetry &&
                   retry.timerArmed() && !retry.inFlight(),
               "failed in-flight attempt transfers ownership to the retry timer");
    test.check(retry.request(DisplayRefreshReason::dpiChange, 1030) ==
                   DisplayRefreshAction::none &&
                   retry.beginAttempt(1030) == DisplayRefreshAction::none &&
                   retry.timerArmed() && retry.attempts() == 1 &&
                   static_cast<unsigned int>(retry.reasons()) == 7u,
               "request and spurious begin while timer-armed only merge reasons");
    test.check(retry.transientFailure(1040) == DisplayRefreshAction::none &&
                   retry.timerArmed() && retry.attempts() == 1,
               "duplicate failure callback cannot mutate timer-owned state");
    retry.retryScheduled();
    test.check(retry.timerFired(1120) == DisplayRefreshAction::attemptNow &&
                   retry.messageQueued() && !retry.timerArmed(),
               "real retry timer queues exactly one new message");
    test.check(retry.beginAttempt(1120) == DisplayRefreshAction::attemptNow &&
                   retry.inFlight() && retry.attempts() == 2,
               "timer-queued message begins the second attempt");
    retry.succeeded();
    test.check(!retry.active() && !retry.messageQueued() &&
                   !retry.timerArmed() && !retry.inFlight() &&
                   retry.attempts() == 0,
               "success resets every ownership state");
}

void TestPersistentFailureTerminates(TestContext &test)
{
    DisplayRefreshRetry retry;
    test.check(retry.request(DisplayRefreshReason::settingChange, 0) ==
                   DisplayRefreshAction::attemptNow,
               "persistent failure sequence begins immediately");

    std::uint64_t now = 0;
    for (std::uint32_t attempt = 1;
         attempt <= DisplayRefreshRetry::kMaximumAttempts;
         ++attempt)
    {
        test.check(retry.beginAttempt(now) ==
                        DisplayRefreshAction::attemptNow,
                    "scheduled attempt is allowed before the deadline");

        const DisplayRefreshAction failure = retry.transientFailure(now);
        test.check(failure == DisplayRefreshAction::scheduleRetry,
                   "failure before the deadline remains retryable");
        const std::uint32_t delay = retry.retryDelay(now);
        test.check(delay > 0 && now + delay <= retry.deadlineAt(),
                   "backoff remains positive and inside the deadline");
        retry.retryScheduled();

        if (attempt < DisplayRefreshRetry::kMaximumAttempts)
        {
            now += delay;
            test.check(retry.timerFired(now) ==
                           DisplayRefreshAction::attemptNow,
                       "backoff timer queues the next bounded attempt");
        }
    }

    test.check(now == 1700 && retry.attempts() == 6,
               "prescribed backoff places the sixth attempt at 1700 ms");
    test.check(retry.retryDelay(now) == 300 &&
                   !retry.deadlineExpired(1999),
               "final failure waits for the original deadline instead of terminating early");
    test.check(retry.request(DisplayRefreshReason::displayChange, 1800) ==
                   DisplayRefreshAction::none &&
                   retry.beginAttempt(1800) == DisplayRefreshAction::none &&
                   retry.attempts() == 6 && retry.timerArmed(),
               "external request and spurious refresh cannot create attempt seven");
    test.check(retry.timerFired(1999) == DisplayRefreshAction::none &&
                   retry.attempts() == 6 && retry.timerArmed(),
               "synthetic early final-timer wake cannot create attempt seven");
    test.check(retry.request(DisplayRefreshReason::settingChange, 1999) ==
                   DisplayRefreshAction::none &&
                   retry.beginAttempt(1999) == DisplayRefreshAction::none &&
                   retry.attempts() == 6,
               "requests remain merged throughout the final deadline wait");
    test.check(retry.timerFired(2000) ==
                   DisplayRefreshAction::terminalExit,
               "persistent failure terminates at the two-second deadline");

    DisplayRefreshRetry observedRhythm;
    test.check(observedRhythm.request(DisplayRefreshReason::displayChange, 0) ==
                   DisplayRefreshAction::attemptNow,
               "observed six-attempt rhythm starts immediately");
    constexpr std::uint64_t observedAttemptTimes[] = {
        15, 125, 328, 734, 1234, 1734};
    for (std::size_t attempt = 0;
         attempt < std::size(observedAttemptTimes);
         ++attempt)
    {
        const std::uint64_t attemptTime = observedAttemptTimes[attempt];
        test.check(observedRhythm.beginAttempt(attemptTime) ==
                       DisplayRefreshAction::attemptNow,
                   "observed attempt begins before the deadline");
        test.check(observedRhythm.transientFailure(attemptTime) ==
                       DisplayRefreshAction::scheduleRetry,
                   "observed failure before the deadline remains retryable");
        if (attempt + 1 < std::size(observedAttemptTimes))
        {
            observedRhythm.retryScheduled();
            test.check(observedRhythm.timerFired(
                           observedAttemptTimes[attempt + 1]) ==
                           DisplayRefreshAction::attemptNow,
                       "observed timer rhythm queues the next attempt");
        }
    }
    test.check(observedRhythm.retryDelay(1734) == 266,
               "sixth failure at 1734 ms waits the remaining 266 ms");
    test.check(observedRhythm.timerFired(2000) ==
                   DisplayRefreshAction::terminalExit,
               "observed rhythm has no grace beyond the hard deadline");

    DisplayRefreshRetry deadline;
    test.check(deadline.request(DisplayRefreshReason::dpiChange, 1000) ==
                   DisplayRefreshAction::attemptNow,
               "deadline sequence begins immediately");
    test.check(deadline.beginAttempt(3000) ==
                   DisplayRefreshAction::terminalExit,
               "two-second deadline produces terminal action");

    DisplayRefreshRetry deadlineTimer;
    test.check(deadlineTimer.request(DisplayRefreshReason::dpiChange, 1000) ==
                   DisplayRefreshAction::attemptNow &&
                   deadlineTimer.beginAttempt(1000) ==
                       DisplayRefreshAction::attemptNow &&
                   deadlineTimer.transientFailure(1001) ==
                       DisplayRefreshAction::scheduleRetry,
               "deadline timer sequence begins from a real failed attempt");
    test.check(deadlineTimer.timerFired(3000) ==
                   DisplayRefreshAction::terminalExit,
               "armed timer wake at the deadline is terminal");

    DisplayRefreshRetry unrecoverable;
    test.check(unrecoverable.request(DisplayRefreshReason::displayChange, 0) ==
                   DisplayRefreshAction::attemptNow &&
                   unrecoverable.unrecoverableFailure() ==
                       DisplayRefreshAction::terminalExit,
               "unrecoverable refresh failure requests terminal exit");

    DisplayRefreshRetry inFlight;
    test.check(inFlight.request(DisplayRefreshReason::displayChange, 1000) ==
                   DisplayRefreshAction::attemptNow &&
                   inFlight.beginAttempt(2999) ==
                       DisplayRefreshAction::attemptNow &&
                   !inFlight.deadlineExpired(2999) &&
                   inFlight.deadlineExpired(3000),
               "attempt completing across the original deadline is rejected");
}

void TestTaskbarSceneReadiness(TestContext &test)
{
    TaskbarSceneReadiness readiness;
    std::vector<int> carriers;
    const auto replaceCarriers = [&carriers](const auto &update,
                                              std::vector<int> current) {
        if (update.replacePreviousCapture)
            carriers.clear();
        if (update.useCurrentCapture)
            carriers = std::move(current);
    };

    const auto initial =
        readiness.topologyCommitted(true, true, true, 2, 1001);
    replaceCarriers(initial, {1, 2});
    test.check(initial.state == TaskbarSceneState::ready &&
                   initial.generation == 1 && initial.useCurrentCapture &&
                   carriers.size() == 2,
               "a verified two-display taskbar capture starts generation one ready");

    const auto clone =
        readiness.topologyCommitted(true, true, false, 0, 2001);
    replaceCarriers(clone, {});
    test.check(clone.state == TaskbarSceneState::pending &&
                   clone.generation == 2 && clone.replacePreviousCapture &&
                   carriers.empty(),
               "clone commits its display scene pending without retaining two old trays");
    test.check(readiness.observed() == 0 && !clone.recovered(),
               "pending clone scene publishes no stale taskbar observation");

    const auto recovered =
        readiness.periodicCapture(true, true, 1, 3001);
    replaceCarriers(recovered, {3});
    test.check(recovered.state == TaskbarSceneState::ready &&
                   recovered.generation == 2 && recovered.recovered() &&
                   recovered.captureChanged() &&
                   carriers == std::vector<int>{3},
               "a later verified clone tray atomically recovers in the same generation");

    const auto unchangedGeometry =
        readiness.periodicCapture(true, true, 1, 3001);
    test.check(!unchangedGeometry.recovered() &&
                   !unchangedGeometry.captureChanged(),
               "an identical ready capture does not create repetitive state evidence");

    const auto movedGeometry =
        readiness.periodicCapture(true, true, 1, 3002);
    test.check(!movedGeometry.recovered() && movedGeometry.captureChanged() &&
                   movedGeometry.previousObserved == movedGeometry.observed,
               "ready geometry movement emits evidence even when observation count is unchanged");

    const auto transient =
        readiness.periodicCapture(false, false, 0, 0);
    replaceCarriers(transient, {99});
    test.check(transient.state == TaskbarSceneState::pending &&
                   transient.degraded() && carriers.empty(),
               "an unavailable Shell capture degrades to zero carriers instead of stale data");

    const auto currentButPending =
        readiness.periodicCapture(true, false, 1, 4001);
    replaceCarriers(currentButPending, {4});
    test.check(currentButPending.state == TaskbarSceneState::pending &&
                   currentButPending.useCurrentCapture &&
                   carriers == std::vector<int>{4},
               "a current self-consistent carrier may be used while continuity remains pending");

    TaskbarSceneReadiness explorerAbsent;
    std::vector<int> absentCarriers = {7, 8};
    const auto absentCommit =
        explorerAbsent.topologyCommitted(true, false, false, 2, 5001);
    if (absentCommit.replacePreviousCapture)
        absentCarriers.clear();
    test.check(absentCommit.state == TaskbarSceneState::pending &&
                   !absentCommit.useCurrentCapture &&
                   absentCarriers.empty(),
               "Explorer absence commits safely with zero carriers");
    for (int index = 0; index < 20; ++index)
    {
        const auto absentPoll =
            explorerAbsent.periodicCapture(false, false, 0, 5001);
        if (absentPoll.replacePreviousCapture)
            absentCarriers.clear();
    }
    test.check(explorerAbsent.state() == TaskbarSceneState::pending &&
                   explorerAbsent.generation() == 1 &&
                   explorerAbsent.observed() == 0 && absentCarriers.empty(),
               "long-lived Explorer absence stays bounded and never recreates stale carriers");
    test.check(explorerAbsent.fingerprint() == 0,
               "an unusable capture cannot retain a stale geometry fingerprint");
}
}  // namespace

int main()
{
    TestContext test;
    TestRequestMerging(test);
    TestTransientRecovery(test);
    TestAttemptStateGuards(test);
    TestPersistentFailureTerminates(test);
    TestTaskbarSceneReadiness(test);
    return test.finish();
}
