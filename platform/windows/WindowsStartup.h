#pragma once

#include "yuki/config/AppSettings.h"

#include <filesystem>
#include <string>

namespace yuki::windows
{

using AppSettings = yuki::AppSettings;

[[nodiscard]] std::filesystem::path DefaultSettingsFilePath();
[[nodiscard]] yuki::AppSettings LoadAppSettings(const std::filesystem::path &path);
[[nodiscard]] bool SaveAppSettings(const std::filesystem::path &path,
                                   const yuki::AppSettings     &settings);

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
