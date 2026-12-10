#pragma once

#include "yuki/config/AppSettings.h"
#include "yuki/update/ReleaseUpdatePolicy.h"

#include <string_view>

namespace yuki::platform
{

// Thin cross-platform contract for persistent user configuration, login
// auto-start registration, session/display power state, HTTPS transport, and
// external browser handoff.
class ISystemServices
{
  public:
    virtual ~ISystemServices() = default;

    [[nodiscard]] virtual AppSettings loadSettings() const                    = 0;
    [[nodiscard]] virtual bool        saveSettings(const AppSettings &cfg)    = 0;

    [[nodiscard]] virtual bool isAutoStartEnabled() const                     = 0;
    [[nodiscard]] virtual bool setAutoStartEnabled(bool enable)               = 0;
    [[nodiscard]] virtual bool syncAutoStartIfPresent()                       = 0;

    [[nodiscard]] virtual bool isSessionLocked() const noexcept               = 0;
    [[nodiscard]] virtual bool isDisplayPoweredOff() const noexcept           = 0;

    [[nodiscard]] virtual HttpFetchResponse fetchHttpsJson(
        const char *hostUtf8,
        const char *pathUtf8) const                                           = 0;

    virtual bool openExternalUrl(std::string_view urlUtf8) const              = 0;
};

}  // namespace yuki::platform
