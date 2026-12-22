#pragma once

#include <compare>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace yuki
{

inline constexpr char kCurrentVersion[] = "2.4.0";

inline constexpr char kGiteeReleasesPageUrl[] =
    "https://gitee.com/kisarakira/Yuki/releases";
inline constexpr char kGitHubReleasesPageUrl[] =
    "https://github.com/kisaramei/Yuki/releases";

struct SemanticVersion
{
    int major = 0;
    int minor = 0;
    int patch = 0;

    friend constexpr auto operator<=>(const SemanticVersion &,
                                      const SemanticVersion &) = default;
};

[[nodiscard]] std::optional<SemanticVersion> parseSemanticVersion(
    std::string_view raw) noexcept;

[[nodiscard]] std::string extractJsonStringField(std::string_view json,
                                                 std::string_view key);

struct ParsedReleaseInfo
{
    std::string     tagName;
    SemanticVersion version{};
    std::string     title;
    std::string     notes;
    std::string     htmlUrl;
};

[[nodiscard]] std::optional<ParsedReleaseInfo> parseReleaseJsonPayload(
    std::string_view json);

enum class UpdateCheckStatus : std::uint8_t
{
    upToDate = 0,
    updateAvailable,
    networkError
};

struct HttpFetchResponse
{
    bool          transportOk = false;
    std::uint32_t statusCode  = 0;
    std::string   body;
};

struct ReleaseUpdateResult
{
    UpdateCheckStatus status        = UpdateCheckStatus::networkError;
    bool              userInitiated = true;
    bool              fromConsoleUi = true;
    std::string       sourceName;
    std::string       latestTag;
    std::string       releaseNotes;
    std::string       downloadUrl;
};

using HttpGetCallback = HttpFetchResponse (*)(const char *host,
                                              const char *path,
                                              void       *userData);

[[nodiscard]] ReleaseUpdateResult checkDualSourceReleases(
    HttpGetCallback fetchFn,
    void           *userData      = nullptr,
    bool            fromConsoleUi = true);

}  // namespace yuki
