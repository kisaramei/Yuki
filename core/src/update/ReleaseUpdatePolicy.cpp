#include "yuki/update/ReleaseUpdatePolicy.h"

namespace yuki
{

std::optional<SemanticVersion> parseSemanticVersion(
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

std::string extractJsonStringField(std::string_view json, std::string_view key)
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

std::optional<ParsedReleaseInfo> parseReleaseJsonPayload(std::string_view json)
{
    const std::string tag = extractJsonStringField(json, "tag_name");
    if (tag.empty())
        return std::nullopt;
    const std::optional<SemanticVersion> parsedVer = parseSemanticVersion(tag);
    if (!parsedVer.has_value())
        return std::nullopt;

    ParsedReleaseInfo info{};
    info.tagName = tag;
    info.version = *parsedVer;
    info.title   = extractJsonStringField(json, "name");
    info.notes   = extractJsonStringField(json, "body");
    info.htmlUrl = extractJsonStringField(json, "html_url");
    return info;
}

ReleaseUpdateResult checkDualSourceReleases(HttpGetCallback fetchFn,
                                            void           *userData,
                                            bool            fromConsoleUi)
{
    ReleaseUpdateResult res{};
    res.userInitiated = true;
    res.fromConsoleUi = fromConsoleUi;
    if (fetchFn == nullptr)
        return res;

    const SemanticVersion currentVer =
        parseSemanticVersion(kCurrentVersion).value_or(SemanticVersion{2, 2, 0});

    struct EndpointSpec
    {
        const char *name;
        const char *host;
        const char *apiPath;
        const char *defaultPageUrl;
        bool        buildGiteeTagUrl;
    };

    constexpr EndpointSpec kEndpoints[2] = {
        {"Gitee",
         "gitee.com",
         "/api/v5/repos/kisarakira/Yuki/releases/latest",
         kGiteeReleasesPageUrl,
         true},
        {"GitHub",
         "api.github.com",
         "/repos/kisaramei/Yuki/releases/latest",
         kGitHubReleasesPageUrl,
         false}};

    bool anyServerReached = false;

    for (const EndpointSpec &ep : kEndpoints)
    {
        const HttpFetchResponse http = fetchFn(ep.host, ep.apiPath, userData);
        if (!http.transportOk)
            continue;

        if (http.statusCode == 404U)
        {
            anyServerReached = true;
            continue;
        }
        if (http.statusCode != 200U)
            continue;

        anyServerReached = true;
        const std::optional<ParsedReleaseInfo> parsed =
            parseReleaseJsonPayload(http.body);
        if (!parsed.has_value())
            continue;

        res.sourceName = ep.name;
        res.latestTag  = parsed->tagName;
        if (!res.latestTag.empty() && res.latestTag.front() != 'v' &&
            res.latestTag.front() != 'V')
        {
            res.latestTag.insert(res.latestTag.begin(), 'v');
        }

        if (parsed->version > currentVer)
        {
            res.status       = UpdateCheckStatus::updateAvailable;
            res.releaseNotes = parsed->notes;
            if (res.releaseNotes.size() > 720U)
            {
                res.releaseNotes.resize(720U);
                res.releaseNotes.append("...");
            }
            if (!parsed->htmlUrl.empty())
            {
                res.downloadUrl = parsed->htmlUrl;
            }
            else if (ep.buildGiteeTagUrl)
            {
                res.downloadUrl =
                    "https://gitee.com/kisarakira/Yuki/releases/tag/" +
                    parsed->tagName;
            }
            else
            {
                res.downloadUrl = ep.defaultPageUrl;
            }
            return res;
        }

        res.status      = UpdateCheckStatus::upToDate;
        res.downloadUrl = ep.defaultPageUrl;
        return res;
    }

    if (anyServerReached)
    {
        res.status     = UpdateCheckStatus::upToDate;
        res.latestTag  = std::string("v") + kCurrentVersion;
        res.sourceName = "Gitee/GitHub";
        return res;
    }

    res.status = UpdateCheckStatus::networkError;
    return res;
}

}  // namespace yuki
