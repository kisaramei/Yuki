#pragma once

#include "yuki/config/AppSettings.h"
#include "yuki/dreamy/DreamySnowEngine.h"
#include "yuki/runtime/SuspendPolicy.h"
#include "yuki/scene/SceneTracker.h"
#include "yuki/scene/WindowScene.h"
#include "yuki/simulation/FixedStepScheduler.h"

#include <cstdint>

namespace yuki
{

struct RuntimeTickInput
{
    std::int64_t frameTimestampNanoseconds = 0;
    bool         sessionLocked             = false;
    bool         displayPoweredOff         = false;
    bool         allSuppressedCleared      = true;
    bool         topologyRefreshInFlight   = false;
};

struct RuntimeTickOutcome
{
    std::uint32_t stepsExecuted       = 0;
    bool          simulationSuspended = false;
    bool          idleCadence         = false;
};

class AppRuntime
{
  public:
    static constexpr std::uint32_t kActiveFrameIntervalMs = 16U;
    static constexpr std::uint32_t kIdleFrameIntervalMs   = 500U;

    AppRuntime() = default;

    void initialize(std::uint32_t          seed,
                    const AppSettings     &initialSettings,
                    const DesktopSnapshot &initialSnapshot);

    void resetFrameClock() noexcept;
    void resetSceneTracker() noexcept;

    [[nodiscard]] const AppSettings &liveSettings() const noexcept
    {
        return liveSettings_;
    }
    [[nodiscard]] AppSettings &mutableLiveSettings() noexcept
    {
        return liveSettings_;
    }
    [[nodiscard]] const AppSettings &savedBaseline() const noexcept
    {
        return savedBaseline_;
    }
    [[nodiscard]] bool hasUnsavedChanges() const noexcept
    {
        return !(liveSettings_ == savedBaseline_);
    }

    void setLiveSettings(const AppSettings &settings);
    void applyLiveSettings();

    void beginEditSession() noexcept;
    void commitEditSession();
    void rollbackEditSession();

    void clearAccumulatedSnow();
    void reconcileTopology(const DesktopSnapshot &snapshot);

    void setDetectedLightBackdrop(bool isLight) noexcept
    {
        detectedLightBackdrop_ = isLight;
    }
    [[nodiscard]] bool detectedLightBackdrop() const noexcept
    {
        return detectedLightBackdrop_;
    }

    [[nodiscard]] RuntimeSuspendInputs makeSuspendInputs(
        bool sessionLocked,
        bool displayPoweredOff,
        bool allSuppressedCleared) const noexcept;

    [[nodiscard]] bool shouldIdleCadence(
        const WindowSceneSnapshot &windowScene,
        bool                       sessionLocked,
        bool                       displayPoweredOff,
        bool                       allSuppressedCleared) const noexcept;

    [[nodiscard]] std::uint32_t recommendedFrameIntervalMs(
        const WindowSceneSnapshot &windowScene,
        bool                       sessionLocked,
        bool                       displayPoweredOff,
        bool                       allSuppressedCleared) const noexcept;

    RuntimeTickOutcome tickFrame(const RuntimeTickInput    &input,
                                 const DesktopSnapshot     &snapshot,
                                 const WindowSceneSnapshot &windowScene);

    void buildRenderFrame(DisplayId          displayId,
                          DreamyRenderFrame &outFrame,
                          bool               showDebugOverlay = false) const;

    [[nodiscard]] const TrackedScene &trackedScene() const noexcept
    {
        return trackedScene_;
    }
    [[nodiscard]] DreamyEngineStats stats() const noexcept
    {
        return engine_.stats();
    }

  private:
    DreamySnowEngine   engine_;
    SceneTracker       sceneTracker_;
    FixedStepScheduler scheduler_;
    TrackedScene       trackedScene_{};
    AppSettings        liveSettings_{};
    AppSettings        savedBaseline_{};
    std::int64_t       previousFrameTimestampNs_ = 0;
    bool               hasPreviousFrameTime_     = false;
    bool               detectedLightBackdrop_    = false;
};

}  // namespace yuki
