#include "terminal.hpp"

#include "../../escape_input.hpp"
#include "../../remote_directory.hpp"
#include "process.hpp"

#include <array>
#include <cstring>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace essh::platform::windows {
namespace {

constexpr DWORD input_chunk_size = 256;
constexpr DWORD input_utf8_capacity = (input_chunk_size + 1) * 3;
constexpr DWORD output_chunk_size = 4096;
constexpr DWORD output_buffer_size = output_chunk_size + 3;

std::string make_directory_authority()
{
    constexpr std::string_view hex = "0123456789abcdef";
    std::random_device random;
    std::string authority = "essh-";
    for (int part = 0; part < 4; ++part) {
        const auto bits = random();
        for (int shift = 28; shift >= 0; shift -= 4) {
            authority += hex[(bits >> shift) & 0x0f];
        }
    }
    return authority;
}

class TerminalOutput {
public:
    explicit TerminalOutput(HANDLE console) : console_(console) {}
    DWORD write(std::string_view text);
    void note_input();
    DWORD receive_report(const DirectoryReport& report);
    DWORD handle_local_command(LocalCommand command, HANDLE pipe, std::stop_token stop);
    DWORD expire_directory_query();
    const std::string& directory_authority() const { return directory_authority_; }

private:
    HANDLE console_;
    std::mutex mutex_;
    const std::string directory_authority_ = make_directory_authority();
    DirectoryQuery directory_query_;
};

class ConsoleMode {
public:
    ConsoleMode(HANDLE handle, DWORD previous, DWORD mode) : handle_(handle), previous_(previous)
    {
        if (!SetConsoleMode(handle_, mode)) {
            throw_windows_error("SetConsoleMode for ConPTY");
        }
    }

    ~ConsoleMode() { SetConsoleMode(handle_, previous_); }
    ConsoleMode(const ConsoleMode&) = delete;
    ConsoleMode& operator=(const ConsoleMode&) = delete;

private:
    HANDLE handle_;
    DWORD previous_;
};

struct Pipe {
    UniqueHandle read;
    UniqueHandle write;
};

Pipe make_pipe()
{
    HANDLE read = nullptr;
    HANDLE write = nullptr;
    if (!CreatePipe(&read, &write, nullptr, 0)) {
        throw_windows_error("CreatePipe for ConPTY");
    }
    return {UniqueHandle(read), UniqueHandle(write)};
}

struct PseudoconsoleCloser {
    void operator()(HPCON handle) const noexcept { ClosePseudoConsole(handle); }
};

void check_pseudoconsole_result(HRESULT result, const char* operation)
{
    if (FAILED(result)) {
        const auto error = HRESULT_FACILITY(result) == FACILITY_WIN32 ? HRESULT_CODE(result) : result;
        throw_windows_error(operation, static_cast<DWORD>(error));
    }
}

COORD window_size(HANDLE output)
{
    CONSOLE_SCREEN_BUFFER_INFO information{};
    if (!GetConsoleScreenBufferInfo(output, &information)) {
        throw_windows_error("GetConsoleScreenBufferInfo for ConPTY");
    }
    const auto& window = information.srWindow;
    return {static_cast<SHORT>(window.Right - window.Left + 1),
            static_cast<SHORT>(window.Bottom - window.Top + 1)};
}

bool pipe_closed(DWORD error)
{
    return error == ERROR_BROKEN_PIPE || error == ERROR_NO_DATA || error == ERROR_HANDLE_EOF;
}

DWORD write_ssh_input(HANDLE pipe, std::string_view remaining, std::stop_token stop)
{
    while (!remaining.empty() && !stop.stop_requested()) {
        DWORD written = 0;
        if (!WriteFile(pipe, remaining.data(), static_cast<DWORD>(remaining.size()), &written, nullptr)) {
            return GetLastError();
        }
        if (written == 0) {
            return ERROR_WRITE_FAULT;
        }
        remaining.remove_prefix(written);
    }
    return ERROR_SUCCESS;
}

DWORD dispatch_terminal_input(HANDLE pipe, TerminalOutput& output, const EscapeInputResult& input,
                              std::stop_token stop)
{
    if (input.forwarded_keystroke) {
        output.note_input();
    }
    const DWORD input_error = write_ssh_input(pipe, input.forwarded, stop);
    if (input_error != ERROR_SUCCESS) {
        return input_error;
    }
    for (const auto command : input.commands) {
        if (stop.stop_requested()) {
            break;
        }
        const DWORD output_error = output.handle_local_command(command, pipe, stop);
        if (output_error != ERROR_SUCCESS) {
            return output_error;
        }
    }
    return ERROR_SUCCESS;
}

DWORD forward_input(HANDLE console, HANDLE pipe, TerminalOutput& output, HANDLE mode_probe,
                    std::stop_token stop)
{
    std::array<wchar_t, input_chunk_size + 1> wide{};
    std::array<char, input_utf8_capacity> utf8{};
    DWORD pending = 0;
    EscapeInput escape_input;
    EscapeInputResult input;
    input.forwarded.reserve(input_utf8_capacity);

    while (!stop.stop_requested()) {
        input.forwarded.clear();
        input.commands.clear();
        input.forwarded_keystroke = false;
        if (escape_input.has_partial_key_sequence()) {
            // A standalone Escape must still reach programs such as Vim promptly.
            const DWORD ready = WaitForSingleObject(console, 20);
            if (ready == WAIT_FAILED) {
                return stop.stop_requested() ? ERROR_SUCCESS : GetLastError();
            }
            if (ready == WAIT_TIMEOUT) {
                escape_input.flush_partial_key_sequence(input);
                const DWORD error = dispatch_terminal_input(pipe, output, input, stop);
                if (error != ERROR_SUCCESS) {
                    return stop.stop_requested() || pipe_closed(error) ? ERROR_SUCCESS : error;
                }
                continue;
            }
        }
        DWORD count = 0;
        if (!ReadConsoleW(console, wide.data() + pending, input_chunk_size, &count, nullptr)) {
            const DWORD error = GetLastError();
            return stop.stop_requested() ? ERROR_SUCCESS : error;
        }
        if (count == 0 || stop.stop_requested()) {
            break;
        }

        count += pending;
        const wchar_t last = wide[count - 1];
        pending = last >= 0xd800 && last <= 0xdbff ? 1 : 0;
        const auto complete = static_cast<int>(count - pending);
        if (complete != 0) {
            const int length = WideCharToMultiByte(CP_UTF8, 0, wide.data(), complete, utf8.data(),
                                                   static_cast<int>(utf8.size()), nullptr, nullptr);
            if (length == 0) {
                return GetLastError();
            }
            // Give a mode change just before the first prompt a chance to reach the probe.
            if (mode_probe != nullptr && WaitForSingleObject(mode_probe, 20) == WAIT_OBJECT_0) {
                DWORD exit_code = 0;
                if (GetExitCodeProcess(mode_probe, &exit_code) && exit_code == 0) {
                    escape_input.enable_shortcuts();
                }
                mode_probe = nullptr;
            }
            escape_input.append({utf8.data(), static_cast<std::size_t>(length)}, input);
            const DWORD error = dispatch_terminal_input(pipe, output, input, stop);
            if (error != ERROR_SUCCESS) {
                return stop.stop_requested() || pipe_closed(error) ? ERROR_SUCCESS : error;
            }
        }
        if (pending != 0) {
            wide.front() = last;
        }
    }

    return ERROR_SUCCESS;
}

std::size_t complete_utf8_prefix(std::string_view text)
{
    if (text.empty()) {
        return 0;
    }

    auto start = text.size() - 1;
    while (start != 0 && (static_cast<unsigned char>(text[start]) & 0xc0) == 0x80) {
        --start;
    }
    const auto lead = static_cast<unsigned char>(text[start]);
    const std::size_t width = lead >= 0xf0 && lead <= 0xf4 ? 4
                            : lead >= 0xe0 && lead <= 0xef ? 3
                            : lead >= 0xc2 && lead <= 0xdf ? 2 : 1;
    return text.size() - start < width ? start : text.size();
}

DWORD TerminalOutput::write(std::string_view utf8)
{
    if (utf8.empty()) {
        return ERROR_SUCCESS;
    }

    std::array<wchar_t, output_buffer_size> wide{};
    const std::lock_guard lock(mutex_);
    while (!utf8.empty()) {
        const auto bytes = utf8.size() <= wide.size() ? utf8.size()
                                                    : complete_utf8_prefix(utf8.substr(0, wide.size()));
        const int length = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(bytes),
                                               wide.data(), static_cast<int>(wide.size()));
        if (length == 0) {
            return GetLastError();
        }
        std::wstring_view remaining(wide.data(), static_cast<std::size_t>(length));
        while (!remaining.empty()) {
            DWORD written = 0;
            if (!WriteConsoleW(console_, remaining.data(), static_cast<DWORD>(remaining.size()), &written, nullptr)) {
                return GetLastError();
            }
            if (written == 0) {
                return ERROR_WRITE_FAULT;
            }
            remaining.remove_prefix(written);
        }
        utf8.remove_prefix(bytes);
    }
    return ERROR_SUCCESS;
}

void TerminalOutput::note_input()
{
    const std::lock_guard lock(mutex_);
    directory_query_.note_input();
}

DWORD TerminalOutput::receive_report(const DirectoryReport& report)
{
    if (report.authority != directory_authority_) {
        return ERROR_SUCCESS;
    }
    std::optional<std::string_view> directory;
    {
        const std::lock_guard lock(mutex_);
        directory = directory_query_.receive(report.path);
    }
    if (!directory) {
        return ERROR_SUCCESS;
    }
    if (directory->empty()) {
        return write("\r\nESSH remote directory: unavailable\r\n\r\n");
    }
    return write("\r\nESSH remote directory: " + display_remote_directory(*directory) + "\r\n\r\n");
}

DWORD TerminalOutput::handle_local_command(LocalCommand command, HANDLE pipe, std::stop_token stop)
{
    if (command == LocalCommand::help) {
        return write("\r\nESSH local commands\r\n"
                     "  ~h  Show ESSH help\r\n"
                     "  ~p  Show remote directory\r\n"
                     "  ~?  Show OpenSSH help\r\n\r\n");
    }

    DirectoryQuery::Request request;
    {
        const std::lock_guard lock(mutex_);
        request = directory_query_.start(DirectoryQuery::Clock::now());
    }
    switch (request) {
    case DirectoryQuery::Request::send:
        // The Bash Readline binding replies without inserting a command into the line.
        return write_ssh_input(pipe, "\x18\x07", stop);
    case DirectoryQuery::Request::awaiting_prompt:
        return write("\r\nESSH remote directory: wait for the Bash prompt\r\n\r\n");
    case DirectoryQuery::Request::pending:
        return write("\r\nESSH remote directory: previous request still pending\r\n\r\n");
    }
    return ERROR_INVALID_DATA;
}

DWORD TerminalOutput::expire_directory_query()
{
    bool expired = false;
    {
        const std::lock_guard lock(mutex_);
        expired = directory_query_.expire(DirectoryQuery::Clock::now());
    }
    return expired ? write("\r\nESSH remote directory: query timed out\r\n\r\n") : ERROR_SUCCESS;
}

DWORD forward_output(HANDLE pipe, TerminalOutput& output)
{
    std::array<char, output_buffer_size> utf8{};
    std::size_t pending = 0;
    DirectoryReports reports;
    DirectoryReportResult result;
    result.visible.reserve(output_buffer_size);

    const auto write_result = [&] {
        for (const auto& report : result.reports) {
            const DWORD error = output.receive_report(report);
            if (error != ERROR_SUCCESS) {
                return error;
            }
        }
        result.reports.clear();
        const DWORD error = output.write(result.visible);
        result.visible.clear();
        return error;
    };

    for (;;) {
        DWORD count = 0;
        if (!ReadFile(pipe, utf8.data() + pending, output_chunk_size, &count, nullptr)) {
            const DWORD error = GetLastError();
            if (!pipe_closed(error)) {
                return error;
            }
        }
        if (count == 0) {
            reports.append({utf8.data(), pending}, result);
            reports.finish(result);
            return write_result();
        }

        // Pipe reads can end inside a UTF-8 character. Carry those bytes into the next read.
        const std::string_view buffer(utf8.data(), pending + count);
        const auto complete = complete_utf8_prefix(buffer);
        reports.append(buffer.substr(0, complete), result);
        const DWORD error = write_result();
        if (error != ERROR_SUCCESS) {
            return error;
        }
        pending = buffer.size() - complete;
        std::memmove(utf8.data(), utf8.data() + complete, pending);
    }
}

class TerminalSession {
public:
    TerminalSession(COORD size, HANDLE console_output)
        : input_pipe_(make_pipe()), output_pipe_(make_pipe()), size_(size), terminal_output_(console_output)
    {
        HPCON pseudoconsole = nullptr;
        check_pseudoconsole_result(CreatePseudoConsole(size_, input_pipe_.read.get(), output_pipe_.write.get(),
                                                       0, &pseudoconsole), "CreatePseudoConsole");
        pseudoconsole_.reset(pseudoconsole);
        input_pipe_.read.reset();
        output_pipe_.write.reset();
    }

    ~TerminalSession() { shutdown(); }

    std::uint32_t run(HANDLE console_input, HANDLE console_output)
    {
        output_ = std::jthread([this, pipe = std::move(output_pipe_.read)] {
            output_error_ = forward_output(pipe.get(), terminal_output_);
        });
        auto probe = start_console_mode_probe(pseudoconsole_.get());
        const auto process = start_ssh_in_pseudoconsole(pseudoconsole_.get(), terminal_output_.directory_authority());
        input_ = std::jthread([this, console_input, probe = std::move(probe)](std::stop_token stop) {
            input_error_ = forward_input(console_input, input_pipe_.write.get(), terminal_output_, probe.get(), stop);
        });

        const std::array handles{process.get(), input_.native_handle(), output_.native_handle()};
        for (;;) {
            const DWORD result = WaitForMultipleObjects(static_cast<DWORD>(handles.size()), handles.data(), FALSE, 100);
            if (result == WAIT_FAILED) {
                throw_windows_error("WaitForMultipleObjects for ConPTY");
            }
            if (result != WAIT_TIMEOUT) {
                break;
            }
            resize(console_output);
            const DWORD query_error = terminal_output_.expire_directory_query();
            if (query_error != ERROR_SUCCESS) {
                throw_windows_error("Displaying directory query status", query_error);
            }
        }

        shutdown();
        if (input_error_ != ERROR_SUCCESS) {
            throw_windows_error("Forwarding terminal input", input_error_);
        }
        if (output_error_ != ERROR_SUCCESS) {
            throw_windows_error("Forwarding terminal output", output_error_);
        }
        return wait_for_ssh(process.get());
    }

private:
    void resize(HANDLE output)
    {
        const COORD current = window_size(output);
        if (current.X != size_.X || current.Y != size_.Y) {
            check_pseudoconsole_result(ResizePseudoConsole(pseudoconsole_.get(), current), "ResizePseudoConsole");
            size_ = current;
        }
    }

    void shutdown() noexcept
    {
        if (input_.joinable()) {
            input_.request_stop();
            const HANDLE worker = input_.native_handle();
            // A stop can arrive just before a blocking read or write starts.
            while (WaitForSingleObject(worker, 20) == WAIT_TIMEOUT) {
                CancelSynchronousIo(worker);
            }
            input_.join();
        }
        input_pipe_.write.reset();
        output_pipe_.read.reset();
        // The output worker drains final bytes while closing the pseudoconsole.
        pseudoconsole_.reset();
        if (output_.joinable()) {
            output_.join();
        }
    }

    Pipe input_pipe_;
    Pipe output_pipe_;
    COORD size_;
    TerminalOutput terminal_output_;
    std::unique_ptr<void, PseudoconsoleCloser> pseudoconsole_;
    std::jthread input_;
    std::jthread output_;
    DWORD input_error_ = ERROR_SUCCESS;
    DWORD output_error_ = ERROR_SUCCESS;
};

} // namespace

std::uint32_t run_interactive_ssh()
{
    const HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    const HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    const HANDLE error = GetStdHandle(STD_ERROR_HANDLE);
    DWORD input_mode = 0;
    DWORD output_mode = 0;
    DWORD error_mode = 0;
    if (!GetConsoleMode(input, &input_mode) || !GetConsoleMode(output, &output_mode)
        || !GetConsoleMode(error, &error_mode)) {
        return run_system_ssh();
    }

    constexpr DWORD input_flags_to_clear = ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT
                                         | ENABLE_WINDOW_INPUT | ENABLE_QUICK_EDIT_MODE | ENABLE_MOUSE_INPUT;
    const ConsoleMode raw_input(input, input_mode, (input_mode & ~input_flags_to_clear)
                                                   | ENABLE_EXTENDED_FLAGS | ENABLE_VIRTUAL_TERMINAL_INPUT);
    const ConsoleMode vt_output(output, output_mode, output_mode | ENABLE_PROCESSED_OUTPUT
                                                                 | ENABLE_VIRTUAL_TERMINAL_PROCESSING
                                                                 | DISABLE_NEWLINE_AUTO_RETURN);
    TerminalSession terminal(window_size(output), output);
    return terminal.run(input, output);
}

} // namespace essh::platform::windows
