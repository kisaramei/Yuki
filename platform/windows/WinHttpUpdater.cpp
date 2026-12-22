#include "WinHttpUpdater.h"

#include <winhttp.h>

#include <thread>

#pragma comment(lib, "winhttp.lib")

namespace yuki::windows
{

std::wstring Utf8ToWideString(std::string_view utf8)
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

yuki::HttpFetchResponse FetchHttpsJsonWinHttp(const char *hostUtf8,
                                              const char *pathUtf8,
                                              void       *userData)
{
    (void)userData;
    yuki::HttpFetchResponse outcome{};
    if (hostUtf8 == nullptr || pathUtf8 == nullptr)
        return outcome;

    const std::wstring host = Utf8ToWideString(hostUtf8);
    const std::wstring path = Utf8ToWideString(pathUtf8);
    if (host.empty() || path.empty())
        return outcome;

    const HINTERNET hSession = WinHttpOpen(
        L"Yuki-Desktop-Snow/2.4.0",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);
    if (!hSession)
        return outcome;

    WinHttpSetTimeouts(hSession, 3000, 3500, 3500, 4000);

    const HINTERNET hConnect =
        WinHttpConnect(hSession, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConnect)
    {
        WinHttpCloseHandle(hSession);
        return outcome;
    }

    const HINTERNET hRequest = WinHttpOpenRequest(
        hConnect,
        L"GET",
        path.c_str(),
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

WideUpdateCheckResult PerformDualSourceUpdateCheck(bool fromConsoleUi)
{
    const yuki::ReleaseUpdateResult coreRes = yuki::checkDualSourceReleases(
        &FetchHttpsJsonWinHttp, nullptr, fromConsoleUi);

    WideUpdateCheckResult wide{};
    wide.status        = coreRes.status;
    wide.userInitiated = coreRes.userInitiated;
    wide.fromConsoleUi = coreRes.fromConsoleUi;
    wide.sourceName    = Utf8ToWideString(coreRes.sourceName);
    wide.latestTag     = Utf8ToWideString(coreRes.latestTag);
    wide.latestTagUtf8 = coreRes.latestTag;
    wide.releaseNotes  = Utf8ToWideString(coreRes.releaseNotes);
    if (wide.releaseNotes.size() > 360U)
    {
        wide.releaseNotes.resize(360U);
        wide.releaseNotes.append(L"...");
    }
    wide.downloadUrl = Utf8ToWideString(coreRes.downloadUrl);
    return wide;
}

bool AsyncUpdateCoordinator::StartCheck(HWND notifyHwnd,
                                        UINT notifyMessage,
                                        bool fromConsoleUi)
{
    if (checking_.exchange(true))
        return false;

    std::thread([this, notifyHwnd, notifyMessage, fromConsoleUi]() {
        WideUpdateCheckResult computed =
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

WideUpdateCheckResult AsyncUpdateCoordinator::ConsumeResult()
{
    std::lock_guard<std::mutex> lock(mutex_);
    return latestResult_;
}

}  // namespace yuki::windows
