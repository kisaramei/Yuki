#pragma once

#include "yuki/dreamy/DreamySnowConfig.h"

#include <string>
#include <string_view>

namespace yuki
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

[[nodiscard]] const char *dreamyPaletteToId(DreamyPalette palette) noexcept;
[[nodiscard]] DreamyPalette dreamyPaletteFromId(std::string_view id) noexcept;

[[nodiscard]] const char *dreamyBackdropModeToId(DreamyBackdropMode mode) noexcept;
[[nodiscard]] DreamyBackdropMode dreamyBackdropModeFromId(std::string_view id) noexcept;

[[nodiscard]] AppSettings normalizeAppSettings(AppSettings settings) noexcept;

[[nodiscard]] AppSettings parseAppSettingsJson(std::string_view jsonText) noexcept;
[[nodiscard]] std::string serializeAppSettingsJson(const AppSettings &settings);

}  // namespace yuki
