#include "process.hpp"

#include <windows.h>

#include <array>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

namespace essh::platform::windows {
namespace {

struct HandleCloser {
    void operator()(HANDLE handle) const noexcept
    {
        CloseHandle(handle);
    }
};

using UniqueHandle = std::unique_ptr<void, HandleCloser>;

[[noreturn]] void throw_windows_error(const char* operation, DWORD error = GetLastError())
{
    throw std::system_error(static_cast<int>(error), std::system_category(), operation);
}

std::wstring system_ssh_path()
{
    std::array<wchar_t, MAX_PATH> directory{};
    const auto length = GetSystemDirectoryW(directory.data(), static_cast<UINT>(directory.size()));
    if (length == 0) {
        throw_windows_error("GetSystemDirectoryW");
    }
    if (length >= directory.size()) {
        throw_windows_error("GetSystemDirectoryW", ERROR_INSUFFICIENT_BUFFER);
    }

    return std::wstring(directory.data(), length) + L"\\OpenSSH\\ssh.exe";
}

std::wstring_view command_line_arguments()
{
    const std::wstring_view command_line{GetCommandLineW()};
    bool quoted = false;

    // The program name has its own parsing rules. Preserve the remaining text verbatim.
    for (std::size_t index = 0; index < command_line.size(); ++index) {
        const wchar_t character = command_line[index];
        if (character == L'"') {
            quoted = !quoted;
        } else if (!quoted && (character == L' ' || character == L'\t')) {
            return command_line.substr(index);
        }
    }

    return command_line.substr(command_line.size());
}

UniqueHandle inherit_standard_handle(DWORD standard_handle)
{
    const HANDLE source = GetStdHandle(standard_handle);
    if (source == nullptr || source == INVALID_HANDLE_VALUE) {
        return {};
    }

    const HANDLE current_process = GetCurrentProcess();
    HANDLE duplicate = nullptr;
    if (!DuplicateHandle(current_process, source, current_process, &duplicate, 0, TRUE,
                         DUPLICATE_SAME_ACCESS)) {
        throw_windows_error("DuplicateHandle for SSH standard streams");
    }

    return UniqueHandle(duplicate);
}

BOOL WINAPI keep_waiting_on_interrupt(DWORD event)
{
    // OpenSSH shares this console and receives the event independently.
    return event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT;
}

UniqueHandle start_ssh()
{
    const std::wstring application = system_ssh_path();
    std::wstring command_line = L'"' + application + L'"';
    command_line.append(command_line_arguments());

    const auto standard_input = inherit_standard_handle(STD_INPUT_HANDLE);
    const auto standard_output = inherit_standard_handle(STD_OUTPUT_HANDLE);
    const auto standard_error = inherit_standard_handle(STD_ERROR_HANDLE);

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = standard_input.get();
    startup.hStdOutput = standard_output.get();
    startup.hStdError = standard_error.get();

    PROCESS_INFORMATION process{};
    if (!CreateProcessW(application.c_str(), command_line.data(), nullptr, nullptr, TRUE,
                        0, nullptr, nullptr, &startup, &process)) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
            throw std::runtime_error(
                "Windows OpenSSH Client was not found. Enable OpenSSH Client in Windows Optional Features.");
        }
        throw_windows_error("CreateProcessW for Windows OpenSSH", error);
    }

    const UniqueHandle thread(process.hThread);
    return UniqueHandle(process.hProcess);
}

} // namespace

std::uint32_t run_system_ssh()
{
    if (!SetConsoleCtrlHandler(keep_waiting_on_interrupt, TRUE)) {
        throw_windows_error("SetConsoleCtrlHandler");
    }

    const auto process = start_ssh();
    if (WaitForSingleObject(process.get(), INFINITE) == WAIT_FAILED) {
        throw_windows_error("WaitForSingleObject for Windows OpenSSH");
    }

    DWORD exit_code = 0;
    if (!GetExitCodeProcess(process.get(), &exit_code)) {
        throw_windows_error("GetExitCodeProcess for Windows OpenSSH");
    }

    return exit_code;
}

} // namespace essh::platform::windows
