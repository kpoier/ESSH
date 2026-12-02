#pragma once

#include <windows.h>

#include <memory>
#include <system_error>

namespace essh::platform::windows {

struct HandleCloser {
    void operator()(HANDLE handle) const noexcept
    {
        CloseHandle(handle);
    }
};

using UniqueHandle = std::unique_ptr<void, HandleCloser>;

[[noreturn]] inline void throw_windows_error(const char* operation, DWORD error = GetLastError())
{
    throw std::system_error(static_cast<int>(error), std::system_category(), operation);
}

} // namespace essh::platform::windows
