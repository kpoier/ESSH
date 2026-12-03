#include "process.hpp"
#include "essh_bash_init.hpp"

#include <array>
#include <cstddef>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>

namespace essh::platform::windows {
namespace {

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

UniqueHandle start_process(const std::wstring& application, std::wstring_view arguments,
                           STARTUPINFOW& startup, BOOL inherit_handles, DWORD flags)
{
    std::wstring command_line = L'"' + application + L'"';
    command_line.append(arguments);

    PROCESS_INFORMATION process{};
    if (!CreateProcessW(application.c_str(), command_line.data(), nullptr, nullptr, inherit_handles,
                        flags, nullptr, nullptr, &startup, &process)) {
        throw_windows_error("CreateProcessW", GetLastError());
    }

    const UniqueHandle thread(process.hThread);
    return UniqueHandle(process.hProcess);
}

[[noreturn]] void report_ssh_launch_error(const std::system_error& error)
{
    if (error.code().value() == ERROR_FILE_NOT_FOUND || error.code().value() == ERROR_PATH_NOT_FOUND) {
        throw std::runtime_error(
            "Windows OpenSSH Client was not found. Enable OpenSSH Client in Windows Optional Features.");
    }
    throw;
}

UniqueHandle start_in_pseudoconsole(HPCON pseudoconsole, const std::wstring& application,
                                    std::wstring_view arguments)
{
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    if (size == 0) {
        throw_windows_error("InitializeProcThreadAttributeList size");
    }

    const auto storage = std::make_unique<std::byte[]>(size);
    const auto attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.get());
    if (!InitializeProcThreadAttributeList(attributes, 1, 0, &size)) {
        throw_windows_error("InitializeProcThreadAttributeList");
    }
    const std::unique_ptr<std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>,
                          decltype(&DeleteProcThreadAttributeList)>
        initialized(attributes, DeleteProcThreadAttributeList);

    if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
                                   pseudoconsole, sizeof(pseudoconsole), nullptr, nullptr)) {
        throw_windows_error("UpdateProcThreadAttribute for ConPTY");
    }

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.lpAttributeList = attributes;
    return start_process(application, arguments, startup.StartupInfo, FALSE, EXTENDED_STARTUPINFO_PRESENT);
}

std::wstring current_executable()
{
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (length == 0) {
            throw_windows_error("GetModuleFileNameW for console mode probe");
        }
        if (length < path.size()) {
            path.resize(length);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

std::wstring quote_shell_argument(std::wstring_view value)
{
    std::wstring argument = L"'";
    for (wchar_t character : value) {
        if (character == L'\'') {
            argument += L"'\\''";
        } else {
            argument += character;
        }
    }
    argument += L'\'';
    return argument;
}

std::wstring quote_windows_argument(std::wstring_view value)
{
    std::wstring argument = L"\"";
    std::size_t backslashes = 0;
    for (wchar_t character : value) {
        if (character == L'\\') {
            ++backslashes;
            continue;
        }
        if (character == L'\"') {
            argument.append(backslashes + 1, L'\\');
        }
        argument.append(backslashes, L'\\');
        argument += character;
        backslashes = 0;
    }
    argument.append(backslashes * 2, L'\\');
    argument += L'\"';
    return argument;
}

std::wstring interactive_arguments(std::string_view directory_authority)
{
    constexpr std::wstring_view initialize =
        LR"(exec 9< <(printf '%s' "$1"); ESSH_DIRECTORY_AUTHORITY="$2" exec bash --rcfile /dev/fd/9 -i)";
    const std::wstring authority(directory_authority.begin(), directory_authority.end());
    const auto command = L"exec bash --noprofile --norc -c " + quote_shell_argument(initialize)
                       + L" essh " + quote_shell_argument(essh_bash_init) + L" " + quote_shell_argument(authority);

    std::wstring arguments = L" -t";
    arguments.append(command_line_arguments());
    arguments += L' ';
    arguments += quote_windows_argument(command);
    return arguments;
}

UniqueHandle start_ssh_with_standard_handles()
{
    const auto standard_input = inherit_standard_handle(STD_INPUT_HANDLE);
    const auto standard_output = inherit_standard_handle(STD_OUTPUT_HANDLE);
    const auto standard_error = inherit_standard_handle(STD_ERROR_HANDLE);

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = standard_input.get();
    startup.hStdOutput = standard_output.get();
    startup.hStdError = standard_error.get();

    try {
        return start_process(system_ssh_path(), command_line_arguments(), startup, TRUE, 0);
    } catch (const std::system_error& error) {
        report_ssh_launch_error(error);
    }
}

} // namespace

std::uint32_t run_system_ssh()
{
    if (!SetConsoleCtrlHandler(keep_waiting_on_interrupt, TRUE)) {
        throw_windows_error("SetConsoleCtrlHandler");
    }

    const auto process = start_ssh_with_standard_handles();
    return wait_for_ssh(process.get());
}

UniqueHandle start_ssh_in_pseudoconsole(HPCON pseudoconsole, std::string_view directory_authority)
{
    try {
        return start_in_pseudoconsole(pseudoconsole, system_ssh_path(), interactive_arguments(directory_authority));
    } catch (const std::system_error& error) {
        report_ssh_launch_error(error);
    }
}

UniqueHandle start_console_mode_probe(HPCON pseudoconsole)
{
    std::wstring arguments = L" ";
    arguments.append(console_mode_probe_argument);
    return start_in_pseudoconsole(pseudoconsole, current_executable(), arguments);
}

int run_console_mode_probe()
{
    // The probe shares the SSH console so it can observe mode changes without reading input.
    const HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    constexpr DWORD cooked = ENABLE_PROCESSED_INPUT | ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT;
    constexpr DWORD interactive = ENABLE_WINDOW_INPUT | ENABLE_VIRTUAL_TERMINAL_INPUT;
    DWORD mode = 0;
    while (GetConsoleMode(input, &mode)) {
        if ((mode & (cooked | interactive)) == interactive) {
            return EXIT_SUCCESS;
        }
        Sleep(10);
    }
    return EXIT_FAILURE;
}

std::uint32_t wait_for_ssh(HANDLE process)
{
    if (WaitForSingleObject(process, INFINITE) == WAIT_FAILED) {
        throw_windows_error("WaitForSingleObject for Windows OpenSSH");
    }

    DWORD exit_code = 0;
    if (!GetExitCodeProcess(process, &exit_code)) {
        throw_windows_error("GetExitCodeProcess for Windows OpenSSH");
    }

    return exit_code;
}

} // namespace essh::platform::windows
