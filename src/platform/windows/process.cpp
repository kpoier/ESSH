#include "process.hpp"

#include <algorithm>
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

std::wstring system_directory()
{
    std::array<wchar_t, MAX_PATH> directory{};
    const auto length = GetSystemDirectoryW(directory.data(), static_cast<UINT>(directory.size()));
    if (length == 0) {
        throw_windows_error("GetSystemDirectoryW");
    }
    if (length >= directory.size()) {
        throw_windows_error("GetSystemDirectoryW", ERROR_INSUFFICIENT_BUFFER);
    }

    return std::wstring(directory.data(), length);
}

std::wstring system_openssh_path(std::wstring_view executable = L"ssh.exe")
{
    return system_directory() + L"\\OpenSSH\\" + std::wstring(executable);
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
    // The foreground child shares this console and receives the event independently.
    return event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT;
}

class ConsoleInterruptHandler {
public:
    ConsoleInterruptHandler()
    {
        if (!SetConsoleCtrlHandler(keep_waiting_on_interrupt, TRUE)) {
            throw_windows_error("Registering the console interrupt handler");
        }
    }

    ~ConsoleInterruptHandler() { SetConsoleCtrlHandler(keep_waiting_on_interrupt, FALSE); }
    ConsoleInterruptHandler(const ConsoleInterruptHandler&) = delete;
    ConsoleInterruptHandler& operator=(const ConsoleInterruptHandler&) = delete;
};

UniqueHandle start_process(const std::wstring& application, std::wstring_view arguments,
                           STARTUPINFOW& startup, BOOL inherit_handles, DWORD flags, HANDLE job = nullptr)
{
    std::wstring command_line = L'"' + application + L'"';
    command_line.append(arguments);

    PROCESS_INFORMATION process{};
    if (!CreateProcessW(application.c_str(), command_line.data(), nullptr, nullptr, inherit_handles,
                        flags, nullptr, nullptr, &startup, &process)) {
        throw_windows_error("CreateProcessW", GetLastError());
    }

    const UniqueHandle thread(process.hThread);
    UniqueHandle child(process.hProcess);
    if (job != nullptr
        && (!AssignProcessToJobObject(job, child.get()) || ResumeThread(thread.get()) == DWORD(-1))) {
        const DWORD error = GetLastError();
        TerminateProcess(child.get(), EXIT_FAILURE);
        throw_windows_error("Starting the child process in its job", error);
    }
    return child;
}

void append_argument(std::wstring& arguments, std::wstring_view value)
{
    arguments += L" \"";
    std::size_t backslashes = 0;
    for (const wchar_t character : value) {
        if (character == L'\\') {
            ++backslashes;
            continue;
        }
        arguments.append(character == L'"' ? backslashes * 2 + 1 : backslashes, L'\\');
        arguments += character;
        backslashes = 0;
    }
    arguments.append(backslashes * 2, L'\\');
    arguments += L'"';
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
        return start_process(system_openssh_path(), command_line_arguments(), startup, TRUE, 0);
    } catch (const std::system_error& error) {
        report_ssh_launch_error(error);
    }
}

UniqueHandle transfer_job()
{
    UniqueHandle job(CreateJobObjectW(nullptr, nullptr));
    if (!job) {
        throw_windows_error("CreateJobObjectW for OpenSSH");
    }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
        throw_windows_error("SetInformationJobObject for OpenSSH");
    }
    return job;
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

void run_local_command_prompt(std::stop_token stop)
{
    if (stop.stop_requested()) {
        return;
    }
    const auto input = inherit_standard_handle(STD_INPUT_HANDLE);
    const auto output = inherit_standard_handle(STD_OUTPUT_HANDLE);
    const auto error = inherit_standard_handle(STD_ERROR_HANDLE);
    DWORD input_mode = 0;
    DWORD output_mode = 0;
    if (!GetConsoleMode(input.get(), &input_mode) || !GetConsoleMode(output.get(), &output_mode)) {
        throw_windows_error("Reading the local command prompt's console mode");
    }

    const ConsoleInterruptHandler interrupts;
    constexpr DWORD cooked_input = ENABLE_PROCESSED_INPUT | ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT;
    const ConsoleMode cooked(input.get(), input_mode, (input_mode & ~ENABLE_VIRTUAL_TERMINAL_INPUT) | cooked_input);
    const ConsoleMode local_output(output.get(), output_mode, output_mode & ~DISABLE_NEWLINE_AUTO_RETURN);

    // Keep programs deliberately started from cmd alive after a normal exit. If SSH closes while
    // cmd has the console, end that foreground session so the ESSH input worker can finish.
    const UniqueHandle job(CreateJobObjectW(nullptr, nullptr));
    if (!job) {
        throw_windows_error("Creating the local command prompt job");
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = input.get();
    startup.hStdOutput = output.get();
    startup.hStdError = error.get();
    const auto process = start_process(system_directory() + L"\\cmd.exe", L" /d /k prompt [ESSH local] $P$G",
                                       startup, TRUE, CREATE_SUSPENDED, job.get());
    while (!stop.stop_requested()) {
        const DWORD status = WaitForSingleObject(process.get(), 50);
        if (status == WAIT_OBJECT_0) {
            return;
        }
        if (status == WAIT_FAILED) {
            const DWORD failure = GetLastError();
            TerminateJobObject(job.get(), ERROR_CANCELLED);
            throw_windows_error("Waiting for the local command prompt", failure);
        }
    }
    if (WaitForSingleObject(process.get(), 0) == WAIT_TIMEOUT) {
        if (!TerminateJobObject(job.get(), ERROR_CANCELLED)) {
            throw_windows_error("Closing the local command prompt");
        }
        (void)wait_for_ssh(process.get());
    }
}

UniqueHandle start_ssh_in_pseudoconsole(HPCON pseudoconsole)
{
    try {
        return start_in_pseudoconsole(pseudoconsole, system_openssh_path(), command_line_arguments());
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

ScpResult run_system_scp(std::span<const std::wstring> options, std::wstring_view source,
                         std::wstring_view destination, std::stop_token stop,
                         const std::function<bool()>& cancel_download)
{
    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    HANDLE read_pipe = nullptr;
    HANDLE write_pipe = nullptr;
    if (!CreatePipe(&read_pipe, &write_pipe, &security, 0)) {
        throw_windows_error("CreatePipe for SCP diagnostics");
    }
    const UniqueHandle diagnostics(read_pipe);
    UniqueHandle child_output(write_pipe);
    if (!SetHandleInformation(diagnostics.get(), HANDLE_FLAG_INHERIT, 0)) {
        throw_windows_error("SetHandleInformation for SCP diagnostics");
    }
    const HANDLE null_input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                          &security, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (null_input == INVALID_HANDLE_VALUE) {
        throw_windows_error("Opening NUL for SCP input");
    }
    const UniqueHandle child_input(null_input);
    // SCP only enables its live progress meter when standard output is a terminal.
    const auto progress_output = cancel_download ? inherit_standard_handle(STD_OUTPUT_HANDLE) : UniqueHandle{};

    const auto job = transfer_job();

    std::wstring arguments = L" -s -B -oControlMaster=no -oControlPath=none -oSessionType=subsystem"
                             L" -oForkAfterAuthentication=no -oStdinNull=no -oTunnel=no -S";
    append_argument(arguments, system_openssh_path());
    for (const auto& option : options) {
        append_argument(arguments, option);
    }
    arguments += L" -oConnectTimeout=10 -oServerAliveInterval=5 -oServerAliveCountMax=2 --";
    append_argument(arguments, source);
    append_argument(arguments, destination);

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = child_input.get();
    startup.hStdOutput = progress_output ? progress_output.get() : child_output.get();
    startup.hStdError = child_output.get();
    const auto process = start_process(system_openssh_path(L"scp.exe"), arguments, startup, TRUE,
                                       CREATE_SUSPENDED | (progress_output ? 0 : CREATE_NO_WINDOW), job.get());
    child_output.reset();

    ScpResult result{ERROR_CANCELLED, {}};
    std::array<char, 4096> buffer{};
    constexpr std::size_t diagnostics_limit = 8192;
    bool finished = false;
    while (!stop.stop_requested()) {
        if (!finished && cancel_download && cancel_download()) {
            break;
        }
        DWORD available = 0;
        if (!PeekNamedPipe(diagnostics.get(), nullptr, 0, nullptr, &available, nullptr)
            && GetLastError() != ERROR_BROKEN_PIPE) {
            throw_windows_error("Reading SCP diagnostics");
        }
        if (available != 0) {
            DWORD count = 0;
            if (!ReadFile(diagnostics.get(), buffer.data(), std::min(available, static_cast<DWORD>(buffer.size())),
                          &count, nullptr)) {
                throw_windows_error("Reading SCP diagnostics");
            }
            result.diagnostics.append(buffer.data(), count);
            if (result.diagnostics.size() > diagnostics_limit) {
                result.diagnostics.erase(0, result.diagnostics.size() - diagnostics_limit);
            }
        } else if (finished) {
            result.exit_code = wait_for_ssh(process.get());
            break;
        } else {
            const DWORD status = WaitForSingleObject(process.get(), 40);
            if (status == WAIT_FAILED) {
                throw_windows_error("Waiting for SCP");
            }
            finished = status == WAIT_OBJECT_0;
        }
    }
    if (result.exit_code == ERROR_CANCELLED && !finished) {
        if (!TerminateJobObject(job.get(), ERROR_CANCELLED)) {
            throw_windows_error("Cancelling SCP");
        }
        (void)wait_for_ssh(process.get());
    }
    return result;
}

SftpSubsystem start_sftp_subsystem(std::span<const std::wstring> options, std::wstring_view host)
{
    SftpSubsystem sftp;
    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    HANDLE reader = nullptr;
    HANDLE writer = nullptr;
    if (!CreatePipe(&reader, &writer, &security, 64 * 1024)) {
        throw_windows_error("Creating the SFTP request pipe");
    }
    const UniqueHandle child_input(reader);
    sftp.input.reset(writer);
    if (!CreatePipe(&reader, &writer, &security, 64 * 1024)) {
        throw_windows_error("Creating the SFTP response pipe");
    }
    sftp.output.reset(reader);
    const UniqueHandle child_output(writer);
    if (!SetHandleInformation(sftp.input.get(), HANDLE_FLAG_INHERIT, 0)
        || !SetHandleInformation(sftp.output.get(), HANDLE_FLAG_INHERIT, 0)) {
        throw_windows_error("Isolating the SFTP protocol pipes");
    }
    const HANDLE null_error = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                          &security, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (null_error == INVALID_HANDLE_VALUE) {
        throw_windows_error("Opening NUL for SFTP diagnostics");
    }
    const UniqueHandle child_error(null_error);
    sftp.job = transfer_job();

    std::wstring arguments = L" -s -oBatchMode=yes -oRequestTTY=no -oControlMaster=no -oControlPath=none"
                             L" -oSessionType=subsystem -oForkAfterAuthentication=no -oStdinNull=no"
                             L" -oPermitLocalCommand=no -oClearAllForwardings=yes -oTunnel=no";
    for (const auto& option : options) {
        append_argument(arguments, option);
    }
    arguments += L" -oConnectTimeout=10 --";
    if (host.starts_with(L'[') && host.ends_with(L']')) {
        host = host.substr(1, host.size() - 2);
    }
    append_argument(arguments, host);
    append_argument(arguments, L"sftp");
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = child_input.get();
    startup.hStdOutput = child_output.get();
    startup.hStdError = child_error.get();
    sftp.process = start_process(system_openssh_path(), arguments, startup, TRUE,
                                 CREATE_NO_WINDOW | CREATE_SUSPENDED, sftp.job.get());
    return sftp;
}

} // namespace essh::platform::windows
