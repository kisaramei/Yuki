#pragma once

#include "yuki/update/ReleaseUpdatePolicy.h"

#include <string_view>

namespace yuki::platform
{

// Thin cross-platform contract for system tray / status-bar integration and the
// interactive theme console window.
class IConsoleShell
{
  public:
    virtual ~IConsoleShell() = default;

    virtual bool openOrFocusConsole()                                   = 0;
    virtual void syncExternalState() noexcept                           = 0;
    virtual void closeConsoleWithoutRollback() noexcept                 = 0;
    virtual void updateTrayStatus(bool paused) noexcept                 = 0;

    virtual void notifyUpdateChecking()                                 = 0;
    virtual void notifyUpdateResult(bool             hasUpdate,
                                    std::string_view latestTagUtf8,
                                    std::string_view speechLineUtf8)    = 0;
};

}  // namespace yuki::platform
