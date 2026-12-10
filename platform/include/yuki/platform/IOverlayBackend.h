#pragma once

#include "yuki/runtime/AppRuntime.h"
#include "yuki/scene/WindowScene.h"

namespace yuki::platform
{

// Thin cross-platform contract for per-display transparent click-through
// overlay surfaces (DirectComposition on Windows, borderless NSWindow + Metal
// or CoreGraphics on macOS, X11 XComposite/XShape or Wayland wlr-layer-shell on Linux).
class IOverlayBackend
{
  public:
    virtual ~IOverlayBackend() = default;

    [[nodiscard]] virtual bool areAllFullscreenOverlaysCleared(
        const WindowSceneSnapshot &windowScene,
        bool                       pauseOnFullscreen) const noexcept = 0;

    [[nodiscard]] virtual bool renderAll(
        const AppRuntime          &runtime,
        const WindowSceneSnapshot &windowScene,
        bool                       showDebugOverlay) = 0;

    virtual void discardDeviceResources() noexcept = 0;
    virtual void destroyAll() noexcept             = 0;
};

}  // namespace yuki::platform
