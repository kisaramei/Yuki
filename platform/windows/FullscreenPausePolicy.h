#pragma once

#include "yuki/scene/WindowScene.h"

namespace yuki::windows
{

struct RuntimeSuspendInputs
{
    bool userPaused               = false;
    bool pauseOnFullscreenEnabled = true;
    bool sessionLocked            = false;
    bool displayPoweredOff        = false;
    bool allSuppressedCleared     = true;
};

[[nodiscard]] inline bool IsDisplayFullscreenSuppressed(
    DisplayId                  displayId,
    const WindowSceneSnapshot &snapshot,
    bool                       pauseOnFullscreenEnabled) noexcept
{
    if (!pauseOnFullscreenEnabled)
        return false;

    for (const DisplayWindowScene &display : snapshot.displays)
    {
        if (display.id == displayId)
            return display.mode == DisplaySceneMode::fullscreenGround;
    }
    return false;
}

[[nodiscard]] inline bool AreAllDisplaysFullscreenSuppressed(
    const WindowSceneSnapshot &snapshot,
    bool                       pauseOnFullscreenEnabled) noexcept
{
    if (!pauseOnFullscreenEnabled || snapshot.displays.empty())
        return false;

    for (const DisplayWindowScene &display : snapshot.displays)
    {
        if (display.mode != DisplaySceneMode::fullscreenGround)
            return false;
    }
    return true;
}

[[nodiscard]] inline bool ShouldSuspendSnowSimulation(
    const WindowSceneSnapshot  &snapshot,
    const RuntimeSuspendInputs &inputs) noexcept
{
    if (inputs.userPaused || inputs.sessionLocked || inputs.displayPoweredOff)
        return true;

    return AreAllDisplaysFullscreenSuppressed(
        snapshot, inputs.pauseOnFullscreenEnabled);
}

[[nodiscard]] inline bool ShouldIdleMainLoopCadence(
    const WindowSceneSnapshot  &snapshot,
    const RuntimeSuspendInputs &inputs) noexcept
{
    if (inputs.userPaused || inputs.sessionLocked || inputs.displayPoweredOff)
        return true;

    return AreAllDisplaysFullscreenSuppressed(
               snapshot, inputs.pauseOnFullscreenEnabled) &&
           inputs.allSuppressedCleared;
}

}  // namespace yuki::windows
