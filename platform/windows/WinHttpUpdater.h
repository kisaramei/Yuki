#pragma once

#include "yuki/update/ReleaseUpdatePolicy.h"

#include <windows.h>

#include <atomic>
#include <mutex>
#include <string>
#include <string_view>

namespace yuki::windows
{

inline constexpr wchar_t kCurrentVersionWide[] = L"2.4.0";

struct WideUpdateCheckResult
{
    yuki::UpdateCheckStatus status        = yuki::UpdateCheckStatus::networkError;
    bool                    userInitiated = true;
    bool                    fromConsoleUi = true;
    std::wstring            sourceName;
    std::wstring            latestTag;
    std::string             latestTagUtf8;
    std::wstring            releaseNotes;
    std::wstring            downloadUrl;
};

[[nodiscard]] std::wstring Utf8ToWideString(std::string_view utf8);

[[nodiscard]] yuki::HttpFetchResponse FetchHttpsJsonWinHttp(
    const char *hostUtf8,
    const char *pathUtf8,
    void       *userData = nullptr);

[[nodiscard]] WideUpdateCheckResult PerformDualSourceUpdateCheck(
    bool fromConsoleUi);

class AsyncUpdateCoordinator
{
  public:
    [[nodiscard]] bool isChecking() const noexcept
    {
        return checking_.load(std::memory_order_relaxed);
    }

    bool StartCheck(HWND notifyHwnd, UINT notifyMessage, bool fromConsoleUi);

    [[nodiscard]] WideUpdateCheckResult ConsumeResult();

  private:
    std::atomic<bool>     checking_{false};
    std::mutex            mutex_;
    WideUpdateCheckResult latestResult_{};
};

}  // namespace yuki::windows
