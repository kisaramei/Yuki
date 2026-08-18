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
using yuki::windows::DisplayRefreshCompletionRoute;
using yuki::windows::DisplayRefreshReason;
using yuki::windows::DisplayRefreshRequestOrigin;
using yuki::windows::DisplayRefreshRetry;
using yuki::windows::RouteDisplayRefreshCompletion;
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
    test.check(retry.succeeded(115) == DisplayRefreshAction::none,
               "successful retry without an in-flight event needs no follow-up");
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
    test.check(retry.request(
                   DisplayRefreshReason::settingChange,
                   1010,
                   DisplayRefreshRequestOrigin::transactionGenerated) ==
                   DisplayRefreshAction::none &&
                   retry.beginAttempt(1010) == DisplayRefreshAction::none &&
                   retry.inFlight() && retry.attempts() == 1 &&
                   retry.deadlineAt() == 3000 &&
                   static_cast<unsigned int>(retry.reasons()) == 1u &&
                   !retry.followUpPending(),
               "transaction-generated re-entrant request cannot queue more work");
    test.check(retry.transientFailure(1020) ==
                   DisplayRefreshAction::scheduleRetry &&
                   retry.timerArmed() && !retry.inFlight(),
               "failed in-flight attempt transfers ownership to the retry timer");
    test.check(retry.request(DisplayRefreshReason::dpiChange, 1030) ==
                   DisplayRefreshAction::none &&
                   retry.beginAttempt(1030) == DisplayRefreshAction::none &&
                   retry.timerArmed() && retry.attempts() == 1 &&
                   static_cast<unsigned int>(retry.reasons()) == 3u,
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
    test.check(retry.succeeded(1130) == DisplayRefreshAction::none,
               "success without an observed in-flight request has no follow-up");
    test.check(!retry.active() && !retry.messageQueued() &&
                   !retry.timerArmed() && !retry.inFlight() &&
                   retry.attempts() == 0,
               "success resets every ownership state");
}

void TestInFlightFollowUpPromotion(TestContext &test)
{
    DisplayRefreshRetry retry;
    test.check(retry.request(DisplayRefreshReason::displayChange, 1000) ==
                       DisplayRefreshAction::attemptNow &&
                   retry.beginAttempt(1000) ==
                       DisplayRefreshAction::attemptNow,
               "request A begins one in-flight transaction");
    test.check(retry.request(DisplayRefreshReason::dpiChange, 1100) ==
                       DisplayRefreshAction::none &&
                   retry.followUpPending() &&
                   retry.followUpReasons() == DisplayRefreshReason::dpiChange &&
                   retry.followUpStartedAt() == 1100 &&
                   retry.attempts() == 1 && !retry.messageQueued(),
               "observed request B is retained without re-entering A");

    test.check(retry.succeeded(1200) ==
                       DisplayRefreshAction::attemptNow &&
                   retry.active() && retry.messageQueued() &&
                   !retry.inFlight() && retry.attempts() == 0 &&
                   retry.startedAt() == 1100 && retry.deadlineAt() == 3100 &&
                   retry.reasons() == DisplayRefreshReason::dpiChange &&
                   !retry.followUpPending(),
               "A success promotes B with its arrival-anchored deadline");
    test.check(retry.beginAttempt(1200) ==
                       DisplayRefreshAction::attemptNow &&
                   retry.attempts() == 1,
               "promoted B owns exactly one queued attempt");
    test.check(retry.succeeded(1210) == DisplayRefreshAction::none &&
                   !retry.active() && !retry.messageQueued() &&
                   !retry.timerArmed() && !retry.inFlight() &&
                   retry.attempts() == 0 &&
                   retry.reasons() == DisplayRefreshReason::none &&
                   !retry.followUpPending(),
               "follow-up success returns every state field to zero");
}

void TestSucceededStateGuards(TestContext &test)
{
    DisplayRefreshRetry inactive;
    test.check(inactive.succeeded(1000) == DisplayRefreshAction::none &&
                   !inactive.active() && inactive.attempts() == 0 &&
                   inactive.startedAt() == 0 && inactive.deadlineAt() == 0 &&
                   inactive.reasons() == DisplayRefreshReason::none,
               "inactive success is a no-op with every field unchanged");

    DisplayRefreshRetry queued;
    test.check(queued.request(DisplayRefreshReason::displayChange, 1000) ==
                       DisplayRefreshAction::attemptNow &&
                   queued.succeeded(1100) == DisplayRefreshAction::none &&
                   queued.active() && queued.messageQueued() &&
                   !queued.inFlight() && queued.attempts() == 0 &&
                   queued.startedAt() == 1000 &&
                   queued.deadlineAt() == 3000 &&
                   queued.reasons() == DisplayRefreshReason::displayChange,
               "queued but non-in-flight success cannot consume the sequence");
}

void TestMultipleInFlightRequestsMergeOnce(TestContext &test)
{
    DisplayRefreshRetry retry;
    test.check(retry.request(DisplayRefreshReason::displayChange, 1000) ==
                       DisplayRefreshAction::attemptNow &&
                   retry.beginAttempt(1000) ==
                       DisplayRefreshAction::attemptNow,
               "multi-request sequence begins A");
    test.check(retry.request(DisplayRefreshReason::dpiChange, 1100) ==
                       DisplayRefreshAction::none &&
                   retry.request(DisplayRefreshReason::settingChange, 1150) ==
                       DisplayRefreshAction::none &&
                   static_cast<unsigned int>(retry.followUpReasons()) == 6u &&
                   retry.followUpStartedAt() == 1100,
               "B and C merge reasons without extending B's arrival time");
    test.check(retry.request(DisplayRefreshReason::dpiChange, 1050) ==
                       DisplayRefreshAction::none &&
                   static_cast<unsigned int>(retry.followUpReasons()) == 6u &&
                   retry.followUpStartedAt() == 1050,
               "an out-of-order synthetic request moves the anchor earlier");
    test.check(retry.succeeded(1200) == DisplayRefreshAction::attemptNow &&
                   retry.messageQueued() && retry.attempts() == 0 &&
                   static_cast<unsigned int>(retry.reasons()) == 6u &&
                   retry.startedAt() == 1050 && retry.deadlineAt() == 3050,
               "all merged requests produce exactly one follow-up message");
    test.check(retry.request(DisplayRefreshReason::displayChange, 1250) ==
                       DisplayRefreshAction::none &&
                   retry.startedAt() == 1050 && retry.deadlineAt() == 3050 &&
                   static_cast<unsigned int>(retry.reasons()) == 7u &&
                   retry.beginAttempt(1250) ==
                       DisplayRefreshAction::attemptNow &&
                   retry.beginAttempt(1250) == DisplayRefreshAction::none &&
                   retry.attempts() == 1 && !retry.followUpPending(),
               "a queued request merges without extending or duplicating the follow-up");
    test.check(retry.succeeded(1260) == DisplayRefreshAction::none &&
                   !retry.active(),
               "the merged follow-up does not recursively reproduce itself");
}

void TestFailurePreservesFollowUp(TestContext &test)
{
    DisplayRefreshRetry retry;
    test.check(retry.request(DisplayRefreshReason::displayChange, 100) ==
                       DisplayRefreshAction::attemptNow &&
                   retry.beginAttempt(100) ==
                       DisplayRefreshAction::attemptNow &&
                   retry.request(DisplayRefreshReason::settingChange, 150) ==
                       DisplayRefreshAction::none,
               "failure scenario records B during A");
    test.check(retry.transientFailure(200) ==
                       DisplayRefreshAction::scheduleRetry &&
                   retry.attempts() == 1 && retry.startedAt() == 100 &&
                   retry.deadlineAt() == 2100 && retry.followUpPending() &&
                   retry.followUpReasons() ==
                       DisplayRefreshReason::settingChange &&
                   retry.followUpStartedAt() == 150 &&
                   static_cast<unsigned int>(retry.reasons()) == 5u,
               "A failure preserves its old budget and the new reason");
    test.check(retry.retryDelay(200) == 100,
               "B does not alter A's existing backoff");
    retry.retryScheduled();
    test.check(retry.timerArmed() && retry.followUpReasons() ==
                                           DisplayRefreshReason::settingChange &&
                   retry.startedAt() == 100 && retry.deadlineAt() == 2100 &&
                   retry.followUpStartedAt() == 150 &&
                   retry.timerFired(300) == DisplayRefreshAction::attemptNow &&
                   retry.followUpReasons() ==
                       DisplayRefreshReason::settingChange &&
                   retry.startedAt() == 100 && retry.deadlineAt() == 2100 &&
                   retry.beginAttempt(300) ==
                       DisplayRefreshAction::attemptNow &&
                   retry.attempts() == 2 && retry.followUpPending() &&
                   retry.followUpReasons() ==
                       DisplayRefreshReason::settingChange &&
                   retry.startedAt() == 100 && retry.deadlineAt() == 2100 &&
                   retry.followUpStartedAt() == 150,
               "A retry preserves B's reason and original arrival time");
    test.check(retry.succeeded(320) == DisplayRefreshAction::attemptNow &&
                   retry.attempts() == 0 && retry.startedAt() == 150 &&
                   retry.deadlineAt() == 2150 &&
                   retry.retryDelay(320) == 100 &&
                   retry.reasons() == DisplayRefreshReason::settingChange,
               "event B resets attempts but not its wall-clock deadline");
    test.check(retry.beginAttempt(320) ==
                       DisplayRefreshAction::attemptNow &&
                   retry.succeeded(330) == DisplayRefreshAction::none &&
                   !retry.active(),
               "the preserved follow-up completes and clears cleanly");
}

void TestGeneratedMessagesAndExecutionSeam(TestContext &test)
{
    DisplayRefreshRetry generated;
    test.check(generated.request(
                   DisplayRefreshReason::dpiChange,
                   0,
                   DisplayRefreshRequestOrigin::transactionGenerated) ==
                       DisplayRefreshAction::none &&
                   !generated.active(),
               "transaction-generated DPI while idle cannot start a sequence");
    test.check(generated.request(DisplayRefreshReason::displayChange, 10) ==
                       DisplayRefreshAction::attemptNow &&
                   generated.beginAttempt(10) ==
                       DisplayRefreshAction::attemptNow,
               "observed request starts the generated-message scenario");
    for (std::uint64_t now = 11; now != 21; ++now)
    {
        test.check(generated.request(
                       DisplayRefreshReason::dpiChange,
                       now,
                       DisplayRefreshRequestOrigin::transactionGenerated) ==
                           DisplayRefreshAction::none,
                   "repeated transaction-generated DPI remains coalesced away");
    }
    test.check(!generated.followUpPending() &&
                   generated.followUpStartedAt() == 0 &&
                   generated.reasons() == DisplayRefreshReason::displayChange &&
                   generated.request(DisplayRefreshReason::settingChange, 21) ==
                       DisplayRefreshAction::none &&
                   generated.followUpPending() &&
                   generated.followUpStartedAt() == 21,
               "generated messages leave timing empty and a later observed event starts it");
    test.check(generated.request(
                   DisplayRefreshReason::dpiChange,
                   1,
                   DisplayRefreshRequestOrigin::transactionGenerated) ==
                       DisplayRefreshAction::none &&
                   generated.followUpReasons() ==
                       DisplayRefreshReason::settingChange &&
                   generated.followUpStartedAt() == 21,
               "generated noise cannot alter an existing observed follow-up");
    test.check(generated.succeeded(22) ==
                       DisplayRefreshAction::attemptNow &&
                   generated.startedAt() == 21 &&
                   generated.deadlineAt() == 2021 &&
                   generated.beginAttempt(22) ==
                       DisplayRefreshAction::attemptNow &&
                   generated.succeeded(23) == DisplayRefreshAction::none &&
                   !generated.active(),
               "observed event after generated noise completes without a loop");

    DisplayRefreshRetry seam;
    DisplayRefreshAction action =
        seam.request(DisplayRefreshReason::displayChange, 1000);
    int enumerations = 0;
    while (action == DisplayRefreshAction::attemptNow)
    {
        test.check(seam.beginAttempt(1000 + enumerations * 10) ==
                       DisplayRefreshAction::attemptNow,
                   "synthetic seam begins its queued full enumeration");
        ++enumerations;
        if (enumerations == 1)
        {
            test.check(seam.request(DisplayRefreshReason::settingChange,
                                    1001) == DisplayRefreshAction::none,
                       "synthetic second topology event arrives in-flight");
        }
        action = seam.succeeded(1000 + enumerations * 10);
    }
    test.check(enumerations == 2 && !seam.active(),
               "synthetic seam executes exactly two complete refresh callbacks");
}

void TestFollowUpDeadlineOwnership(TestContext &test)
{
    DisplayRefreshRetry retry;
    test.check(retry.request(DisplayRefreshReason::displayChange, 1000) ==
                       DisplayRefreshAction::attemptNow &&
                   retry.beginAttempt(1000) ==
                       DisplayRefreshAction::attemptNow &&
                   retry.request(DisplayRefreshReason::dpiChange, 1000) ==
                       DisplayRefreshAction::none,
               "follow-up can arrive at the same time as A");
    test.check(retry.succeeded(2999) == DisplayRefreshAction::attemptNow &&
                   retry.startedAt() == 1000 && retry.deadlineAt() == 3000 &&
                   retry.attempts() == 0 && retry.retryDelay(2999) == 1,
               "late A success leaves only B's original one millisecond");
    test.check(retry.beginAttempt(3000) ==
                       DisplayRefreshAction::terminalExit,
               "queued follow-up is terminal at its arrival-anchored deadline");

    DisplayRefreshRetry promotionExpired;
    test.check(promotionExpired.request(
                   DisplayRefreshReason::displayChange, 1000) ==
                       DisplayRefreshAction::attemptNow &&
                   promotionExpired.beginAttempt(1000) ==
                       DisplayRefreshAction::attemptNow &&
                   promotionExpired.request(
                       DisplayRefreshReason::settingChange, 0) ==
                       DisplayRefreshAction::none &&
                   promotionExpired.succeeded(2000) ==
                       DisplayRefreshAction::terminalExit &&
                   promotionExpired.active() &&
                   !promotionExpired.messageQueued() &&
                   !promotionExpired.inFlight() &&
                   promotionExpired.attempts() == 0 &&
                   promotionExpired.startedAt() == 0 &&
                   promotionExpired.deadlineAt() == 2000 &&
                   promotionExpired.reasons() ==
                       DisplayRefreshReason::settingChange,
               "expired follow-up promotes to a preserved terminal state without posting");

    DisplayRefreshRetry promotionOverdue;
    test.check(promotionOverdue.request(
                   DisplayRefreshReason::displayChange, 1000) ==
                       DisplayRefreshAction::attemptNow &&
                   promotionOverdue.beginAttempt(1000) ==
                       DisplayRefreshAction::attemptNow &&
                   promotionOverdue.request(
                       DisplayRefreshReason::dpiChange, 100) ==
                       DisplayRefreshAction::none &&
                   promotionOverdue.succeeded(2101) ==
                       DisplayRefreshAction::terminalExit &&
                   promotionOverdue.active() &&
                   !promotionOverdue.messageQueued() &&
                   promotionOverdue.startedAt() == 100 &&
                   promotionOverdue.deadlineAt() == 2100 &&
                   promotionOverdue.attempts() == 0 &&
                   promotionOverdue.reasons() ==
                       DisplayRefreshReason::dpiChange,
               "promotion beyond the follow-up deadline is terminal without a post");

    DisplayRefreshRetry aExpired;
    test.check(aExpired.request(DisplayRefreshReason::displayChange, 1000) ==
                       DisplayRefreshAction::attemptNow &&
                   aExpired.beginAttempt(2999) ==
                       DisplayRefreshAction::attemptNow &&
                   aExpired.request(DisplayRefreshReason::settingChange, 1100) ==
                       DisplayRefreshAction::none &&
                   aExpired.succeeded(3000) ==
                       DisplayRefreshAction::terminalExit &&
                   aExpired.inFlight() && aExpired.attempts() == 1 &&
                   aExpired.startedAt() == 1000 &&
                   aExpired.deadlineAt() == 3000 &&
                   aExpired.messageQueued() == false &&
                   static_cast<unsigned int>(aExpired.reasons()) == 5u &&
                   aExpired.followUpReasons() ==
                       DisplayRefreshReason::settingChange &&
                   aExpired.followUpStartedAt() == 1100,
               "A's own deadline terminates without promoting B around it");
}

void TestChainedFollowUpGenerations(TestContext &test)
{
    DisplayRefreshRetry retry;
    test.check(retry.request(DisplayRefreshReason::displayChange, 0) ==
                       DisplayRefreshAction::attemptNow &&
                   retry.beginAttempt(0) == DisplayRefreshAction::attemptNow &&
                   retry.request(DisplayRefreshReason::dpiChange, 100) ==
                       DisplayRefreshAction::none &&
                   retry.succeeded(200) == DisplayRefreshAction::attemptNow &&
                   retry.startedAt() == 100 && retry.deadlineAt() == 2100,
               "A promotes exactly one B generation");
    test.check(retry.beginAttempt(200) ==
                       DisplayRefreshAction::attemptNow &&
                   retry.request(DisplayRefreshReason::settingChange, 250) ==
                       DisplayRefreshAction::none &&
                   retry.followUpStartedAt() == 250 &&
                   retry.succeeded(300) == DisplayRefreshAction::attemptNow &&
                   retry.startedAt() == 250 && retry.deadlineAt() == 2250 &&
                   retry.reasons() == DisplayRefreshReason::settingChange,
               "real D during B becomes one next-generation follow-up");
    test.check(retry.beginAttempt(300) ==
                       DisplayRefreshAction::attemptNow &&
                   retry.succeeded(310) == DisplayRefreshAction::none &&
                   !retry.active() && !retry.messageQueued() &&
                   !retry.timerArmed() && !retry.inFlight() &&
                   !retry.followUpPending() && retry.attempts() == 0 &&
                   retry.startedAt() == 0 && retry.deadlineAt() == 0 &&
                   retry.reasons() == DisplayRefreshReason::none &&
                   retry.followUpReasons() == DisplayRefreshReason::none &&
                   retry.followUpStartedAt() == 0,
               "D success clears the chain without an infinite loop");
}

void TestCompletionActionRouter(TestContext &test)
{
    struct Counts
    {
        int posts = 0;
        int failures = 0;
    };
    const auto route = [](DisplayRefreshAction action) {
        Counts counts;
        switch (RouteDisplayRefreshCompletion(action))
        {
        case DisplayRefreshCompletionRoute::complete:
            break;
        case DisplayRefreshCompletionRoute::postFollowUp:
            ++counts.posts;
            break;
        case DisplayRefreshCompletionRoute::failTerminal:
        case DisplayRefreshCompletionRoute::failContract:
            ++counts.failures;
            break;
        }
        return counts;
    };

    const Counts complete = route(DisplayRefreshAction::none);
    test.check(complete.posts == 0 && complete.failures == 0,
               "none completes without a post or failure");
    const Counts followUp = route(DisplayRefreshAction::attemptNow);
    test.check(followUp.posts == 1 && followUp.failures == 0,
               "attemptNow posts exactly one follow-up");
    const Counts terminal = route(DisplayRefreshAction::terminalExit);
    test.check(terminal.posts == 0 && terminal.failures == 1,
               "terminalExit fails without posting");
    const Counts contract = route(DisplayRefreshAction::scheduleRetry);
    test.check(contract.posts == 0 && contract.failures == 1,
               "scheduleRetry is treated as a success-path contract failure");

    DisplayRefreshRetry expired;
    test.check(expired.request(DisplayRefreshReason::displayChange, 1000) ==
                       DisplayRefreshAction::attemptNow &&
                   expired.beginAttempt(1000) ==
                       DisplayRefreshAction::attemptNow &&
                   expired.request(DisplayRefreshReason::dpiChange, 0) ==
                       DisplayRefreshAction::none,
               "router seam prepares a follow-up that expires at promotion");
    const DisplayRefreshAction expiredAction = expired.succeeded(2000);
    const Counts expiredRoute = route(expiredAction);
    test.check(expiredAction == DisplayRefreshAction::terminalExit &&
                   expiredRoute.posts == 0 && expiredRoute.failures == 1,
               "an actual expired promotion routes to fail once and never post");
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
    TestInFlightFollowUpPromotion(test);
    TestSucceededStateGuards(test);
    TestMultipleInFlightRequestsMergeOnce(test);
    TestFailurePreservesFollowUp(test);
    TestGeneratedMessagesAndExecutionSeam(test);
    TestFollowUpDeadlineOwnership(test);
    TestChainedFollowUpGenerations(test);
    TestCompletionActionRouter(test);
    TestPersistentFailureTerminates(test);
    TestTaskbarSceneReadiness(test);
    return test.finish();
}
