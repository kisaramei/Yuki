#pragma once

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <compare>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#pragma comment(lib, "winhttp.lib")

namespace yuki::windows
{

inline constexpr char    kCurrentVersionUtf8[] = "2.2.0";
inline constexpr wchar_t kCurrentVersionWide[] = L"2.2.0";

inline constexpr wchar_t kGiteeReleasesPageUrl[] =
    L"https://gitee.com/kisarakira/Yuki/releases";
inline constexpr wchar_t kGitHubReleasesPageUrl[] =
    L"https://github.com/kisaramei/Yuki/releases";

struct SemanticVersion
{
    int major = 0;
    int minor = 0;
    int patch = 0;

    friend constexpr auto operator<=>(const SemanticVersion &,
                                      const SemanticVersion &) = default;
};

[[nodiscard]] inline std::optional<SemanticVersion> ParseSemanticVersion(
    std::string_view raw) noexcept
{
    while (!raw.empty() &&
           (raw.front() == ' ' || raw.front() == '\t' || raw.front() == 'v' ||
            raw.front() == 'V'))
    {
        raw.remove_prefix(1U);
    }
    if (raw.empty() || raw.front() < '0' || raw.front() > '9')
        return std::nullopt;

    auto parsePart = [&](int &out) noexcept -> bool {
        if (raw.empty() || raw.front() < '0' || raw.front() > '9')
            return false;
        int acc = 0;
        while (!raw.empty() && raw.front() >= '0' && raw.front() <= '9')
        {
            acc = acc * 10 + (raw.front() - '0');
            raw.remove_prefix(1U);
            if (acc > 999999)
                return false;
        }
        out = acc;
        return true;
    };

    SemanticVersion ver{};
    if (!parsePart(ver.major))
        return std::nullopt;
    if (!raw.empty() && raw.front() == '.')
    {
        raw.remove_prefix(1U);
        if (!parsePart(ver.minor))
            return std::nullopt;
    }
    if (!raw.empty() && raw.front() == '.')
    {
        raw.remove_prefix(1U);
        if (!parsePart(ver.patch))
            return std::nullopt;
    }
    return ver;
}

[[nodiscard]] inline std::string ExtractJsonStringField(
    std::string_view json,
    std::string_view key)
{
    std::string pattern = "\"";
    pattern.append(key);
    pattern.push_back('"');

    std::size_t searchFrom = 0;
    while (searchFrom < json.size())
    {
        const std::size_t keyPos = json.find(pattern, searchFrom);
        if (keyPos == std::string_view::npos)
            return {};
        const std::size_t colon =
            json.find_first_not_of(" \t\r\n", keyPos + pattern.size());
        if (colon == std::string_view::npos || json[colon] != ':')
        {
            searchFrom = keyPos + pattern.size();
            continue;
        }
        const std::size_t valStart =
            json.find_first_not_of(" \t\r\n", colon + 1U);
        if (valStart == std::string_view::npos || json[valStart] != '"')
        {
            searchFrom = colon + 1U;
            continue;
        }

        std::string out;
        for (std::size_t i = valStart + 1U; i < json.size(); ++i)
        {
            const char ch = json[i];
            if (ch == '"')
                return out;
            if (ch == '\\' && i + 1U < json.size())
            {
                const char esc = json[++i];
                switch (esc)
                {
                case 'n':
                    out.push_back('\n');
                    break;
                case 'r':
                    break;
                case 't':
                    out.push_back(' ');
                    break;
                case '"':
                case '\\':
                case '/':
                    out.push_back(esc);
                    break;
                default:
                    out.push_back(esc);
                    break;
                }
            }
            else
            {
                out.push_back(ch);
            }
        }
        return out;
    }
    return {};
}

struct ParsedReleaseInfo
{
    std::string     tagName;
    SemanticVersion version{};
    std::string     title;
    std::string     notes;
    std::string     htmlUrl;
};

[[nodiscard]] inline std::optional<ParsedReleaseInfo> ParseReleaseJsonPayload(
    std::string_view json)
{
    const std::string tag = ExtractJsonStringField(json, "tag_name");
    if (tag.empty())
        return std::nullopt;
    const std::optional<SemanticVersion> parsedVer = ParseSemanticVersion(tag);
    if (!parsedVer.has_value())
        return std::nullopt;

    ParsedReleaseInfo info{};
    info.tagName = tag;
    info.version = *parsedVer;
    info.title   = ExtractJsonStringField(json, "name");
    info.notes   = ExtractJsonStringField(json, "body");
    info.htmlUrl = ExtractJsonStringField(json, "html_url");
    return info;
}

enum class UpdateCheckStatus : std::uint8_t
{
    upToDate = 0,
    updateAvailable,
    networkError
};

struct UpdateCheckResult
{
    UpdateCheckStatus status          = UpdateCheckStatus::networkError;
    bool              userInitiated   = true;
    bool              fromConsoleUi   = true;
    std::wstring      sourceName;     // L"Gitee" or L"GitHub"
    std::wstring      latestTag;      // e.g. L"v2.3.0"
    std::wstring      releaseNotes;
    std::wstring      downloadUrl;
};

[[nodiscard]] inline std::wstring Utf8ToWideString(std::string_view utf8)
{
    if (utf8.empty())
        return {};
    const int needed = MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0)
        return {};
    std::wstring wide(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8,
                        0,
                        utf8.data(),
                        static_cast<int>(utf8.size()),
                        wide.data(),
                        needed);
    return wide;
}

struct HttpFetchOutcome
{
    bool        transportOk = false;
    DWORD       statusCode  = 0;
    std::string body;
};

[[nodiscard]] inline HttpFetchOutcome FetchHttpsJson(const wchar_t *host,
                                                     const wchar_t *path)
{
    HttpFetchOutcome outcome{};
    const HINTERNET  hSession = WinHttpOpen(
        L"Yuki-Desktop-Snow/2.2.0",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);
    if (!hSession)
        return outcome;

    WinHttpSetTimeouts(hSession, 3000, 3500, 3500, 4000);

    const HINTERNET hConnect =
        WinHttpConnect(hSession, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConnect)
    {
        WinHttpCloseHandle(hSession);
        return outcome;
    }

    const HINTERNET hRequest = WinHttpOpenRequest(
        hConnect,
        L"GET",
        path,
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        WINHTTP_FLAG_SECURE);
    if (!hRequest)
    {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return outcome;
    }

    const wchar_t *headers =
        L"Accept: application/json\r\nCache-Control: no-cache\r\n";
    BOOL ok = WinHttpSendRequest(hRequest,
                                 headers,
                                 static_cast<DWORD>(-1L),
                                 WINHTTP_NO_REQUEST_DATA,
                                 0,
                                 0,
                                 0);
    if (ok)
        ok = WinHttpReceiveResponse(hRequest, nullptr);

    if (ok)
    {
        DWORD status     = 0;
        DWORD statusSize = sizeof(status);
        if (WinHttpQueryHeaders(
                hRequest,
                WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX,
                &status,
                &statusSize,
                WINHTTP_NO_HEADER_INDEX))
        {
            outcome.transportOk = true;
            outcome.statusCode  = status;
        }

        constexpr std::size_t kMaxResponseBytes = 128U * 1024U;
        for (;;)
        {
            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(hRequest, &avail) || avail == 0)
                break;
            if (outcome.body.size() + avail > kMaxResponseBytes)
                break;
            const std::size_t oldSize = outcome.body.size();
            outcome.body.resize(oldSize + avail);
            DWORD readBytes = 0;
            if (!WinHttpReadData(
                    hRequest, outcome.body.data() + oldSize, avail, &readBytes))
            {
                outcome.body.resize(oldSize);
                break;
            }
            outcome.body.resize(oldSize + readBytes);
        }
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return outcome;
}

[[nodiscard]] inline UpdateCheckResult PerformDualSourceUpdateCheck(
    bool fromConsoleUi)
{
    UpdateCheckResult res{};
    res.userInitiated = true;
    res.fromConsoleUi = fromConsoleUi;

    const SemanticVersion currentVer =
        ParseSemanticVersion(kCurrentVersionUtf8).value_or(SemanticVersion{2, 2, 0});

    struct EndpointSpec
    {
        const wchar_t *name;
        const wchar_t *host;
        const wchar_t *apiPath;
        const wchar_t *defaultPageUrl;
        bool           buildGiteeTagUrl;
    };

    // Priority 1: Gitee (kisarakira/Yuki) for fast mainland China access.
    // Priority 2: GitHub (kisaramei/Yuki) as automatic global fallback.
    constexpr EndpointSpec kEndpoints[2] = {
        {L"Gitee",
         L"gitee.com",
         L"/api/v5/repos/kisarakira/Yuki/releases/latest",
         kGiteeReleasesPageUrl,
         true},
        {L"GitHub",
         L"api.github.com",
         L"/repos/kisaramei/Yuki/releases/latest",
         kGitHubReleasesPageUrl,
         false}};

    bool anyServerReached = false;

    for (const EndpointSpec &ep : kEndpoints)
    {
        const HttpFetchOutcome http = FetchHttpsJson(ep.host, ep.apiPath);
        if (!http.transportOk)
            continue;

        // 404 or empty 200 `{}` means repo reached cleanly, just no Release entry published yet on this mirror.
        if (http.statusCode == 404U)
        {
            anyServerReached = true;
            continue;
        }
        if (http.statusCode != 200U)
            continue;

        anyServerReached = true;
        const std::optional<ParsedReleaseInfo> parsed =
            ParseReleaseJsonPayload(http.body);
        if (!parsed.has_value())
            continue;

        res.sourceName = ep.name;
        res.latestTag  = Utf8ToWideString(parsed->tagName);
        if (!res.latestTag.empty() && res.latestTag.front() != L'v' &&
            res.latestTag.front() != L'V')
        {
            res.latestTag.insert(res.latestTag.begin(), L'v');
        }

        if (parsed->version > currentVer)
        {
            res.status       = UpdateCheckStatus::updateAvailable;
            res.releaseNotes = Utf8ToWideString(parsed->notes);
            if (res.releaseNotes.size() > 360U)
            {
                res.releaseNotes.resize(360U);
                res.releaseNotes.append(L"...");
            }
            if (!parsed->htmlUrl.empty())
            {
                res.downloadUrl = Utf8ToWideString(parsed->htmlUrl);
            }
            else if (ep.buildGiteeTagUrl)
            {
                res.downloadUrl = L"https://gitee.com/kisarakira/Yuki/releases/tag/" +
                                  Utf8ToWideString(parsed->tagName);
            }
            else
            {
                res.downloadUrl = ep.defaultPageUrl;
            }
            return res;
        }

        // Valid release found on primary mirror and currentVer >= parsed->version!
        res.status      = UpdateCheckStatus::upToDate;
        res.downloadUrl = ep.defaultPageUrl;
        return res;
    }

    if (anyServerReached)
    {
        res.status     = UpdateCheckStatus::upToDate;
        res.latestTag  = std::wstring(L"v") + kCurrentVersionWide;
        res.sourceName = L"Gitee/GitHub";
        return res;
    }

    res.status = UpdateCheckStatus::networkError;
    return res;
}

class AsyncUpdateCoordinator
{
  public:
    [[nodiscard]] bool isChecking() const noexcept
    {
        return checking_.load(std::memory_order_relaxed);
    }

    bool StartCheck(HWND notifyHwnd, UINT notifyMessage, bool fromConsoleUi)
    {
        if (checking_.exchange(true))
            return false;

        std::thread([this, notifyHwnd, notifyMessage, fromConsoleUi]() {
            UpdateCheckResult computed =
                PerformDualSourceUpdateCheck(fromConsoleUi);
            {
                std::lock_guard<std::mutex> lock(mutex_);
                latestResult_ = std::move(computed);
            }
            checking_.store(false, std::memory_order_release);
            if (notifyHwnd != nullptr && IsWindow(notifyHwnd) != FALSE)
                (void)PostMessageW(notifyHwnd, notifyMessage, 0, 0);
        }).detach();
        return true;
    }

    [[nodiscard]] UpdateCheckResult ConsumeResult()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return latestResult_;
    }

  private:
    std::atomic<bool> checking_{false};
    std::mutex        mutex_;
    UpdateCheckResult latestResult_{};
};

}  // namespace yuki::windows
