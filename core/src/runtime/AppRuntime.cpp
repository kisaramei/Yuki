#include "yuki/runtime/AppRuntime.h"

#include <chrono>

namespace yuki
{

void AppRuntime::initialize(std::uint32_t          seed,
                            const AppSettings     &initialSettings,
                            const DesktopSnapshot &initialSnapshot)
{
    liveSettings_  = normalizeAppSettings(initialSettings);
    savedBaseline_ = liveSettings_;

    sceneTracker_.reset();
    trackedScene_ = sceneTracker_.reconcile(initialSnapshot);

    engine_.setSeed(seed);
    engine_.setConfig(liveSettings_.snow);
    engine_.reset(trackedScene_);

    scheduler_.reset();
    previousFrameTimestampNs_ = initialSnapshot.timestampNanoseconds;
    hasPreviousFrameTime_     = initialSnapshot.timestampNanoseconds != 0;
}

void AppRuntime::resetFrameClock() noexcept
{
    hasPreviousFrameTime_     = false;
    previousFrameTimestampNs_ = 0;
    scheduler_.reset();
}

void AppRuntime::resetSceneTracker() noexcept
{
    sceneTracker_.reset();
    trackedScene_.pointer = {};
}

void AppRuntime::setLiveSettings(const AppSettings &settings)
{
    liveSettings_ = normalizeAppSettings(settings);
    applyLiveSettings();
}

void AppRuntime::applyLiveSettings()
{
    liveSettings_ = normalizeAppSettings(liveSettings_);
    engine_.setConfig(liveSettings_.snow);
    if (!liveSettings_.snow.pointerInteractionEnabled)
        sceneTracker_.consumePointerMovement();
}

void AppRuntime::beginEditSession() noexcept
{
    savedBaseline_ = liveSettings_;
}

void AppRuntime::commitEditSession()
{
    applyLiveSettings();
    savedBaseline_ = liveSettings_;
}

void AppRuntime::rollbackEditSession()
{
    liveSettings_ = savedBaseline_;
    applyLiveSettings();
    resetFrameClock();
}

void AppRuntime::clearAccumulatedSnow()
{
    engine_.clearAccumulatedSnow();
}

void AppRuntime::reconcileTopology(const DesktopSnapshot &snapshot)
{
    trackedScene_ = sceneTracker_.reconcile(snapshot);
    engine_.reconcileDisplayTopology(trackedScene_);
}

RuntimeSuspendInputs AppRuntime::makeSuspendInputs(
    bool sessionLocked,
    bool displayPoweredOff,
    bool allSuppressedCleared) const noexcept
{
    RuntimeSuspendInputs inputs{};
    inputs.userPaused               = liveSettings_.paused;
    inputs.pauseOnFullscreenEnabled = liveSettings_.pauseOnFullscreen;
    inputs.sessionLocked            = sessionLocked;
    inputs.displayPoweredOff        = displayPoweredOff;
    inputs.allSuppressedCleared     = allSuppressedCleared;
    return inputs;
}

bool AppRuntime::shouldIdleCadence(const WindowSceneSnapshot &windowScene,
                                   bool                       sessionLocked,
                                   bool                       displayPoweredOff,
                                   bool allSuppressedCleared) const noexcept
{
    return shouldIdleMainLoopCadence(
        windowScene,
        makeSuspendInputs(sessionLocked, displayPoweredOff, allSuppressedCleared));
}

std::uint32_t AppRuntime::recommendedFrameIntervalMs(
    const WindowSceneSnapshot &windowScene,
    bool                       sessionLocked,
    bool                       displayPoweredOff,
    bool                       allSuppressedCleared) const noexcept
{
    return shouldIdleCadence(
               windowScene, sessionLocked, displayPoweredOff, allSuppressedCleared)
               ? kIdleFrameIntervalMs
               : kActiveFrameIntervalMs;
}

RuntimeTickOutcome AppRuntime::tickFrame(
    const RuntimeTickInput    &input,
    const DesktopSnapshot     &snapshot,
    const WindowSceneSnapshot &windowScene)
{
    RuntimeTickOutcome outcome{};
    const RuntimeSuspendInputs suspendInputs = makeSuspendInputs(
        input.sessionLocked, input.displayPoweredOff, input.allSuppressedCleared);

    if (liveSettings_.paused || input.sessionLocked || input.displayPoweredOff)
    {
        resetFrameClock();
        outcome.simulationSuspended = true;
        outcome.idleCadence         = true;
        return outcome;
    }

    if (!input.topologyRefreshInFlight &&
        shouldIdleMainLoopCadence(windowScene, suspendInputs))
    {
        resetFrameClock();
        outcome.simulationSuspended = true;
        outcome.idleCadence         = true;
        return outcome;
    }

    trackedScene_ = sceneTracker_.reconcile(snapshot);
    if (!liveSettings_.snow.pointerInteractionEnabled)
    {
        sceneTracker_.consumePointerMovement();
        trackedScene_.pointer.moving            = false;
        trackedScene_.pointer.velocityPerSecond = {};
    }

    std::chrono::nanoseconds elapsed{};
    if (hasPreviousFrameTime_ &&
        input.frameTimestampNanoseconds > previousFrameTimestampNs_)
    {
        elapsed = std::chrono::nanoseconds(input.frameTimestampNanoseconds -
                                           previousFrameTimestampNs_);
    }
    previousFrameTimestampNs_ = input.frameTimestampNanoseconds;
    hasPreviousFrameTime_     = true;

    const FixedStepPlan plan = scheduler_.consume(elapsed);
    if (shouldSuspendSnowSimulation(windowScene, suspendInputs))
    {
        resetFrameClock();
        outcome.simulationSuspended = true;
    }
    else if (!input.topologyRefreshInFlight)
    {
        for (std::uint32_t step = 0; step < plan.steps; ++step)
            engine_.step(trackedScene_);
        outcome.stepsExecuted = plan.steps;
    }

    if (plan.steps > 0U)
        sceneTracker_.consumePointerMovement();

    return outcome;
}

void AppRuntime::buildRenderFrame(DisplayId          displayId,
                                  DreamyRenderFrame &outFrame,
                                  bool               showDebugOverlay) const
{
    engine_.buildRenderFrame(displayId, outFrame);
    outFrame.useLightBackdropContrast = resolveLightBackdrop(
        liveSettings_.snow.backdropMode, detectedLightBackdrop_);
    outFrame.showDisplayDebugOverlay = showDebugOverlay;
}

}  // namespace yuki
