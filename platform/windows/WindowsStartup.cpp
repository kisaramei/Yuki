#include "WindowsStartup.h"

#include <objbase.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <windows.h>
#include <wrl/client.h>

#include <fstream>
#include <sstream>
#include <string>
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

yuki::AppSettings LoadAppSettings(const std::filesystem::path &path)
{
    if (path.empty())
        return {};

    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || ec)
        return {};

    std::ifstream in(path, std::ios::binary);
    if (!in)
        return {};

    std::ostringstream ss;
    ss << in.rdbuf();
    return yuki::parseAppSettingsJson(ss.str());
}

bool SaveAppSettings(const std::filesystem::path &path,
                     const yuki::AppSettings     &settings)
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

    const std::string     payload  = yuki::serializeAppSettingsJson(settings);
    std::filesystem::path tempPath = path;
    tempPath += L".tmp";

    {
        std::ofstream out(tempPath, std::ios::binary | std::ios::trunc);
        if (!out)
            return false;
        out.write(payload.data(), static_cast<std::streamsize>(payload.size()));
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
