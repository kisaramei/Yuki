#pragma once

#include "yuki/config/AppSettings.h"

#include <cstdint>
#include <string>

namespace yuki
{

enum class ConsoleSliderKind : std::uint8_t
{
    density      = 0,
    fallSpeed    = 1,
    windStrength = 2,
    pileHeight   = 3,
    crystalCount = 4,
};

enum class CharacterExpression : std::uint8_t
{
    calm = 0,
    happy,
    smug,
    surprised,
    sleepy,
    focused,
};

enum class CharacterTriggerEvent : std::uint8_t
{
    consoleOpened = 0,
    openedLateNight,
    themeSwitched,
    pauseToggled,
    paletteChanged,
    backdropModeChanged,
    frontSnowToggled,
    pointerInteractionToggled,
    accumulationToggled,
    bottomMeltToggled,
    fullscreenAvoidanceToggled,
    autoStartToggled,
    defaultsRestored,
    snowCleared,
    peekTapped,
    updateChecking,
    updateFound,
    updateUpToDate,
    updateNetworkError,
};

struct CharacterReaction
{
    bool                hasMessage = false;
    CharacterExpression expression = CharacterExpression::calm;
    std::uint64_t       durationMs = 3400ULL;
    bool                bounce     = true;
    std::string         textUtf8;
};

struct ConsoleThemeTokens
{
    std::uint32_t windowBackground = 0;
    std::uint32_t outerBorder      = 0;
    std::uint32_t divider          = 0;
    std::uint32_t textPrimary      = 0;
    std::uint32_t textLabel        = 0;
    std::uint32_t textMuted        = 0;
    std::uint32_t accentPrimary    = 0;
    std::uint32_t sliderPill       = 0;
    std::uint32_t sliderTrack      = 0;
};

class ConsolePresenter
{
  public:
    [[nodiscard]] static ConsoleThemeTokens themeTokens(bool lightTheme) noexcept;

    [[nodiscard]] static float sliderToNormalized(
        const DreamySnowConfig &config,
        ConsoleSliderKind       slider) noexcept;

    // Applies a normalized [0, 1] slider position to config and returns an
    // optional reaction when a threshold is crossed.
    [[nodiscard]] CharacterReaction applyNormalizedSlider(
        DreamySnowConfig &config,
        ConsoleSliderKind slider,
        float             normalized01);

    [[nodiscard]] static std::string formatSliderValueUtf8(
        const DreamySnowConfig &config,
        ConsoleSliderKind       slider);

    [[nodiscard]] CharacterReaction reactToEvent(
        CharacterTriggerEvent event,
        const AppSettings    &settings,
        bool                  autoStartEnabled = false,
        const std::string    &extraTagUtf8     = {});

    [[nodiscard]] CharacterExpression currentExpression() const noexcept
    {
        return expression_;
    }

    void setExpression(CharacterExpression expression) noexcept
    {
        expression_ = expression;
    }

  private:
    CharacterExpression expression_ = CharacterExpression::calm;
    std::uint32_t       pokeCount_  = 0;
};

}  // namespace yuki
