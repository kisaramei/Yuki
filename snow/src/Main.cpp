// Main.cpp : Windows application entry point.

#include "WindowsAppHost.h"

#include <objbase.h>
#include <shellapi.h>
#include <windows.h>

#include <cerrno>
#include <cstdint>
#include <cwchar>
#include <limits>

namespace
{

class ScopedComApartment
{
  public:
    ScopedComApartment() noexcept
        : result_(CoInitializeEx(
              nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))
    {
    }

    ~ScopedComApartment()
    {
        if (SUCCEEDED(result_))
            CoUninitialize();
    }

    ScopedComApartment(const ScopedComApartment &)            = delete;
    ScopedComApartment &operator=(const ScopedComApartment &) = delete;

  private:
    HRESULT result_ = E_FAIL;
};

[[nodiscard]] bool TryParseUnsigned(const wchar_t *text,
                                    std::uint32_t *value) noexcept
{
    if (!text || !*text || !value || *text == L'-')
        return false;

    errno                          = 0;
    wchar_t                 *end   = nullptr;
    const unsigned long long parsed = std::wcstoull(text, &end, 10);
    if (errno == ERANGE || !end || *end != L'\0' ||
        parsed > (std::numeric_limits<std::uint32_t>::max)())
    {
        return false;
    }

    *value = static_cast<std::uint32_t>(parsed);
    return true;
}

[[nodiscard]] const wchar_t *ReadOptionValue(int            argumentCount,
                                             wchar_t      **arguments,
                                             int           &index,
                                             const wchar_t *name) noexcept
{
    const std::size_t nameLength = std::wcslen(name);
    if (std::wcsncmp(arguments[index], name, nameLength) != 0)
        return nullptr;

    if (arguments[index][nameLength] == L'=')
        return arguments[index] + nameLength + 1;

    if (arguments[index][nameLength] == L'\0' && index + 1 < argumentCount)
        return arguments[++index];

    return nullptr;
}

[[nodiscard]] bool ParseLaunchOptions(
    yuki::windows::WindowsLaunchOptions &outOptions) noexcept
{
    int       argumentCount = 0;
    wchar_t **arguments = CommandLineToArgvW(GetCommandLineW(), &argumentCount);
    if (!arguments)
        return false;

    bool valid = true;
    for (int i = 1; i < argumentCount; ++i)
    {
        const wchar_t *value =
            ReadOptionValue(argumentCount, arguments, i, L"--seed");
        if (value)
        {
            if (TryParseUnsigned(value, &outOptions.randomSeed))
                outOptions.hasRandomSeed = true;
            else
                valid = false;
            continue;
        }

        if (std::wcscmp(arguments[i], L"--debug-overlay") == 0 ||
            std::wcscmp(arguments[i], L"--m3-debug-overlay") == 0)
        {
            outOptions.showDebugOverlay = true;
            continue;
        }

        if (std::wcscmp(arguments[i], L"--silent") == 0 ||
            std::wcscmp(arguments[i], L"--autostart") == 0)
        {
            outOptions.silentStart = true;
            continue;
        }

        value = ReadOptionValue(argumentCount, arguments, i, L"--quit-after");
        if (value)
        {
            if (!TryParseUnsigned(value, &outOptions.quitAfterSeconds) ||
                outOptions.quitAfterSeconds == 0)
            {
                valid = false;
            }
            continue;
        }

        valid = false;
    }

    LocalFree(arguments);
    return valid;
}

[[nodiscard]] bool EnsurePerMonitorDpiV2() noexcept
{
    if (!AreDpiAwarenessContextsEqual(GetThreadDpiAwarenessContext(),
                                      DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
    {
        if (!SetProcessDpiAwarenessContext(
                DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) &&
            GetLastError() != ERROR_ACCESS_DENIED)
        {
            return false;
        }
    }
    return AreDpiAwarenessContextsEqual(
               GetThreadDpiAwarenessContext(),
               DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) != FALSE;
}

}  // namespace

int APIENTRY wWinMain(_In_ HINSTANCE     hInstance,
                      _In_opt_ HINSTANCE hPrevInstance,
                      _In_ LPWSTR        lpCmdLine,
                      _In_ int           nCmdShow)
{
    UNREFERENCED_PARAMETER(hPrevInstance);
    UNREFERENCED_PARAMETER(lpCmdLine);
    UNREFERENCED_PARAMETER(nCmdShow);

    if (!EnsurePerMonitorDpiV2())
        return 1;

    const ScopedComApartment comApartment;

    yuki::windows::WindowsLaunchOptions options{};
    if (!ParseLaunchOptions(options))
        return 1;

    yuki::windows::WindowsAppHost appHost;
    return appHost.run(hInstance, options);
}
