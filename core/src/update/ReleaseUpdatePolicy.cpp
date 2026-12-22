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

namespace
{

bool consumeJsonString(std::string_view json,
                       std::size_t     &cursor,
                       std::string     *outUnescaped)
{
    if (cursor >= json.size() || json[cursor] != '"')
        return false;

    ++cursor;
    if (outUnescaped != nullptr)
        outUnescaped->clear();

    while (cursor < json.size())
    {
        const char ch = json[cursor++];
        if (ch == '"')
            return true;

        if (ch == '\\')
        {
            if (cursor >= json.size())
                return false;
            const char esc = json[cursor++];
            if (esc == 'u')
            {
                if (cursor + 4U > json.size())
                    return false;
                std::uint32_t codePoint = 0U;
                bool          hexValid  = true;
                for (std::size_t k = 0U; k < 4U; ++k)
                {
                    const char hc = json[cursor + k];
                    codePoint <<= 4U;
                    if (hc >= '0' && hc <= '9')
                        codePoint |= static_cast<std::uint32_t>(hc - '0');
                    else if (hc >= 'a' && hc <= 'f')
                        codePoint |= static_cast<std::uint32_t>(hc - 'a' + 10);
                    else if (hc >= 'A' && hc <= 'F')
                        codePoint |= static_cast<std::uint32_t>(hc - 'A' + 10);
                    else
                        hexValid = false;
                }
                cursor += 4U;
                if (outUnescaped != nullptr && hexValid)
                {
                    if (codePoint <= 0x7FU)
                    {
                        outUnescaped->push_back(static_cast<char>(codePoint));
                    }
                    else if (codePoint <= 0x7FFU)
                    {
                        outUnescaped->push_back(static_cast<char>(
                            0xC0U | ((codePoint >> 6U) & 0x1FU)));
                        outUnescaped->push_back(
                            static_cast<char>(0x80U | (codePoint & 0x3FU)));
                    }
                    else
                    {
                        outUnescaped->push_back(static_cast<char>(
                            0xE0U | ((codePoint >> 12U) & 0x0FU)));
                        outUnescaped->push_back(static_cast<char>(
                            0x80U | ((codePoint >> 6U) & 0x3FU)));
                        outUnescaped->push_back(
                            static_cast<char>(0x80U | (codePoint & 0x3FU)));
                    }
                }
                continue;
            }

            if (outUnescaped != nullptr)
            {
                switch (esc)
                {
                case 'n':
                    outUnescaped->push_back('\n');
                    break;
                case 'r':
                    break;
                case 't':
                    outUnescaped->push_back(' ');
                    break;
                case '"':
                case '\\':
                case '/':
                    outUnescaped->push_back(esc);
                    break;
                default:
                    outUnescaped->push_back(esc);
                    break;
                }
            }
            continue;
        }

        if (outUnescaped != nullptr)
            outUnescaped->push_back(ch);
    }
    return false;
}

void skipJsonWhitespace(std::string_view json, std::size_t &cursor) noexcept
{
    while (cursor < json.size())
    {
        const char ch = json[cursor];
        if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n')
            break;
        ++cursor;
    }
}

}  // namespace

std::string extractJsonStringField(std::string_view json, std::string_view key)
{
    std::size_t cursor           = 0U;
    int         braceDepth       = 0;
    int         bracketDepth     = 0;
    bool        expectingRootKey = false;
    std::string token;

    while (cursor < json.size())
    {
        skipJsonWhitespace(json, cursor);
        if (cursor >= json.size())
            break;

        const char ch = json[cursor];
        if (ch == '{')
        {
            ++braceDepth;
            ++cursor;
            if (braceDepth == 1 && bracketDepth == 0)
                expectingRootKey = true;
            continue;
        }
        if (ch == '}')
        {
            --braceDepth;
            ++cursor;
            expectingRootKey = false;
            if (braceDepth <= 0)
                break;
            continue;
        }
        if (ch == '[')
        {
            ++bracketDepth;
            ++cursor;
            continue;
        }
        if (ch == ']')
        {
            if (bracketDepth > 0)
                --bracketDepth;
            ++cursor;
            continue;
        }
        if (ch == ',')
        {
            ++cursor;
            if (braceDepth == 1 && bracketDepth == 0)
                expectingRootKey = true;
            continue;
        }
        if (ch == '"')
        {
            if (braceDepth == 1 && bracketDepth == 0 && expectingRootKey)
            {
                expectingRootKey = false;
                if (!consumeJsonString(json, cursor, &token))
                    return {};
                skipJsonWhitespace(json, cursor);
                if (cursor >= json.size() || json[cursor] != ':')
                    return {};
                ++cursor;
                skipJsonWhitespace(json, cursor);
                if (token == key)
                {
                    if (cursor < json.size() && json[cursor] == '"')
                    {
                        std::string value;
                        if (consumeJsonString(json, cursor, &value))
                            return value;
                    }
                    return {};
                }
                continue;
            }

            if (!consumeJsonString(json, cursor, nullptr))
                return {};
            continue;
        }

        ++cursor;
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
        parseSemanticVersion(kCurrentVersion).value_or(SemanticVersion{2, 4, 0});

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
                std::size_t cut = 720U;
                while (cut > 0U &&
                       (static_cast<unsigned char>(res.releaseNotes[cut]) &
                        0xC0U) == 0x80U)
                {
                    --cut;
                }
                res.releaseNotes.resize(cut);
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
