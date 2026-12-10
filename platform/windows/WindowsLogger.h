#pragma once

#include <windows.h>

#include <cstdint>
#include <string>

namespace yuki::windows
{

class WindowsLogger
{
  public:
    static constexpr std::uint64_t kMaximumLogBytes = 1024ULL * 1024ULL;

    WindowsLogger() = default;
    ~WindowsLogger() noexcept;

    WindowsLogger(const WindowsLogger &)            = delete;
    WindowsLogger &operator=(const WindowsLogger &) = delete;

    void initialize() noexcept;
    void shutdown() noexcept;

    bool write(const wchar_t *format, ...) noexcept;

    [[nodiscard]] std::uint64_t sessionToken() const noexcept
    {
        return sessionToken_;
    }
    [[nodiscard]] const std::wstring &logPath() const noexcept
    {
        return logPath_;
    }

  private:
    static void recordWriteFailure(DWORD error,
                                   DWORD expectedBytes,
                                   DWORD actualBytes) noexcept;

    HANDLE        file_         = INVALID_HANDLE_VALUE;
    std::uint64_t bytesWritten_ = 0;
    std::uint64_t sessionToken_ = 0;
    std::wstring  logPath_;
};

}  // namespace yuki::windows
