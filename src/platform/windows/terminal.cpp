#include "terminal.hpp"

#include "../../escape_input.hpp"
#include "../../remote_directory.hpp"
#include "essh_bash_query.hpp"
#include "file_picker.hpp"
#include "known_folders.hpp"
#include "process.hpp"
#include "transfer.hpp"

#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstring>
#include <exception>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace essh::platform::windows {
namespace {

constexpr DWORD input_chunk_size = 256;
constexpr DWORD input_utf8_capacity = (input_chunk_size + 1) * 3;
constexpr DWORD output_chunk_size = 4096;
constexpr DWORD output_buffer_size = output_chunk_size + 3;
constexpr std::size_t buffered_query_limit = 64 * 1024;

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

std::string directory_query_command(std::string_view authority, std::string_view request)
{
    std::string command = " (__essh_authority='" + std::string(authority) + "'; __essh_request='"
                        + std::string(request) + "'; builtin eval $'";
    for (const char byte : std::string_view(essh_bash_query)) {
        switch (byte) {
        case '\n': command += "\\n"; break;
        case '\\': command += "\\\\"; break;
        case '\'': command += "\\'"; break;
        default: command += byte; break;
        }
    }
    command += "')\r";
    return command;
}

class TerminalOutput {
public:
    explicit TerminalOutput(HANDLE console) : console_(console) {}
    DWORD write(std::string_view text);
    DWORD write_transfer_prompt(std::string_view prompt);
    DWORD write_local_line(std::wstring_view text, std::size_t cursor);
    void begin_local_input();
    DWORD end_local_input(bool& refresh_prompt);
    DWORD write_remote(std::string_view text);
    DWORD note_input();
    DWORD receive_report(const DirectoryReport& report);
    DWORD handle_local_command(LocalCommand command, HANDLE pipe, std::stop_token stop);
    std::optional<std::string> query_transfer_directory(HANDLE pipe, std::stop_token stop,
                                                        bool* refresh_local_prompt = nullptr);
    DWORD expire_directory_query();
    DWORD finish_remote();
    const std::string& directory_authority() const { return directory_authority_; }

private:
    DWORD write_locked(std::string_view text);
    DWORD display_remote_locked(std::string_view text);
    DWORD write_wide_locked(std::wstring_view text);
    DWORD write_help();
    DWORD cancel_query_locked();
    DWORD finish_echo_tail_locked();
    DirectoryQuery::Request start_directory_query_locked(std::string& command);
    bool at_bash_prompt() const;

    HANDLE console_;
    std::mutex mutex_;
    const std::string directory_authority_ = make_directory_authority();
    DirectoryQuery directory_query_;
    std::condition_variable_any directory_arrived_;
    bool transfer_query_ = false;
    bool defer_remote_output_ = false;
    bool local_input_started_at_prompt_ = false;
    std::string deferred_remote_output_;
    std::optional<std::string> transfer_directory_;
    std::uint64_t request_number_ = 0;
    std::string expected_response_;
    std::string buffered_query_output_;
    std::string submitted_query_;
    DirectoryEchoTail echo_tail_;
    std::optional<DirectoryQuery::Clock::time_point> echo_tail_deadline_;
};

bool high_surrogate(wchar_t character)
{
    return character >= 0xd800 && character <= 0xdbff;
}

bool low_surrogate(wchar_t character)
{
    return character >= 0xdc00 && character <= 0xdfff;
}

class ConsoleInput {
public:
    explicit ConsoleInput(HANDLE console) : console_(console) {}

    std::wstring_view buffered() const { return {buffer_.data() + first_, end_ - first_}; }
    void consume(std::size_t count) { first_ += count; }
    DWORD wait_for_input(DWORD timeout) const { return WaitForSingleObject(console_, timeout); }
    DWORD fill(std::stop_token stop);
    bool poll_cancel(LocalLineInput& keys, bool preserve_input = false);
    void discard();

private:
    HANDLE console_;
    std::array<wchar_t, input_chunk_size + 1> buffer_{};
    std::size_t first_ = 0;
    std::size_t end_ = 0;
    wchar_t pending_high_ = 0;
};

DWORD ConsoleInput::fill(std::stop_token stop)
{
    while (buffered().empty() && !stop.stop_requested()) {
        first_ = end_ = 0;
        const DWORD prefix = pending_high_ != 0 ? 1 : 0;
        buffer_.front() = std::exchange(pending_high_, L'\0');
        DWORD count = 0;
        if (!ReadConsoleW(console_, buffer_.data() + prefix, input_chunk_size, &count, nullptr)) {
            return stop.stop_requested() ? ERROR_SUCCESS : GetLastError();
        }
        if (count == 0) {
            break;
        }
        end_ = prefix + count;
        if (high_surrogate(buffer_[end_ - 1])) {
            pending_high_ = buffer_[--end_];
        }
    }
    return ERROR_SUCCESS;
}

void ConsoleInput::discard()
{
    first_ = end_ = 0;
    pending_high_ = 0;
    FlushConsoleInputBuffer(console_);
}

bool ConsoleInput::poll_cancel(LocalLineInput& keys, bool preserve_input)
{
    const auto interrupt = [&keys](wchar_t character) {
        const auto result = keys.append(character);
        if (result == LocalLineInput::Result::changed) {
            keys.take_line();
        }
        return result == LocalLineInput::Result::cancelled;
    };
    const auto pending = buffered();
    if (!preserve_input) {
        consume(pending.size());
    }
    if (std::ranges::any_of(pending, interrupt)) {
        return true;
    }

    // Reading input records is nonblocking when only modifier or key-up events are queued.
    DWORD available = 0;
    if (!GetNumberOfConsoleInputEvents(console_, &available)) {
        throw_windows_error("Checking for transfer cancellation");
    }
    if (available == 0) {
        return false;
    }
    std::array<INPUT_RECORD, input_chunk_size> events{};
    DWORD count = 0;
    const auto length = std::min(available, input_chunk_size);
    const BOOL read = preserve_input ? PeekConsoleInputW(console_, events.data(), length, &count)
                                     : ReadConsoleInputW(console_, events.data(), length, &count);
    if (!read) {
        throw_windows_error("Reading transfer cancellation");
    }
    for (DWORD index = 0; index < count; ++index) {
        const auto& event = events[index];
        if (event.EventType != KEY_EVENT || !event.Event.KeyEvent.bKeyDown) {
            continue;
        }
        const auto& key = event.Event.KeyEvent;
        constexpr DWORD control = LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED;
        constexpr DWORD alt = LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED;
        const bool control_c = key.wVirtualKeyCode == 'C' && (key.dwControlKeyState & control)
            && !(key.dwControlKeyState & alt);
        if (control_c || interrupt(key.uChar.UnicodeChar)) {
            return true;
        }
    }
    return false;
}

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
        const DWORD error = output.note_input();
        if (error != ERROR_SUCCESS) {
            return error;
        }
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

std::optional<std::wstring> read_local_line(ConsoleInput& console, LocalLineInput& line, TerminalOutput& output,
                                           std::string_view prompt, const CompletePath& complete,
                                           bool& refresh_local_prompt, std::stop_token stop)
{
    if (stop.stop_requested()) {
        return std::nullopt;
    }
    if (const DWORD error = output.write_transfer_prompt(prompt); error != ERROR_SUCCESS) {
        throw_windows_error("Displaying the local transfer prompt", error);
    }
    bool list_matches = false;
    while (!stop.stop_requested()) {
        if (const DWORD error = console.fill(stop); error != ERROR_SUCCESS) {
            throw_windows_error("Reading local transfer input", error);
        }
        const auto buffered = console.buffered();
        if (buffered.empty() || stop.stop_requested()) {
            return std::nullopt;
        }
        auto result = LocalLineInput::Result::unchanged;
        bool changed = false;
        std::size_t consumed = 0;
        for (const wchar_t character : buffered) {
            ++consumed;
            result = line.append(character);
            if (result == LocalLineInput::Result::cancelled || result == LocalLineInput::Result::submitted
                || result == LocalLineInput::Result::browse || (result == LocalLineInput::Result::complete && complete)) {
                break;
            }
            changed |= result == LocalLineInput::Result::changed;
        }
        console.consume(consumed);
        if (changed) {
            list_matches = false;
        }
        if (result == LocalLineInput::Result::complete && complete) {
            refresh_local_prompt = false;
            auto completion = complete(line.text(), line.cursor(), list_matches);
            if (stop.stop_requested()) {
                return std::nullopt;
            }
            if (completion) {
                list_matches = completion->multiple_matches;
                if (!line.insert_completion(completion->suffix)) {
                    completion->message = "ESSH: The completed path is too long.\r\n";
                }
                if (refresh_local_prompt || !completion->message.empty()) {
                    const auto label = prompt.starts_with("\r\n") ? prompt.substr(2) : prompt;
                    const auto redraw = "\r\n" + completion->message + std::string(label);
                    if (const DWORD error = output.write_transfer_prompt(redraw); error != ERROR_SUCCESS) {
                        throw_windows_error("Refreshing the remote path prompt", error);
                    }
                }
                changed = true;
            } else {
                result = LocalLineInput::Result::cancelled;
            }
        }
        if (changed || result == LocalLineInput::Result::submitted) {
            const auto cursor = result == LocalLineInput::Result::submitted ? line.text().size() : line.cursor();
            if (const DWORD error = output.write_local_line(line.text(), cursor); error != ERROR_SUCCESS) {
                throw_windows_error("Displaying local transfer input", error);
            }
        }
        if (result == LocalLineInput::Result::cancelled || result == LocalLineInput::Result::submitted
            || result == LocalLineInput::Result::browse) {
            if (const DWORD error = output.write("\r\n"); error != ERROR_SUCCESS) {
                throw_windows_error("Finishing local transfer input", error);
            }
            if (result == LocalLineInput::Result::browse) {
                auto selected = choose_upload_file(stop);
                console.discard();
                line = LocalLineInput{};
                return selected;
            }
            return result == LocalLineInput::Result::submitted ? std::optional(line.take_line()) : std::nullopt;
        }
    }
    return std::nullopt;
}

bool takes_local_input(LocalCommand command)
{
    return command == LocalCommand::upload || command == LocalCommand::download || command == LocalCommand::local_shell;
}

DWORD run_local_mode(ConsoleInput& console, TerminalOutput& output, std::stop_token stop)
{
    console.discard();
    if (const DWORD error = output.write("\r\nESSH local Command Prompt. Type exit to return to SSH.\r\n");
        error != ERROR_SUCCESS) {
        return error;
    }
    try {
        run_local_command_prompt(stop);
    } catch (const std::exception& error) {
        return stop.stop_requested() ? ERROR_SUCCESS
            : output.write("\r\nESSH local Command Prompt failed: " + display_remote_directory(error.what()) + "\r\n");
    }
    return stop.stop_requested() ? ERROR_SUCCESS : output.write("\r\nESSH returned to SSH.\r\n");
}

void run_terminal_transfer(LocalCommand command, ConsoleInput& console, TerminalOutput& output, HANDLE pipe,
                           const SshShell& shell, std::stop_token stop)
{
    // The first local prompt starts with any unread input from the same console read.
    LocalLineInput local_line(command == LocalCommand::upload);
    LocalLineInput download_keys;
    bool refresh_local_prompt = false;
    const TransferTerminal terminal{
        [&output](std::string_view text) {
            if (const DWORD status = output.write(text); status != ERROR_SUCCESS) {
                throw_windows_error("Displaying transfer status", status);
            }
        },
        [&console, &local_line, &output, &refresh_local_prompt, stop](std::string_view prompt,
                                                                    const CompletePath& complete) {
            return read_local_line(console, local_line, output, prompt, complete, refresh_local_prompt, stop);
        },
        [&console, &local_line] {
            console.discard();
            local_line = LocalLineInput{};
        },
        [&output, &refresh_local_prompt, pipe, stop](bool editing) {
            return output.query_transfer_directory(pipe, stop, editing ? &refresh_local_prompt : nullptr);
        },
        [&console, &download_keys] { return console.poll_cancel(download_keys); },
        [&console] {
            // Keep queued Tab, Enter and path characters available to the editor after SFTP returns.
            LocalLineInput keys;
            return console.poll_cancel(keys, true);
        }
    };
    run_transfer(command == LocalCommand::upload, shell, terminal, stop);
}

DWORD forward_input(HANDLE console_handle, HANDLE pipe, TerminalOutput& output, HANDLE mode_probe, const SshShell& shell,
                    std::stop_token stop)
{
    ConsoleInput console(console_handle);
    EscapeInput escape_input;
    EscapeInputResult input;
    input.forwarded.reserve(input_utf8_capacity);

    while (!stop.stop_requested()) {
        input.forwarded.clear();
        input.commands.clear();
        input.forwarded_keystroke = false;
        if (escape_input.has_partial_key_sequence() && console.buffered().empty()) {
            // A standalone Escape must still reach programs such as Vim promptly.
            const DWORD ready = console.wait_for_input(20);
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
        if (const DWORD error = console.fill(stop); error != ERROR_SUCCESS) {
            return error;
        }
        const auto wide = console.buffered();
        if (wide.empty() || stop.stop_requested()) {
            break;
        }

        // Give a mode change just before the first prompt a chance to reach the probe.
        if (mode_probe != nullptr && WaitForSingleObject(mode_probe, 20) == WAIT_OBJECT_0) {
            DWORD exit_code = 0;
            if (GetExitCodeProcess(mode_probe, &exit_code) && exit_code == 0) {
                escape_input.enable_shortcuts();
            }
            mode_probe = nullptr;
        }
        std::optional<LocalCommand> local_action;
        std::size_t consumed = 0;
        while (consumed < wide.size()) {
            const auto character = wide[consumed];
            if (character < 0x80) {
                const auto byte = static_cast<char>(character);
                escape_input.append({&byte, 1}, input);
                ++consumed;
            } else {
                const auto begin = consumed++;
                while (consumed < wide.size() && wide[consumed] >= 0x80) {
                    ++consumed;
                }
                std::array<char, input_utf8_capacity> utf8{};
                const int length = WideCharToMultiByte(CP_UTF8, 0, wide.data() + begin,
                    static_cast<int>(consumed - begin), utf8.data(), static_cast<int>(utf8.size()), nullptr, nullptr);
                if (length == 0) {
                    return GetLastError();
                }
                escape_input.append({utf8.data(), static_cast<std::size_t>(length)}, input);
            }
            if (!input.commands.empty() && takes_local_input(input.commands.back())) {
                local_action = input.commands.back();
                input.commands.pop_back();
                break;
            }
        }
        console.consume(consumed);
        DWORD error = dispatch_terminal_input(pipe, output, input, stop);
        if (error == ERROR_SUCCESS && local_action && !stop.stop_requested()) {
            output.begin_local_input();
            if (*local_action == LocalCommand::local_shell) {
                error = run_local_mode(console, output, stop);
            } else {
                run_terminal_transfer(*local_action, console, output, pipe, shell, stop);
            }
            bool refresh_prompt = false;
            const DWORD replay_error = output.end_local_input(refresh_prompt);
            if (error == ERROR_SUCCESS) {
                error = replay_error;
            }
            if (error == ERROR_SUCCESS && !stop.stop_requested()) {
                // Input typed while the independent process was running stays local.
                console.discard();
                if (refresh_prompt) {
                    error = write_ssh_input(pipe, "\r", stop);
                }
            }
        }
        if (error != ERROR_SUCCESS) {
            return stop.stop_requested() || pipe_closed(error) ? ERROR_SUCCESS : error;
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
    const std::lock_guard lock(mutex_);
    return write_locked(utf8);
}

DWORD TerminalOutput::write_help()
{
    const std::lock_guard lock(mutex_);
    CONSOLE_SCREEN_BUFFER_INFO info{};
    const bool positioned = GetConsoleScreenBufferInfo(console_, &info) != FALSE;
    const auto [column, row] = info.dwCursorPosition;
    std::vector<CHAR_INFO> prompt;
    if (positioned && column > 0 && directory_query_.prompt_ready() && at_bash_prompt()) {
        prompt.resize(column);
        SMALL_RECT source{0, row, static_cast<SHORT>(column - 1), row};
        if (!ReadConsoleOutputW(console_, prompt.data(), {column, 1}, {0, 0}, &source)
            || source.Right != column - 1) {
            prompt.clear();
        }
    }

    if (!positioned || column != 0) {
        if (const DWORD error = write_locked("\r\n"); error != ERROR_SUCCESS) {
            return error;
        }
    }
    const DWORD error = write_locked("ESSH local commands\r\n"
                                     "  ~h  Show ESSH help\r\n"
                                     "  ~p  Show remote directory\r\n"
                                     "  ~u  Upload one file (Ctrl+O to browse)\r\n"
                                     "  ~d  Download files or a folder (Tab completes remote paths)\r\n"
                                     "  ~l  Open Windows Downloads\r\n"
                                     "  ~c  Open a local Windows Command Prompt\r\n"
                                     "  ~?  Show OpenSSH help\r\n");
    if (error != ERROR_SUCCESS || prompt.empty()) {
        return error;
    }

    // Restore the rendered prompt locally so help does not submit a line to the remote shell.
    if (GetConsoleScreenBufferInfo(console_, &info) && column < info.dwSize.X) {
        const auto next_row = info.dwCursorPosition.Y;
        SMALL_RECT destination{0, next_row, static_cast<SHORT>(column - 1), next_row};
        if (WriteConsoleOutputW(console_, prompt.data(), {column, 1}, {0, 0}, &destination)) {
            SetConsoleCursorPosition(console_, {column, next_row});
        }
    }
    return ERROR_SUCCESS;
}

DWORD TerminalOutput::write_transfer_prompt(std::string_view prompt)
{
    const std::lock_guard lock(mutex_);
    // ConPTY may leave stale cells on the next row. Clear before the user types.
    return write_locked(std::string(prompt) + "\r\n\x1b[2K");
}

void TerminalOutput::begin_local_input()
{
    const std::lock_guard lock(mutex_);
    defer_remote_output_ = true;
    local_input_started_at_prompt_ = directory_query_.prompt_ready();
}

DWORD TerminalOutput::end_local_input(bool& refresh_prompt)
{
    const std::lock_guard lock(mutex_);
    defer_remote_output_ = false;
    refresh_prompt = local_input_started_at_prompt_ || directory_query_.prompt_ready();
    if (deferred_remote_output_.empty()) {
        return ERROR_SUCCESS;
    }
    // The returning Bash prompt, if present, is already painted by the replay.
    const DWORD error = display_remote_locked(std::exchange(deferred_remote_output_, {}));
    refresh_prompt = error == ERROR_SUCCESS && local_input_started_at_prompt_ && !directory_query_.prompt_ready();
    return error;
}

DWORD TerminalOutput::display_remote_locked(std::string_view text)
{
    if (text.empty()) {
        return ERROR_SUCCESS;
    }
    if (defer_remote_output_) {
        constexpr std::size_t limit = 256 * 1024;
        if (text.size() <= limit - deferred_remote_output_.size()) {
            deferred_remote_output_.append(text);
            return ERROR_SUCCESS;
        }
        // Avoid unbounded buffering or dropping bytes during a remote output flood.
        defer_remote_output_ = false;
        if (const DWORD error = write_locked(std::exchange(deferred_remote_output_, {}));
            error != ERROR_SUCCESS) {
            return error;
        }
    }
    const DWORD error = write_locked(text);
    directory_query_.note_prompt(error == ERROR_SUCCESS && at_bash_prompt());
    if (directory_query_.prompt_ready()) {
        directory_arrived_.notify_all();
    }
    return error;
}

DWORD TerminalOutput::write_local_line(std::wstring_view text, std::size_t cursor)
{
    const std::lock_guard lock(mutex_);
    CONSOLE_SCREEN_BUFFER_INFO info{};
    if (!GetConsoleScreenBufferInfo(console_, &info)) {
        return GetLastError();
    }
    // Keep the editable field on one row, with room for wide characters at the edge.
    const auto columns = static_cast<std::size_t>(std::max<SHORT>(2, info.dwSize.X));
    const bool ascii = std::ranges::all_of(text, [](wchar_t character) { return character < 0x80; });
    const auto capacity = ascii ? columns - 1 : std::max<std::size_t>(1, (columns - 1) / 2);
    std::size_t start = cursor > capacity ? cursor - capacity : 0;
    if (start < text.size() && low_surrogate(text[start])) {
        ++start;
    }
    auto end = std::min(text.size(), start + capacity);
    if (end > cursor && high_surrogate(text[end - 1])) {
        --end;
    }

    DWORD error = write_locked("\r\x1b[2K");
    if (error == ERROR_SUCCESS) {
        error = write_wide_locked(text.substr(start, cursor - start));
    }
    if (error != ERROR_SUCCESS || end == cursor) {
        return error;
    }
    if (!GetConsoleScreenBufferInfo(console_, &info)) {
        return GetLastError();
    }
    error = write_wide_locked(text.substr(cursor, end - cursor));
    return error == ERROR_SUCCESS && !SetConsoleCursorPosition(console_, info.dwCursorPosition)
        ? GetLastError() : error;
}

DWORD TerminalOutput::write_wide_locked(std::wstring_view text)
{
    while (!text.empty()) {
        DWORD written = 0;
        if (!WriteConsoleW(console_, text.data(), static_cast<DWORD>(text.size()), &written, nullptr)) {
            return GetLastError();
        }
        if (written == 0) {
            return ERROR_WRITE_FAULT;
        }
        text.remove_prefix(written);
    }
    return ERROR_SUCCESS;
}

DWORD TerminalOutput::write_locked(std::string_view utf8)
{
    if (utf8.empty()) {
        return ERROR_SUCCESS;
    }

    std::array<wchar_t, output_buffer_size> wide{};
    while (!utf8.empty()) {
        const auto bytes = utf8.size() <= wide.size() ? utf8.size()
                                                    : complete_utf8_prefix(utf8.substr(0, wide.size()));
        const int length = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(bytes),
                                               wide.data(), static_cast<int>(wide.size()));
        if (length == 0) {
            return GetLastError();
        }
        if (const DWORD error = write_wide_locked({wide.data(), static_cast<std::size_t>(length)});
            error != ERROR_SUCCESS) {
            return error;
        }
        utf8.remove_prefix(bytes);
    }
    return ERROR_SUCCESS;
}

bool TerminalOutput::at_bash_prompt() const
{
    CONSOLE_SCREEN_BUFFER_INFO info{};
    if (!GetConsoleScreenBufferInfo(console_, &info) || info.dwCursorPosition.X == 0) {
        return false;
    }

    const auto width = static_cast<DWORD>(info.dwCursorPosition.X);
    std::wstring line(width, L'\0');
    DWORD read = 0;
    return ReadConsoleOutputCharacterW(console_, line.data(), width, {0, info.dwCursorPosition.Y}, &read)
        && read == width && looks_like_bash_prompt(line);
}

DWORD TerminalOutput::cancel_query_locked()
{
    directory_query_.cancel();
    directory_arrived_.notify_all();
    expected_response_.clear();
    submitted_query_.clear();
    const DWORD error = display_remote_locked(buffered_query_output_);
    buffered_query_output_.clear();
    return error;
}

DWORD TerminalOutput::finish_echo_tail_locked()
{
    std::string visible;
    echo_tail_.finish(visible);
    echo_tail_deadline_.reset();
    return display_remote_locked(visible);
}

DWORD TerminalOutput::write_remote(std::string_view text)
{
    if (text.empty()) {
        return ERROR_SUCCESS;
    }
    const std::lock_guard lock(mutex_);
    if (directory_query_.pending()) {
        if (text.size() <= buffered_query_limit - buffered_query_output_.size()) {
            buffered_query_output_.append(text);
            return ERROR_SUCCESS;
        }
        const DWORD error = cancel_query_locked();
        if (error != ERROR_SUCCESS) {
            return error;
        }
    }
    std::string filtered;
    if (echo_tail_.active()) {
        echo_tail_.append(text, filtered);
        if (!echo_tail_.active()) {
            echo_tail_deadline_.reset();
            directory_arrived_.notify_all();
        }
        text = filtered;
        if (text.empty()) {
            return ERROR_SUCCESS;
        }
    }
    return display_remote_locked(text);
}

DWORD TerminalOutput::note_input()
{
    const std::lock_guard lock(mutex_);
    const DWORD error = finish_echo_tail_locked();
    return error == ERROR_SUCCESS ? cancel_query_locked() : error;
}

DWORD TerminalOutput::receive_report(const DirectoryReport& report)
{
    const std::lock_guard lock(mutex_);
    if (expected_response_.empty() || !report.path.starts_with(expected_response_)) {
        return ERROR_SUCCESS;
    }
    const auto directory = directory_query_.receive(std::string_view(report.path).substr(expected_response_.size()));
    if (!directory) {
        return ERROR_SUCCESS;
    }
    expected_response_.clear();
    buffered_query_output_.clear();
    // ConPTY can paint the last row of the input line after delivering the OSC reply.
    echo_tail_.start(std::move(submitted_query_));
    echo_tail_deadline_ = DirectoryQuery::Clock::now() + std::chrono::milliseconds(500);
    if (transfer_query_) {
        if (!directory->empty()) {
            transfer_directory_.emplace(*directory);
        }
        directory_arrived_.notify_all();
        return ERROR_SUCCESS;
    }
    if (directory->empty()) {
        return write_locked("\r\nESSH remote directory: unavailable\r\n");
    }
    return write_locked("\r\nESSH remote directory: " + display_remote_directory(*directory) + "\r\n");
}

DWORD TerminalOutput::handle_local_command(LocalCommand command, HANDLE pipe, std::stop_token stop)
{
    if (command == LocalCommand::help) {
        return write_help();
    }
    if (command == LocalCommand::local_downloads) {
        try {
            open_downloads_folder();
            return ERROR_SUCCESS;
        } catch (const std::exception& error) {
            return write("\r\nESSH: " + display_remote_directory(error.what()) + "\r\n");
        }
    }

    DirectoryQuery::Request request;
    std::string query_command;
    {
        const std::lock_guard lock(mutex_);
        request = start_directory_query_locked(query_command);
    }
    switch (request) {
    case DirectoryQuery::Request::send:
        return write_ssh_input(pipe, query_command, stop);
    case DirectoryQuery::Request::awaiting_prompt:
        return write("\r\nESSH remote directory: wait for the Bash prompt\r\n\r\n");
    case DirectoryQuery::Request::pending:
        return write("\r\nESSH remote directory: previous request still pending\r\n\r\n");
    }
    return ERROR_INVALID_DATA;
}

DirectoryQuery::Request TerminalOutput::start_directory_query_locked(std::string& command)
{
    const auto request = directory_query_.start(DirectoryQuery::Clock::now());
    if (request == DirectoryQuery::Request::send) {
        const std::string request_id = std::to_string(++request_number_);
        expected_response_ = '/' + request_id;
        command = directory_query_command(directory_authority_, request_id);
        submitted_query_ = command;
    }
    return request;
}

std::optional<std::string> TerminalOutput::query_transfer_directory(HANDLE pipe, std::stop_token stop,
                                                                   bool* refresh_local_prompt)
{
    std::unique_lock lock(mutex_);
    if (!directory_query_.prompt_ready() && !stop.stop_requested()) {
        if (refresh_local_prompt != nullptr) {
            if (const DWORD error = write_locked("\r\n"); error != ERROR_SUCCESS) {
                throw_windows_error("Leaving room for the pending SSH prompt", error);
            }
            *refresh_local_prompt = true;
        }
        // A command such as cd can finish just after the local transfer took over the display.
        // Replay the waiting output between local fields so the fresh prompt can be recognized.
        const bool deferred = std::exchange(defer_remote_output_, false);
        const DWORD error = display_remote_locked(std::exchange(deferred_remote_output_, {}));
        if (error != ERROR_SUCCESS) {
            throw_windows_error("Displaying the pending SSH prompt", error);
        }
        directory_arrived_.wait_for(lock, stop, std::chrono::milliseconds(750), [this] {
            return directory_query_.prompt_ready();
        });
        defer_remote_output_ = deferred;
    }
    std::string command;
    if (stop.stop_requested() || start_directory_query_locked(command) != DirectoryQuery::Request::send) {
        return std::nullopt;
    }
    local_input_started_at_prompt_ = true;
    transfer_directory_.reset();
    transfer_query_ = true;
    lock.unlock();
    const DWORD error = write_ssh_input(pipe, command, stop);
    lock.lock();
    if (error == ERROR_SUCCESS) {
        directory_arrived_.wait(lock, stop, [this] {
            return !directory_query_.pending() && (!transfer_directory_ || !echo_tail_.active());
        });
    } else {
        cancel_query_locked();
    }
    transfer_query_ = false;
    return std::exchange(transfer_directory_, std::nullopt);
}

DWORD TerminalOutput::expire_directory_query()
{
    const std::lock_guard lock(mutex_);
    const auto now = DirectoryQuery::Clock::now();
    if (directory_query_.expire(now)) {
        if (transfer_query_) {
            buffered_query_output_.clear();
            echo_tail_.start(std::move(submitted_query_));
            echo_tail_deadline_ = now + std::chrono::seconds(5);
        }
        const DWORD error = cancel_query_locked();
        return error == ERROR_SUCCESS && !transfer_query_
            ? write_locked("\r\nESSH remote directory: query timed out\r\n\r\n") : error;
    }
    if (echo_tail_deadline_ && now >= *echo_tail_deadline_) {
        const DWORD error = finish_echo_tail_locked();
        directory_arrived_.notify_all();
        return error;
    }
    return ERROR_SUCCESS;
}

DWORD TerminalOutput::finish_remote()
{
    const std::lock_guard lock(mutex_);
    const DWORD error = finish_echo_tail_locked();
    return error == ERROR_SUCCESS ? cancel_query_locked() : error;
}

DWORD forward_output(HANDLE pipe, TerminalOutput& output)
{
    std::array<char, output_buffer_size> utf8{};
    std::size_t pending = 0;
    DirectoryReports reports(output.directory_authority());
    DirectoryReportResult result;
    result.visible.reserve(output_buffer_size);

    const auto write_result = [&] {
        const std::string_view visible(result.visible);
        std::size_t begin = 0;
        for (const auto& report : result.reports) {
            DWORD error = output.write_remote(visible.substr(begin, report.visible_offset - begin));
            if (error != ERROR_SUCCESS) {
                return error;
            }
            error = output.receive_report(report);
            if (error != ERROR_SUCCESS) {
                return error;
            }
            begin = report.visible_offset;
        }
        result.reports.clear();
        const DWORD error = output.write_remote(visible.substr(begin));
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
            const DWORD error = write_result();
            return error == ERROR_SUCCESS ? output.finish_remote() : error;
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

    std::uint32_t run(HANDLE console_input, HANDLE console_output, const SshShell& shell)
    {
        output_ = std::jthread([this, pipe = std::move(output_pipe_.read)] {
            output_error_ = forward_output(pipe.get(), terminal_output_);
        });
        auto probe = start_console_mode_probe(pseudoconsole_.get());
        const auto process = start_ssh_in_pseudoconsole(pseudoconsole_.get());
        input_ = std::jthread([this, console_input, &shell, probe = std::move(probe)](std::stop_token stop) {
            try {
                input_error_ = forward_input(console_input, input_pipe_.write.get(), terminal_output_, probe.get(), shell, stop);
            } catch (...) {
                input_exception_ = std::current_exception();
            }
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
        if (input_exception_) {
            std::rethrow_exception(input_exception_);
        }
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
    std::exception_ptr input_exception_;
    std::jthread output_;
    DWORD input_error_ = ERROR_SUCCESS;
    DWORD output_error_ = ERROR_SUCCESS;
};

} // namespace

std::uint32_t run_interactive_ssh(const SshShell& shell)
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
    return terminal.run(input, output, shell);
}

} // namespace essh::platform::windows
