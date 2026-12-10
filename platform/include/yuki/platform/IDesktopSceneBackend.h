#pragma once

#include "yuki/scene/SceneTypes.h"
#include "yuki/scene/WindowScene.h"

#include <cstddef>
#include <cstdint>

namespace yuki::platform
{

struct CapturedDesktopScene
{
    DesktopSnapshot     desktop{};
    WindowSceneSnapshot windowScene{};
    bool                topologyRefreshInFlight = false;
};

// Thin cross-platform contract for display topology, window top-edge / taskbar
// observation, and cursor sampling. Platforms without global window geometry
// access (such as unprivileged Wayland compositors) emit DisplaySceneMode::groundFallback.
class IDesktopSceneBackend
{
  public:
    virtual ~IDesktopSceneBackend() = default;

    [[nodiscard]] virtual bool refreshTopology(bool initial) = 0;

    [[nodiscard]] virtual CapturedDesktopScene captureScene(
        std::int64_t timestampNanoseconds) = 0;

    [[nodiscard]] virtual const WindowSceneSnapshot &
    windowSceneSnapshot() const noexcept = 0;

    [[nodiscard]] virtual std::size_t displayCount() const noexcept = 0;
};

}  // namespace yuki::platform
