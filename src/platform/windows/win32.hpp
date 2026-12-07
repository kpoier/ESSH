#pragma once

#include <windows.h>
#include <objbase.h>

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

inline void check_hresult(HRESULT result, const char* operation)
{
    if (FAILED(result)) {
        throw_windows_error(operation, HRESULT_FACILITY(result) == FACILITY_WIN32
            ? HRESULT_CODE(result) : static_cast<DWORD>(result));
    }
}

class ComApartment {
public:
    ComApartment()
    {
        check_hresult(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE),
                      "Initializing the Windows Shell");
    }

    ~ComApartment() { CoUninitialize(); }
    ComApartment(const ComApartment&) = delete;
    ComApartment& operator=(const ComApartment&) = delete;
};

class ConsoleMode {
public:
    ConsoleMode(HANDLE handle, DWORD previous, DWORD mode) : handle_(handle), previous_(previous)
    {
        if (!SetConsoleMode(handle_, mode)) {
            throw_windows_error("Setting the Windows console mode");
        }
    }

    ~ConsoleMode() { SetConsoleMode(handle_, previous_); }
    ConsoleMode(const ConsoleMode&) = delete;
    ConsoleMode& operator=(const ConsoleMode&) = delete;

private:
    HANDLE handle_;
    DWORD previous_;
};

} // namespace essh::platform::windows
