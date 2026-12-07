#pragma once

#include "yuki/dreamy/DreamySnowConfig.h"

#include <filesystem>
#include <string>

namespace yuki::windows
{

struct AppSettings
{
    DreamySnowConfig snow{};
    bool             paused            = false;
    bool             pauseOnFullscreen = true;
    bool             lightTheme        = false;

    friend constexpr bool operator==(const AppSettings &,
                                     const AppSettings &) = default;
};

[[nodiscard]] std::filesystem::path DefaultSettingsFilePath();
[[nodiscard]] AppSettings LoadAppSettings(const std::filesystem::path &path);
[[nodiscard]] bool SaveAppSettings(const std::filesystem::path &path,
                                   const AppSettings           &settings);

// Zero-registry startup auto-launch via user Startup folder .lnk shortcut.
[[nodiscard]] std::filesystem::path CurrentExecutablePath();
[[nodiscard]] std::filesystem::path DefaultStartupShortcutPath();
[[nodiscard]] bool QueryShortcutTarget(const std::filesystem::path &shortcutPath,
                                       std::filesystem::path       &outTargetPath,
                                       std::wstring                *outArguments = nullptr);
[[nodiscard]] bool WriteShortcutTarget(const std::filesystem::path &shortcutPath,
                                       const std::filesystem::path &targetExePath,
                                       const wchar_t               *arguments   = L"--silent",
                                       const wchar_t               *description = L"Yuki 桌面梦幻飘雪");
[[nodiscard]] bool RemoveShortcutFile(const std::filesystem::path &shortcutPath);

[[nodiscard]] bool IsStartupShortcutEnabled();
[[nodiscard]] bool SetStartupShortcutEnabled(bool enable);
[[nodiscard]] bool SyncStartupShortcutIfPresent();

}  // namespace yuki::windows
