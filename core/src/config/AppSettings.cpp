#include "yuki/config/AppSettings.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace yuki
{
namespace
{
[[nodiscard]] std::size_t findJsonKey(std::string_view json,
                                      std::string_view key) noexcept
{
    std::string quoted = "\"";
    quoted.append(key);
    quoted.push_back('"');
    const std::size_t pos = json.find(quoted);
    if (pos == std::string_view::npos)
        return std::string_view::npos;
    const std::size_t colon = json.find(':', pos + quoted.size());
    if (colon == std::string_view::npos)
        return std::string_view::npos;
    return json.find_first_not_of(" \t\r\n", colon + 1U);
}

void readJsonFloat(std::string_view json,
                   std::string_view key,
                   float           &target) noexcept
{
    const std::size_t vPos = findJsonKey(json, key);
    if (vPos == std::string_view::npos)
        return;
    const std::string sub(json.substr(vPos, 48U));
    char             *endPtr = nullptr;
    const float       val    = std::strtof(sub.c_str(), &endPtr);
    if (endPtr != sub.c_str() && std::isfinite(val))
        target = val;
}

void readJsonBool(std::string_view json,
                  std::string_view key,
                  bool            &target) noexcept
{
    const std::size_t vPos = findJsonKey(json, key);
    if (vPos == std::string_view::npos)
        return;
    const std::string_view rest = json.substr(vPos);
    if (rest.starts_with("true"))
        target = true;
    else if (rest.starts_with("false"))
        target = false;
}

void readJsonString(std::string_view json,
                    std::string_view key,
                    std::string     &target)
{
    const std::size_t vPos = findJsonKey(json, key);
    if (vPos == std::string_view::npos || json[vPos] != '"')
        return;
    const std::size_t closeQuote = json.find('"', vPos + 1U);
    if (closeQuote == std::string_view::npos)
        return;
    target.assign(json.substr(vPos + 1U, closeQuote - vPos - 1U));
}
}  // namespace

const char *dreamyPaletteToId(DreamyPalette palette) noexcept
{
    switch (palette)
    {
    case DreamyPalette::sakuraBlossom:
        return "sakura_blossom";
    case DreamyPalette::twilightSnowscape:
    default:
        return "twilight_snowscape";
    }
}

DreamyPalette dreamyPaletteFromId(std::string_view id) noexcept
{
    if (id == "sakura_blossom" || id == "pure_ice")
        return DreamyPalette::sakuraBlossom;
    return DreamyPalette::twilightSnowscape;
}

const char *dreamyBackdropModeToId(DreamyBackdropMode mode) noexcept
{
    switch (mode)
    {
    case DreamyBackdropMode::darkBackdrop:
        return "dark";
    case DreamyBackdropMode::lightBackdrop:
        return "light";
    case DreamyBackdropMode::autoDetect:
    default:
        return "auto";
    }
}

DreamyBackdropMode dreamyBackdropModeFromId(std::string_view id) noexcept
{
    if (id == "dark")
        return DreamyBackdropMode::darkBackdrop;
    if (id == "light")
        return DreamyBackdropMode::lightBackdrop;
    return DreamyBackdropMode::autoDetect;
}

AppSettings normalizeAppSettings(AppSettings settings) noexcept
{
    settings.snow = normalizeDreamySnowConfig(settings.snow);
    return settings;
}

AppSettings parseAppSettingsJson(std::string_view jsonText) noexcept
{
    AppSettings settings{};
    if (jsonText.empty())
        return settings;

    float schemaVersion = 1.0f;
    readJsonFloat(jsonText, "version", schemaVersion);
    std::string backdropModeStr;
    if (schemaVersion >= 2.0f)
    {
        std::string paletteStr;
        readJsonString(jsonText, "palette", paletteStr);
        if (!paletteStr.empty())
            settings.snow.palette = dreamyPaletteFromId(paletteStr);
    }

    readJsonString(jsonText, "backdropMode", backdropModeStr);
    if (!backdropModeStr.empty())
        settings.snow.backdropMode = dreamyBackdropModeFromId(backdropModeStr);

    float crystalCountF = static_cast<float>(settings.snow.crystalCount);
    readJsonFloat(jsonText, "crystalCount", crystalCountF);
    if (std::isfinite(crystalCountF) && crystalCountF >= 0.0f)
    {
        settings.snow.crystalCount =
            static_cast<std::uint32_t>(std::lround(crystalCountF));
    }

    readJsonFloat(jsonText, "densityScale", settings.snow.densityScale);
    readJsonFloat(jsonText, "fallSpeedScale", settings.snow.fallSpeedScale);
    readJsonFloat(jsonText, "windStrength", settings.snow.windStrength);
    if (schemaVersion < 3.0f &&
        std::fabs(settings.snow.windStrength - 0.15f) < 0.06f)
    {
        settings.snow.windStrength = 0.0f;
    }
    readJsonFloat(jsonText, "maxPileHeightDip", settings.snow.maxPileHeightDip);
    readJsonBool(
        jsonText, "accumulationEnabled", settings.snow.accumulationEnabled);
    readJsonBool(jsonText, "bottomMeltEnabled", settings.snow.bottomMeltEnabled);
    readJsonBool(jsonText,
                 "snowInFrontOfWindows",
                 settings.snow.snowInFrontOfWindows);
    readJsonBool(jsonText,
                 "pointerInteractionEnabled",
                 settings.snow.pointerInteractionEnabled);
    readJsonBool(jsonText, "paused", settings.paused);
    readJsonBool(jsonText, "pauseOnFullscreen", settings.pauseOnFullscreen);
    readJsonBool(jsonText, "lightTheme", settings.lightTheme);

    return normalizeAppSettings(settings);
}

std::string serializeAppSettingsJson(const AppSettings &settings)
{
    const DreamySnowConfig s = normalizeDreamySnowConfig(settings.snow);
    char                   numberBuf[640]{};
    const int              written = std::snprintf(
        numberBuf,
        sizeof(numberBuf),
        "{\n"
        "  \"version\": 3,\n"
        "  \"palette\": \"%s\",\n"
        "  \"backdropMode\": \"%s\",\n"
        "  \"densityScale\": %.2f,\n"
        "  \"fallSpeedScale\": %.2f,\n"
        "  \"windStrength\": %.2f,\n"
        "  \"maxPileHeightDip\": %.1f,\n"
        "  \"crystalCount\": %u,\n"
        "  \"accumulationEnabled\": %s,\n"
        "  \"bottomMeltEnabled\": %s,\n"
        "  \"snowInFrontOfWindows\": %s,\n"
        "  \"pointerInteractionEnabled\": %s,\n"
        "  \"pauseOnFullscreen\": %s,\n"
        "  \"lightTheme\": %s,\n"
        "  \"paused\": %s\n"
        "}\n",
        dreamyPaletteToId(s.palette),
        dreamyBackdropModeToId(s.backdropMode),
        static_cast<double>(s.densityScale),
        static_cast<double>(s.fallSpeedScale),
        static_cast<double>(s.windStrength),
        static_cast<double>(s.maxPileHeightDip),
        s.crystalCount,
        s.accumulationEnabled ? "true" : "false",
        s.bottomMeltEnabled ? "true" : "false",
        s.snowInFrontOfWindows ? "true" : "false",
        s.pointerInteractionEnabled ? "true" : "false",
        settings.pauseOnFullscreen ? "true" : "false",
        settings.lightTheme ? "true" : "false",
        settings.paused ? "true" : "false");
    if (written <= 0)
        return "{}";
    return std::string(numberBuf, static_cast<std::size_t>(written));
}

}  // namespace yuki
