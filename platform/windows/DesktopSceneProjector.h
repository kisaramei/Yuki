#pragma once

#include "DisplayRegistry.h"
#include "WindowSceneProvider.h"
#include "yuki/scene/SceneTypes.h"
#include "yuki/scene/WindowScene.h"

#include <windows.h>

#include <cstdint>
#include <span>
#include <vector>

namespace yuki::windows
{
// A currently trusted system surface, such as a visible taskbar. The caller
// owns readiness/fallback policy and supplies only observations that may be
// published in this scene epoch. stableKey must be non-zero and stable for the
// lifetime of the logical system surface on one display.
struct SystemSceneObstacle
{
    std::uint64_t stableKey = 0;
    DisplayId     displayId;
    RECT          desktopRect = {};
    bool          canCarrySnow = true;
    bool          explicitlyVisibleAboveFullscreen = false;
};

struct DisplayTaskbarSceneState
{
    DisplayId id;
    TaskbarSnapshotHealth health = TaskbarSnapshotHealth::ready;
};

// The only native-pixel -> core-scene boundary. Projection is performed per
// display so core never observes a desktop origin, pixel rectangle or DPI
// scale. The returned ownerTopRange01 preserves one logical owner edge across
// mixed-DPI fragments.
[[nodiscard]] std::vector<DisplaySceneInput> BuildDisplaySceneInputs(
    const DisplayRegistry &displays,
    std::span<const DisplayTaskbarSceneState> taskbarStates = {});
[[nodiscard]] std::vector<WindowSceneInput> ProjectNativeWindowScene(
    const DisplayRegistry &displays,
    std::span<const NativeWindowSceneInput> nativeWindows);
[[nodiscard]] WindowSceneSnapshot BuildWindowSceneSnapshot(
    const DisplayRegistry &displays,
    const WindowSceneCapture &capture,
    std::span<const DisplayTaskbarSceneState> taskbarStates = {});

// Carrier ID domains are deliberately centralized here. A window with several
// visible top spans has one persistent top-edge identity, while system and
// ground surfaces cannot alias that identity namespace.
[[nodiscard]] CarrierId MakeWindowTopCarrierId(WindowId  windowId,
                                                DisplayId displayId) noexcept;
[[nodiscard]] CarrierId MakeSystemCarrierId(DisplayId     displayId,
                                             std::uint64_t stableKey) noexcept;
[[nodiscard]] CarrierId MakeScreenGroundCarrierId(
    DisplayId displayId) noexcept;

// Converts the immutable window scene plus independently verified system
// observations into the display-local DesktopSnapshot / CarrierSurface contract.
class DesktopSceneProjector
{
  public:
    DesktopSnapshot BuildSnapshot(
        const DisplayRegistry             &displays,
        const WindowSceneSnapshot         &windowScene,
        std::span<const SystemSceneObstacle> systemObstacles,
        POINT                              pointerPosition,
        bool                               pointerValid,
        std::int64_t                       timestampNanoseconds);

  private:
    std::uint64_t revision_ = 0;
};
}  // namespace yuki::windows
