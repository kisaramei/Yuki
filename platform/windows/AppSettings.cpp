#include "AppSettings.h"

#include <objbase.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <windows.h>
#include <wrl/client.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")

namespace yuki::windows
{
namespace
{
class ScopedOptionalComInit
{
  public:
    ScopedOptionalComInit() noexcept
        : hr_(CoInitializeEx(nullptr,
                             COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))
    {
    }

    ~ScopedOptionalComInit()
    {
        if (SUCCEEDED(hr_))
            CoUninitialize();
    }

    [[nodiscard]] bool usable() const noexcept
    {
        return SUCCEEDED(hr_) || hr_ == RPC_E_CHANGED_MODE;
    }

  private:
    HRESULT hr_ = E_FAIL;
};

[[nodiscard]] const char *PaletteToString(DreamyPalette palette) noexcept
{
    switch (palette)
    {
    case DreamyPalette::y2kDreamy:
        return "y2k_dreamy";
    case DreamyPalette::pureIce:
        return "pure_ice";
    case DreamyPalette::warmGlow:
        return "warm_glow";
    case DreamyPalette::twilightSnowscape:
    default:
        return "twilight_snowscape";
    }
}

[[nodiscard]] DreamyPalette StringToPalette(std::string_view text) noexcept
{
    if (text == "y2k_dreamy")
        return DreamyPalette::y2kDreamy;
    if (text == "pure_ice")
        return DreamyPalette::pureIce;
    if (text == "warm_glow")
        return DreamyPalette::warmGlow;
    return DreamyPalette::twilightSnowscape;
}

[[nodiscard]] std::size_t FindJsonKey(std::string_view json,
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

void ReadJsonFloat(std::string_view json,
                   std::string_view key,
                   float           &target) noexcept
{
    const std::size_t vPos = FindJsonKey(json, key);
    if (vPos == std::string_view::npos)
        return;
    const std::string sub(json.substr(vPos, 48U));
    char             *endPtr = nullptr;
    const float       val    = std::strtof(sub.c_str(), &endPtr);
    if (endPtr != sub.c_str() && std::isfinite(val))
        target = val;
}

void ReadJsonBool(std::string_view json,
                  std::string_view key,
                  bool            &target) noexcept
{
    const std::size_t vPos = FindJsonKey(json, key);
    if (vPos == std::string_view::npos)
        return;
    const std::string_view rest = json.substr(vPos);
    if (rest.starts_with("true"))
        target = true;
    else if (rest.starts_with("false"))
        target = false;
}

void ReadJsonString(std::string_view json,
                    std::string_view key,
                    std::string     &target)
{
    const std::size_t vPos = FindJsonKey(json, key);
    if (vPos == std::string_view::npos || json[vPos] != '"')
        return;
    const std::size_t closeQuote = json.find('"', vPos + 1U);
    if (closeQuote == std::string_view::npos)
        return;
    target.assign(json.substr(vPos + 1U, closeQuote - vPos - 1U));
}

[[nodiscard]] bool PathsEquivalentCaseInsensitive(
    const std::filesystem::path &lhs,
    const std::filesystem::path &rhs) noexcept
{
    std::error_code ec1;
    std::error_code ec2;
    if (std::filesystem::exists(lhs, ec1) && !ec1 &&
        std::filesystem::exists(rhs, ec2) && !ec2)
    {
        std::error_code eqEc;
        if (std::filesystem::equivalent(lhs, rhs, eqEc) && !eqEc)
            return true;
    }
    const std::wstring a = lhs.lexically_normal().native();
    const std::wstring b = rhs.lexically_normal().native();
    return _wcsicmp(a.c_str(), b.c_str()) == 0;
}

}  // namespace

std::filesystem::path DefaultSettingsFilePath()
{
    PWSTR         rawPath = nullptr;
    const HRESULT hr =
        SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &rawPath);
    if (FAILED(hr) || rawPath == nullptr)
    {
        if (rawPath != nullptr)
            CoTaskMemFree(rawPath);
        return {};
    }
    std::filesystem::path result(rawPath);
    CoTaskMemFree(rawPath);
    result /= L"Yuki";
    result /= L"settings.json";
    return result;
}

AppSettings LoadAppSettings(const std::filesystem::path &path)
{
    AppSettings settings{};
    if (path.empty())
        return settings;

    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || ec)
        return settings;

    std::ifstream in(path, std::ios::binary);
    if (!in)
        return settings;

    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string content = ss.str();
    if (content.empty())
        return settings;

    float schemaVersion = 1.0f;
    ReadJsonFloat(content, "version", schemaVersion);
    if (schemaVersion >= 2.0f)
    {
        std::string paletteStr;
        ReadJsonString(content, "palette", paletteStr);
        if (!paletteStr.empty())
            settings.snow.palette = StringToPalette(paletteStr);
    }

    float crystalCountF = static_cast<float>(settings.snow.crystalCount);
    ReadJsonFloat(content, "crystalCount", crystalCountF);
    if (std::isfinite(crystalCountF) && crystalCountF >= 0.0f)
    {
        settings.snow.crystalCount =
            static_cast<std::uint32_t>(std::lround(crystalCountF));
    }

    ReadJsonFloat(content, "densityScale", settings.snow.densityScale);
    ReadJsonFloat(content, "fallSpeedScale", settings.snow.fallSpeedScale);
    ReadJsonFloat(content, "windStrength", settings.snow.windStrength);
    ReadJsonFloat(content, "maxPileHeightDip", settings.snow.maxPileHeightDip);
    ReadJsonBool(
        content, "accumulationEnabled", settings.snow.accumulationEnabled);
    ReadJsonBool(content, "bottomMeltEnabled", settings.snow.bottomMeltEnabled);
    ReadJsonBool(content,
                 "pointerInteractionEnabled",
                 settings.snow.pointerInteractionEnabled);
    ReadJsonBool(content, "paused", settings.paused);
    ReadJsonBool(content, "pauseOnFullscreen", settings.pauseOnFullscreen);
    ReadJsonBool(content, "lightTheme", settings.lightTheme);

    settings.snow = normalizeDreamySnowConfig(settings.snow);
    return settings;
}

bool SaveAppSettings(const std::filesystem::path &path,
                     const AppSettings           &settings)
{
    if (path.empty())
        return false;

    std::error_code             ec;
    const std::filesystem::path dir = path.parent_path();
    if (!dir.empty())
    {
        std::filesystem::create_directories(dir, ec);
        if (ec)
            return false;
    }

    const DreamySnowConfig s        = normalizeDreamySnowConfig(settings.snow);
    std::filesystem::path  tempPath = path;
    tempPath += L".tmp";

    {
        std::ofstream out(tempPath, std::ios::binary | std::ios::trunc);
        if (!out)
            return false;

        char numberBuf[448]{};
        std::snprintf(numberBuf,
                      sizeof(numberBuf),
                      "{\n"
                      "  \"version\": 2,\n"
                      "  \"palette\": \"%s\",\n"
                      "  \"densityScale\": %.2f,\n"
                      "  \"fallSpeedScale\": %.2f,\n"
                      "  \"windStrength\": %.2f,\n"
                      "  \"maxPileHeightDip\": %.1f,\n"
                      "  \"crystalCount\": %u,\n"
                      "  \"accumulationEnabled\": %s,\n"
                      "  \"bottomMeltEnabled\": %s,\n"
                      "  \"pointerInteractionEnabled\": %s,\n"
                      "  \"pauseOnFullscreen\": %s,\n"
                      "  \"lightTheme\": %s,\n"
                      "  \"paused\": %s\n"
                      "}\n",
                      PaletteToString(s.palette),
                      static_cast<double>(s.densityScale),
                      static_cast<double>(s.fallSpeedScale),
                      static_cast<double>(s.windStrength),
                      static_cast<double>(s.maxPileHeightDip),
                      s.crystalCount,
                      s.accumulationEnabled ? "true" : "false",
                      s.bottomMeltEnabled ? "true" : "false",
                      s.pointerInteractionEnabled ? "true" : "false",
                      settings.pauseOnFullscreen ? "true" : "false",
                      settings.lightTheme ? "true" : "false",
                      settings.paused ? "true" : "false");
        out << numberBuf;
        out.flush();
        if (!out.good())
            return false;
    }

    if (!MoveFileExW(tempPath.c_str(),
                     path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        (void)DeleteFileW(tempPath.c_str());
        return false;
    }
    return true;
}

std::filesystem::path CurrentExecutablePath()
{
    std::vector<wchar_t> buffer(MAX_PATH, L'\0');
    for (int attempt = 0; attempt < 6; ++attempt)
    {
        const DWORD copied = GetModuleFileNameW(
            nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (copied == 0)
            return {};
        if (copied < buffer.size() - 1U)
            return std::filesystem::path(buffer.data(), buffer.data() + copied);
        buffer.resize(buffer.size() * 2U, L'\0');
    }
    return {};
}

std::filesystem::path DefaultStartupShortcutPath()
{
    PWSTR         rawPath = nullptr;
    const HRESULT hr =
        SHGetKnownFolderPath(FOLDERID_Startup, 0, nullptr, &rawPath);
    if (FAILED(hr) || rawPath == nullptr)
    {
        if (rawPath != nullptr)
            CoTaskMemFree(rawPath);
        return {};
    }
    std::filesystem::path result(rawPath);
    CoTaskMemFree(rawPath);
    result /= L"Yuki.lnk";
    return result;
}

bool QueryShortcutTarget(const std::filesystem::path &shortcutPath,
                         std::filesystem::path       &outTargetPath,
                         std::wstring                *outArguments)
{
    outTargetPath.clear();
    if (outArguments != nullptr)
        outArguments->clear();
    if (shortcutPath.empty())
        return false;

    std::error_code ec;
    if (!std::filesystem::exists(shortcutPath, ec) || ec)
        return false;

    const ScopedOptionalComInit com;
    if (!com.usable())
        return false;

    Microsoft::WRL::ComPtr<IShellLinkW> shellLink;
    if (FAILED(CoCreateInstance(CLSID_ShellLink,
                                nullptr,
                                CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&shellLink))))
    {
        return false;
    }

    Microsoft::WRL::ComPtr<IPersistFile> persistFile;
    if (FAILED(shellLink.As(&persistFile)))
        return false;

    if (FAILED(persistFile->Load(shortcutPath.c_str(), STGM_READ)))
        return false;

    wchar_t targetBuf[MAX_PATH * 4]{};
    if (FAILED(shellLink->GetPath(
            targetBuf, ARRAYSIZE(targetBuf), nullptr, SLGP_RAWPATH)) ||
        targetBuf[0] == L'\0')
    {
        return false;
    }

    if (outArguments != nullptr)
    {
        wchar_t argBuf[256]{};
        if (SUCCEEDED(shellLink->GetArguments(argBuf, ARRAYSIZE(argBuf))))
            outArguments->assign(argBuf);
    }

    outTargetPath = std::filesystem::path(targetBuf);
    return true;
}

bool WriteShortcutTarget(const std::filesystem::path &shortcutPath,
                         const std::filesystem::path &targetExePath,
                         const wchar_t               *arguments,
                         const wchar_t               *description)
{
    if (shortcutPath.empty() || targetExePath.empty())
        return false;

    std::error_code             ec;
    const std::filesystem::path parent = shortcutPath.parent_path();
    if (!parent.empty())
    {
        std::filesystem::create_directories(parent, ec);
        if (ec)
            return false;
    }

    const ScopedOptionalComInit com;
    if (!com.usable())
        return false;

    Microsoft::WRL::ComPtr<IShellLinkW> shellLink;
    if (FAILED(CoCreateInstance(CLSID_ShellLink,
                                nullptr,
                                CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&shellLink))))
    {
        return false;
    }

    if (FAILED(shellLink->SetPath(targetExePath.c_str())))
        return false;

    if (arguments != nullptr)
        (void)shellLink->SetArguments(arguments);

    const std::filesystem::path workDir = targetExePath.parent_path();
    if (!workDir.empty())
        (void)shellLink->SetWorkingDirectory(workDir.c_str());

    if (description != nullptr && description[0] != L'\0')
        (void)shellLink->SetDescription(description);

    (void)shellLink->SetIconLocation(targetExePath.c_str(), 0);

    Microsoft::WRL::ComPtr<IPersistFile> persistFile;
    if (FAILED(shellLink.As(&persistFile)))
        return false;

    return SUCCEEDED(persistFile->Save(shortcutPath.c_str(), TRUE));
}

bool RemoveShortcutFile(const std::filesystem::path &shortcutPath)
{
    if (shortcutPath.empty())
        return false;
    if (DeleteFileW(shortcutPath.c_str()) != FALSE)
        return true;
    const DWORD err = GetLastError();
    return err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND;
}

bool IsStartupShortcutEnabled()
{
    const std::filesystem::path shortcut = DefaultStartupShortcutPath();
    if (shortcut.empty())
        return false;
    std::error_code ec;
    return std::filesystem::exists(shortcut, ec) && !ec;
}

bool SetStartupShortcutEnabled(bool enable)
{
    const std::filesystem::path shortcut = DefaultStartupShortcutPath();
    if (shortcut.empty())
        return false;
    if (!enable)
        return RemoveShortcutFile(shortcut);

    const std::filesystem::path exePath = CurrentExecutablePath();
    if (exePath.empty())
        return false;
    return WriteShortcutTarget(shortcut, exePath);
}

bool SyncStartupShortcutIfPresent()
{
    const std::filesystem::path shortcut = DefaultStartupShortcutPath();
    if (shortcut.empty())
        return false;

    std::filesystem::path recordedTarget;
    std::wstring          recordedArgs;
    if (!QueryShortcutTarget(shortcut, recordedTarget, &recordedArgs))
        return false;

    const std::filesystem::path currentExe = CurrentExecutablePath();
    if (currentExe.empty())
        return false;

    if (PathsEquivalentCaseInsensitive(recordedTarget, currentExe) &&
        recordedArgs == L"--silent")
    {
        return true;
    }

    return WriteShortcutTarget(shortcut, currentExe, L"--silent");
}

}  // namespace yuki::windows
