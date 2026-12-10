#include "WindowsLogger.h"

#include <cstdarg>
#include <cwchar>

namespace yuki::windows
{

WindowsLogger::~WindowsLogger() noexcept
{
    shutdown();
}

void WindowsLogger::initialize() noexcept
{
    sessionToken_ =
        (static_cast<std::uint64_t>(GetCurrentProcessId()) << 32U) ^
        static_cast<std::uint64_t>(GetTickCount64());

    wchar_t localAppData[32768] = {};
    DWORD   length = GetEnvironmentVariableW(
        L"LOCALAPPDATA", localAppData, ARRAYSIZE(localAppData));

    std::wstring directory;
    if (length > 0 && length < ARRAYSIZE(localAppData))
    {
        directory.assign(localAppData, length);
        directory += L"\\Yuki";
    }
    else
    {
        wchar_t temporaryPath[MAX_PATH] = {};
        length = GetTempPathW(ARRAYSIZE(temporaryPath), temporaryPath);
        if (length == 0 || length >= ARRAYSIZE(temporaryPath))
            return;
        directory.assign(temporaryPath, length);
        directory += L"Yuki";
    }

    if (!CreateDirectoryW(directory.c_str(), nullptr) &&
        GetLastError() != ERROR_ALREADY_EXISTS)
    {
        return;
    }

    logPath_ = directory + L"\\yuki.log";
    file_    = CreateFileW(logPath_.c_str(),
                           GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr,
                           OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL,
                           nullptr);
    if (file_ == INVALID_HANDLE_VALUE)
        return;

    LARGE_INTEGER size = {};
    if (!GetFileSizeEx(file_, &size))
        size.QuadPart = 0;

    if (size.QuadPart >= static_cast<LONGLONG>(kMaximumLogBytes))
    {
        const LARGE_INTEGER beginning = {};
        SetFilePointerEx(file_, beginning, nullptr, FILE_BEGIN);
        SetEndOfFile(file_);
        bytesWritten_ = 0;
    }
    else
    {
        const LARGE_INTEGER end = {};
        SetFilePointerEx(file_, end, nullptr, FILE_END);
        bytesWritten_ = static_cast<std::uint64_t>(size.QuadPart);
    }
}

void WindowsLogger::shutdown() noexcept
{
    if (file_ != INVALID_HANDLE_VALUE)
    {
        FlushFileBuffers(file_);
        CloseHandle(file_);
        file_ = INVALID_HANDLE_VALUE;
    }
}

void WindowsLogger::recordWriteFailure(DWORD error,
                                       DWORD expectedBytes,
                                       DWORD actualBytes) noexcept
{
    wchar_t failure[256] = {};
    _snwprintf_s(failure,
                 ARRAYSIZE(failure),
                 _TRUNCATE,
                 L"ERROR: log WriteFile failed error=%lu expected=%lu actual=%lu\r\n",
                 error,
                 expectedBytes,
                 actualBytes);
    OutputDebugStringW(failure);
}

bool WindowsLogger::write(const wchar_t *format, ...) noexcept
{
    wchar_t message[1024] = {};
    va_list arguments;
    va_start(arguments, format);
    _vsnwprintf_s(message, ARRAYSIZE(message), _TRUNCATE, format, arguments);
    va_end(arguments);

    SYSTEMTIME localTime = {};
    GetLocalTime(&localTime);

    wchar_t line[1280] = {};
    _snwprintf_s(line,
                 ARRAYSIZE(line),
                 _TRUNCATE,
                 L"%04u-%02u-%02u %02u:%02u:%02u.%03u %ls\r\n",
                 localTime.wYear,
                 localTime.wMonth,
                 localTime.wDay,
                 localTime.wHour,
                 localTime.wMinute,
                 localTime.wSecond,
                 localTime.wMilliseconds,
                 message);
    if (file_ == INVALID_HANDLE_VALUE)
    {
        OutputDebugStringW(line);
        return true;
    }

    char      utf8Line[4096] = {};
    const int byteCount      = WideCharToMultiByte(CP_UTF8,
                                                   0,
                                                   line,
                                                   -1,
                                                   utf8Line,
                                                   ARRAYSIZE(utf8Line),
                                                   nullptr,
                                                   nullptr);
    if (byteCount <= 1)
    {
        recordWriteFailure(ERROR_NO_UNICODE_TRANSLATION, 0, 0);
        return false;
    }

    const DWORD bytesToWrite = static_cast<DWORD>(byteCount - 1);
    if (bytesWritten_ + bytesToWrite > kMaximumLogBytes)
    {
        const LARGE_INTEGER beginning = {};
        SetFilePointerEx(file_, beginning, nullptr, FILE_BEGIN);
        SetEndOfFile(file_);
        bytesWritten_ = 0;
    }

    DWORD      actualWritten = 0;
    const BOOL ok            = WriteFile(
        file_, utf8Line, bytesToWrite, &actualWritten, nullptr);
    if (!ok || actualWritten != bytesToWrite)
    {
        const DWORD error = ok ? ERROR_WRITE_FAULT : GetLastError();
        recordWriteFailure(error, bytesToWrite, actualWritten);
        return false;
    }

    bytesWritten_ += actualWritten;
    OutputDebugStringW(line);
    return true;
}

}  // namespace yuki::windows
